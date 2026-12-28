/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "pfs3_mount.h"
#include "amiga_bridge.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <string.h>

typedef struct {
    int index; /* -1 is a raw PFS3 image. */
    char *name;
    char *dostype;
    guint64 size;
} PFS3Partition;

typedef struct {
    DOpenPFS3Manager *manager;
    char *image_path;
    char *mount_path;
    char *label;
    int partition;
    gboolean writable;
    gboolean backup_skipped;
    DOpenLister *target;
    GSubprocess *process;
    guint poll_id;
    guint polls;
} PFS3Mount;

struct _DOpenPFS3Manager {
    GtkWindow *window;
    DOpenLister *left;
    DOpenLister *right;
    AmiDrives *drives;
    GPtrArray *mounts; /* PFS3Mount* */
    char *helper;
    char *mount_root;
    char *backup_root;
};

typedef struct {
    DOpenPFS3Manager *manager;
    GFile *image;
    GPtrArray *partitions;
    DOpenLister *default_target;
    GtkWidget *partition_selector;
    GtkWidget *read_only;
    GtkWidget *writable;
    GtkWidget *skip_backup;
    GtkWidget *current_target;
    GtkWidget *opposite_target;
    gboolean browse_only;
} ImageDialogData;

/* Do not dispose a modal dialog from inside its own response emission.  Apart
 * from being easier to reason about, this avoids GTK tearing down selector
 * children while their response/default handlers are still on the stack. */
static gboolean
destroy_dialog_when_idle(gpointer user_data)
{
    GtkWindow *dialog = GTK_WINDOW(user_data);
    gtk_window_destroy(dialog);
    g_object_unref(dialog);
    return G_SOURCE_REMOVE;
}

static void
close_dialog_later(GtkDialog *dialog)
{
    gtk_widget_set_sensitive(GTK_WIDGET(dialog), FALSE);
    gtk_widget_set_visible(GTK_WIDGET(dialog), FALSE);
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, destroy_dialog_when_idle,
                    g_object_ref(dialog), NULL);
}

static void partition_free(PFS3Partition *partition)
{
    if (partition == NULL) return;
    g_free(partition->name);
    g_free(partition->dostype);
    g_free(partition);
}

static gboolean path_has_prefix(const char *path, const char *prefix)
{
    gsize length;
    if (path == NULL || prefix == NULL) return FALSE;
    length = strlen(prefix);
    return g_str_has_prefix(path, prefix) &&
           (path[length] == '\0' || path[length] == G_DIR_SEPARATOR);
}

static char *find_helper(void)
{
    /* Never pick up an old driver from PATH or the current directory. */
    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (!exe) return NULL;
    g_autofree char *dir = g_path_get_dirname(exe);
    g_autofree char *helper = g_build_filename(dir, "dopen-pfs3fs", NULL);
    return g_file_test(helper, G_FILE_TEST_IS_EXECUTABLE)
        ? g_steal_pointer(&helper) : NULL;
}

static void show_error(DOpenPFS3Manager *manager, const char *title, const char *message)
{
    GtkWidget *dialog = gtk_message_dialog_new(manager->window,
        GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", title);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", message);
    g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_window_destroy), dialog);
    gtk_window_present(GTK_WINDOW(dialog));
}

static GPtrArray *probe_image(DOpenPFS3Manager *manager, GFile *image, GError **error)
{
    g_autofree char *path = g_file_get_path(image);
    g_autoptr(GSubprocess) process = NULL;
    g_autofree char *output = NULL;
    g_autofree char *standard_error = NULL;
    g_auto(GStrv) lines = NULL;
    GPtrArray *partitions;
    const char *argv[4];

    if (path == NULL) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                            "PFS3 images must be local files.");
        return NULL;
    }
    if (manager->helper == NULL) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                            "The dopen-pfs3fs mount helper is not installed.");
        return NULL;
    }
    argv[0] = manager->helper; argv[1] = "--probe"; argv[2] = path; argv[3] = NULL;
    process = g_subprocess_newv(argv,
                               G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                               G_SUBPROCESS_FLAGS_STDERR_PIPE,
                               error);
    if (process == NULL ||
        !g_subprocess_communicate_utf8(process, NULL, NULL, &output,
                                       &standard_error, error)) return NULL;
    if (!g_subprocess_get_successful(process)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s",
                    standard_error != NULL && *standard_error != '\0'
                        ? standard_error : "The image does not contain a supported PFS3 volume.");
        return NULL;
    }
    partitions = g_ptr_array_new_with_free_func((GDestroyNotify)partition_free);
    lines = g_strsplit(output != NULL ? output : "", "\n", -1);
    for (guint i = 0; lines[i] != NULL; i++) {
        g_auto(GStrv) fields = NULL;
        PFS3Partition *partition;
        if (*lines[i] == '\0') continue;
        fields = g_strsplit(lines[i], "\t", 4);
        if (g_strv_length(fields) < 4) continue;
        partition = g_new0(PFS3Partition, 1);
        partition->index = g_str_equal(fields[0], "raw") ? -1 : (int)g_ascii_strtoll(fields[0], NULL, 10);
        partition->name = g_strdup(fields[1]);
        partition->dostype = g_strdup(fields[2]);
        partition->size = g_ascii_strtoull(fields[3], NULL, 10);
        g_ptr_array_add(partitions, partition);
    }
    if (partitions->len == 0) {
        g_ptr_array_unref(partitions);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                            "No supported PFS3 partition was found in this image.");
        return NULL;
    }
    return partitions;
}

gboolean dopen_pfs3_is_image(GFile *file)
{
    g_autofree char *name = NULL;
    g_autofree char *lower = NULL;
    if (!G_IS_FILE(file)) return FALSE;
    name = g_file_get_basename(file);
    if (name == NULL) return FALSE;
    lower = g_ascii_strdown(name, -1);
    return g_str_has_suffix(lower, ".hdf") ||
           g_str_has_suffix(lower, ".pfs") ||
           g_str_has_suffix(lower, ".pfs3");
}

static gboolean mountpoint_is_active(const char *mount_path)
{
    g_autofree char *contents = NULL;
    g_auto(GStrv) lines = NULL;
    g_autofree char *escaped_mount_path = NULL;

    if (mount_path == NULL)
        return FALSE;

    /* Linux procfs mountinfo files use octal escapes for whitespace and backslashes in
     * mount paths.  Without matching that representation, a valid mount below
     * a user directory containing a space can be mistaken for a failed mount. */
    {
        GString *escaped = g_string_new(NULL);
        for (const char *cursor = mount_path; *cursor != '\0'; cursor++) {
            switch (*cursor) {
            case ' ':  g_string_append(escaped, "\\040"); break;
            case '\t': g_string_append(escaped, "\\011"); break;
            case '\n': g_string_append(escaped, "\\012"); break;
            case '\\': g_string_append(escaped, "\\134"); break;
            default:   g_string_append_c(escaped, *cursor); break;
            }
        }
        escaped_mount_path = g_string_free(escaped, FALSE);
    }

    if (!g_file_get_contents("/proc/self/mountinfo", &contents, NULL, NULL)) return FALSE;
    lines = g_strsplit(contents, "\n", -1);
    for (guint i = 0; lines[i] != NULL; i++) {
        g_auto(GStrv) fields = g_strsplit(lines[i], " ", 7);
        if (g_strv_length(fields) >= 5 &&
            g_strcmp0(fields[4], escaped_mount_path) == 0)
            return TRUE;
    }
    return FALSE;
}

static gboolean subprocess_is_running(GSubprocess *process)
{
    const char *identifier;
    g_autofree char *proc_path = NULL;
    g_autofree char *proc_status = NULL;
    const char *closing_parenthesis;

    if (process == NULL) return FALSE;
    identifier = g_subprocess_get_identifier(process);
    if (identifier == NULL || *identifier == '\0') return FALSE;
    /* Read the process status file, not the /proc/<pid> directory itself.
     * Trying to read the directory always fails, which previously made every
     * live helper look dead.  The error path then called the synchronous
     * communicate function from GTK's main thread and could block forever
     * while the FUSE helper was still creating its backup or serving a mount. */
    proc_path = g_build_filename("/proc", identifier, "stat", NULL);
    if (!g_file_get_contents(proc_path, &proc_status, NULL, NULL)) {
        char *end = NULL;
        gint64 pid = g_ascii_strtoll(identifier, &end, 10);

        /* Procfs should be available on DOpen's Linux targets, but do not
         * freeze the UI if it is momentarily unavailable.  A successful
         * signal-0 check (or EPERM) still proves that the helper is alive. */
        if (end != identifier && *end == '\0' && pid > 0 && pid <= G_MAXINT &&
            (kill((pid_t)pid, 0) == 0 || errno == EPERM))
            return TRUE;
        return FALSE;
    }

    /* A failed helper can remain as a zombie until its output is collected.
     * Treat it as stopped now instead of polling a dead process for an hour. */
    closing_parenthesis = strrchr(proc_status, ')');
    return closing_parenthesis == NULL ||
           closing_parenthesis[1] != ' ' ||
           (closing_parenthesis[2] != 'Z' && closing_parenthesis[2] != 'X');
}

static PFS3Mount *find_mount(DOpenPFS3Manager *manager, const char *image_path,
                             int partition)
{
    for (guint i = 0; i < manager->mounts->len; i++) {
        PFS3Mount *mount = g_ptr_array_index(manager->mounts, i);
        if (mount->partition == partition && g_strcmp0(mount->image_path, image_path) == 0)
            return mount;
    }
    return NULL;
}

static void open_parent_if_mounted(DOpenPFS3Manager *manager, DOpenLister *lister,
                                   PFS3Mount *mount)
{
    g_autoptr(GFile) current = dopen_lister_get_current_dir(lister);
    g_autofree char *current_path = current != NULL ? g_file_get_path(current) : NULL;
    if (path_has_prefix(current_path, mount->mount_path)) {
        g_autofree char *parent = g_path_get_dirname(mount->image_path);
        dopen_lister_open_path(lister, parent != NULL ? parent : g_get_home_dir());
    }
}

static gboolean unmount_one(PFS3Mount *mount)
{
    DOpenPFS3Manager *manager = mount->manager;
    g_autofree char *fusermount = g_find_program_in_path("fusermount3");
    g_autoptr(GError) error = NULL;
    gint status = 0;
    gboolean was_active = mountpoint_is_active(mount->mount_path);

    if (fusermount == NULL) fusermount = g_find_program_in_path("fusermount");

    /* Release DOpen's own directory monitor/view before asking FUSE to detach.
     * A failed detach still leaves the drive entry and helper intact. */
    open_parent_if_mounted(manager, manager->left, mount);
    open_parent_if_mounted(manager, manager->right, mount);

    if (was_active) {
        gboolean unmount_started;
        char *argv[] = { fusermount, "-u", mount->mount_path, NULL };

        if (fusermount == NULL) {
            show_error(manager, "Could not eject PFS3 image",
                       "fusermount3 is not installed, so DOpen has left the HDF mounted to protect pending writes.");
            return FALSE;
        }

        unmount_started = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH,
                                       NULL, NULL, NULL, NULL, &status, &error);
        if (!unmount_started || !g_spawn_check_wait_status(status, &error) ||
            mountpoint_is_active(mount->mount_path)) {
            g_autofree char *message = g_strdup_printf(
                "DOpen left this HDF mounted to protect pending writes. Close any files using it and try Eject again.%s%s",
                error != NULL ? "\n\n" : "",
                error != NULL ? error->message : "");
            show_error(manager, "Could not eject PFS3 image", message);
            return FALSE;
        }
    }

    ami_drives_remove_temporary_mount(manager->drives, mount->mount_path);
    dopen_unregister_temporary_assign(mount->mount_path);
    if (mount->process != NULL) {
        if (!was_active)
            g_subprocess_force_exit(mount->process);
        (void)g_subprocess_wait(mount->process, NULL, NULL);
    }
    return TRUE;
}

static void mount_free(PFS3Mount *mount)
{
    if (mount == NULL) return;
    if (mount->poll_id != 0) g_source_remove(mount->poll_id);
    if (mount->mount_path) g_rmdir(mount->mount_path);
    g_clear_object(&mount->process);
    g_free(mount->image_path); g_free(mount->mount_path); g_free(mount->label);
    g_free(mount);
}

static void on_drive_eject(const char *mount_path, gpointer user_data)
{
    DOpenPFS3Manager *manager = user_data;
    for (guint i = 0; i < manager->mounts->len; i++) {
        PFS3Mount *mount = g_ptr_array_index(manager->mounts, i);
        if (g_strcmp0(mount->mount_path, mount_path) == 0) {
            if (unmount_one(mount))
                g_ptr_array_remove_index(manager->mounts, i);
            return;
        }
    }
}

static gboolean poll_mount_ready(gpointer user_data)
{
    PFS3Mount *mount = user_data;
    DOpenPFS3Manager *manager = mount->manager;
    mount->polls++;
    if (mountpoint_is_active(mount->mount_path)) {
        mount->poll_id = 0;
        ami_drives_add_temporary_mount(manager->drives, mount->label,
            mount->mount_path, mount->image_path, mount->writable,
            on_drive_eject, manager);
        dopen_register_temporary_assign(mount->label, mount->mount_path);
        dopen_lister_open_path(mount->target, mount->mount_path);
        dopen_lister_set_status(mount->target,
            mount->writable
                ? (mount->backup_skipped
                    ? "Writable PFS3 test copy mounted — no backup created. Eject to close safely."
                    : "Writable PFS3 mounted — verified backup created. Eject to close safely.")
                : "PFS3 mounted read-only. Use Image Actions for writable access.");
        return G_SOURCE_REMOVE;
    }
    if (!subprocess_is_running(mount->process) || mount->polls >= 36000) {
        g_autofree char *standard_error = NULL;
        mount->poll_id = 0;
        if (subprocess_is_running(mount->process))
            g_subprocess_force_exit(mount->process);
        (void)g_subprocess_communicate_utf8(mount->process, NULL, NULL,
                                            NULL, &standard_error, NULL);
        show_error(manager, "Could not mount PFS3 image",
            standard_error != NULL && *standard_error != '\0'
                ? standard_error
                : "The mount helper did not become ready. Check that fuse3 is installed and user mounts are enabled.");
        g_ptr_array_remove(manager->mounts, mount);
        return G_SOURCE_REMOVE;
    }
    if (mount->writable && !mount->backup_skipped && mount->polls % 10 == 0) {
        g_autofree char *status = g_strdup_printf(
            "Creating and verifying the complete HDF backup before mounting… %u seconds elapsed",
            mount->polls / 10);
        dopen_lister_set_status(mount->target, status);
    }
    return G_SOURCE_CONTINUE;
}

static void begin_mount(DOpenPFS3Manager *manager, GFile *image,
                        PFS3Partition *partition, gboolean writable,
                        gboolean skip_backup,
                        DOpenLister *target)
{
    g_autofree char *image_path = g_file_get_path(image);
    g_autofree char *partition_text = NULL;
    g_autoptr(GSubprocessLauncher) launcher = NULL;
    g_autoptr(GError) error = NULL;
    GPtrArray *argv;
    PFS3Mount *existing;
    PFS3Mount *mount;

    existing = find_mount(manager, image_path, partition->index);
    if (existing != NULL) {
        if (!mountpoint_is_active(existing->mount_path)) {
            dopen_lister_set_status(target,
                existing->writable
                    ? (existing->backup_skipped
                        ? "This writable PFS3 test mount is still opening…"
                        : "This HDF backup is still being created and verified…")
                    : "This PFS3 mount is still opening…");
            return;
        }
        if (existing->writable || !writable) {
            dopen_lister_open_path(target, existing->mount_path);
            return;
        }
        show_error(manager, "Image already mounted",
                   "Eject the read-only mount before mounting this partition writable.");
        return;
    }
    mount = g_new0(PFS3Mount, 1);
    mount->manager = manager;
    mount->image_path = g_strdup(image_path);
    mount->mount_path = g_build_filename(manager->mount_root, "volume-XXXXXX", NULL);
    mount->label = g_strdup(partition->name != NULL && *partition->name != '\0'
                                ? partition->name : "PFS3");
    mount->partition = partition->index;
    mount->writable = writable;
    mount->backup_skipped = writable && skip_backup;
    mount->target = target;
    if (g_mkdtemp(mount->mount_path) == NULL) {
        show_error(manager, "Could not create mount point", g_strerror(errno));
        mount_free(mount); return;
    }
    argv = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(argv, g_strdup(manager->helper));
    g_ptr_array_add(argv, g_strdup("--image")); g_ptr_array_add(argv, g_strdup(image_path));
    g_ptr_array_add(argv, g_strdup("--mountpoint")); g_ptr_array_add(argv, g_strdup(mount->mount_path));
    if (partition->index >= 0) {
        partition_text = g_strdup_printf("%d", partition->index);
        g_ptr_array_add(argv, g_strdup("--partition"));
        g_ptr_array_add(argv, g_strdup(partition_text));
    }
    if (writable) {
        g_ptr_array_add(argv, g_strdup("--read-write"));
        if (skip_backup) {
            g_ptr_array_add(argv, g_strdup("--no-backup"));
        } else {
            g_ptr_array_add(argv, g_strdup("--backup-dir"));
            g_ptr_array_add(argv, g_strdup(manager->backup_root));
        }
    } else g_ptr_array_add(argv, g_strdup("--read-only"));
    g_ptr_array_add(argv, NULL);
    launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                         G_SUBPROCESS_FLAGS_STDERR_PIPE);
    mount->process = g_subprocess_launcher_spawnv(launcher,
                                                   (const char * const *)argv->pdata,
                                                   &error);
    g_ptr_array_unref(argv);
    if (mount->process == NULL) {
        show_error(manager, "Could not start PFS3 mount", error->message);
        mount_free(mount); return;
    }
    g_ptr_array_add(manager->mounts, mount);
    dopen_lister_set_status(target,
        writable
            ? (skip_backup
                ? "Opening disposable HDF copy writable without creating another backup…"
                : "Creating and verifying the complete HDF backup before mounting…")
            : "Opening PFS3 image read-only…");
    mount->poll_id = g_timeout_add(100, poll_mount_ready, mount);
}

static void image_dialog_data_free(ImageDialogData *data)
{
    if (data == NULL) return;
    g_clear_object(&data->image);
    g_clear_pointer(&data->partitions, g_ptr_array_unref);
    g_free(data);
}

static void image_dialog_response(GtkDialog *dialog, int response, gpointer user_data)
{
    ImageDialogData *data = user_data;
    if (response == GTK_RESPONSE_OK) {
        int active = gtk_combo_box_get_active(GTK_COMBO_BOX(data->partition_selector));
        guint selected = active >= 0 ? (guint)active : 0;
        gboolean writable = gtk_check_button_get_active(GTK_CHECK_BUTTON(data->writable));
        gboolean skip_backup = writable &&
            gtk_check_button_get_active(GTK_CHECK_BUTTON(data->skip_backup));
        DOpenLister *target = data->default_target;
        if (gtk_check_button_get_active(GTK_CHECK_BUTTON(data->opposite_target)))
            target = data->default_target == data->manager->left
                ? data->manager->right : data->manager->left;
        if (selected < data->partitions->len)
            begin_mount(data->manager, data->image,
                        g_ptr_array_index(data->partitions, selected),
                        writable, skip_backup, target);
    } else if (response == 1001) {
        g_autofree char *path = g_file_get_path(data->image);
        for (gint i = (gint)data->manager->mounts->len - 1; i >= 0; i--) {
            PFS3Mount *mount = g_ptr_array_index(data->manager->mounts, (guint)i);
            if (g_strcmp0(mount->image_path, path) == 0) {
                if (!unmount_one(mount))
                    return;
                g_ptr_array_remove_index(data->manager->mounts, (guint)i);
            }
        }
    }
    close_dialog_later(dialog);
}

static void writable_mode_toggled(GtkCheckButton *button, gpointer user_data)
{
    GtkCheckButton *skip_backup = GTK_CHECK_BUTTON(user_data);
    gboolean writable = gtk_check_button_get_active(button);

    gtk_widget_set_sensitive(GTK_WIDGET(skip_backup), writable);
    if (!writable)
        gtk_check_button_set_active(skip_backup, FALSE);
}

static void show_image_dialog(DOpenPFS3Manager *manager, GFile *image,
                              GPtrArray *partitions, DOpenLister *target,
                              gboolean browse_only)
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons("PFS3 Image Actions",
        manager->window, GTK_DIALOG_MODAL,
        "Cancel", GTK_RESPONSE_CANCEL, "Mount / Open", GTK_RESPONSE_OK, NULL);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *partition_label = gtk_label_new("Partition");
    GtkWidget *partition_selector = gtk_combo_box_text_new();
    GtkWidget *mode_label = gtk_label_new("Access");
    GtkWidget *read_only = gtk_check_button_new_with_label("Read-only");
    GtkWidget *writable = gtk_check_button_new_with_label("Read & write");
    GtkWidget *skip_backup = gtk_check_button_new_with_label(
        "Working copy already backed up — skip extra backup");
    GtkWidget *target_label = gtk_label_new("Open in");
    GtkWidget *current = gtk_check_button_new_with_label("This lister");
    GtkWidget *opposite = gtk_check_button_new_with_label("Opposite lister");
    ImageDialogData *data = g_new0(ImageDialogData, 1);
    g_autofree char *image_path = g_file_get_path(image);
    gboolean have_existing = FALSE;

    for (guint i = 0; i < partitions->len; i++) {
        PFS3Partition *partition = g_ptr_array_index(partitions, i);
        g_autofree char *size = g_format_size_full(partition->size, G_FORMAT_SIZE_IEC_UNITS);
        g_autofree char *text = g_strdup_printf("%s: — %s %s",
            partition->name, partition->dostype, partition->size ? size : "");
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(partition_selector), text);
    }
    for (guint i = 0; i < manager->mounts->len; i++) {
        PFS3Mount *mount = g_ptr_array_index(manager->mounts, i);
        if (g_strcmp0(mount->image_path, image_path) == 0) have_existing = TRUE;
    }
    if (have_existing) {
        gtk_widget_set_visible(skip_backup, FALSE);
        gtk_widget_set_sensitive(read_only, FALSE);
        gtk_dialog_add_button(GTK_DIALOG(dialog), "Eject mounted partition", 1001);
    }
    gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    gtk_label_set_xalign(GTK_LABEL(partition_label), 0.0f);
    gtk_label_set_xalign(GTK_LABEL(mode_label), 0.0f);
    gtk_label_set_xalign(GTK_LABEL(target_label), 0.0f);
    gtk_widget_add_css_class(partition_label, "heading");
    gtk_widget_add_css_class(mode_label, "heading");
    gtk_widget_add_css_class(target_label, "heading");
    /* GtkComboBoxText deliberately avoids a caller-owned GListModel here.
     * This requester is short-lived and needs only a simple partition list. */
    gtk_combo_box_set_active(GTK_COMBO_BOX(partition_selector), 0);
    gtk_check_button_set_group(GTK_CHECK_BUTTON(writable), GTK_CHECK_BUTTON(read_only));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(browse_only ? read_only : writable), TRUE);
    gtk_widget_set_sensitive(writable, !browse_only && !have_existing);
    gtk_widget_set_sensitive(skip_backup, !browse_only);
    g_signal_connect(writable, "toggled", G_CALLBACK(writable_mode_toggled),
                     skip_backup);
    gtk_check_button_set_group(GTK_CHECK_BUTTON(opposite), GTK_CHECK_BUTTON(current));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(current), TRUE);
    gtk_box_append(GTK_BOX(box), partition_label); gtk_box_append(GTK_BOX(box), partition_selector);
    gtk_box_append(GTK_BOX(box), mode_label); gtk_box_append(GTK_BOX(box), read_only);
    gtk_box_append(GTK_BOX(box), writable); gtk_box_append(GTK_BOX(box), skip_backup);
    gtk_box_append(GTK_BOX(box), target_label);
    gtk_box_append(GTK_BOX(box), current); gtk_box_append(GTK_BOX(box), opposite);
    gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), box);
    data->manager = manager; data->image = g_object_ref(image);
    data->partitions = g_ptr_array_ref(partitions); data->default_target = target;
    data->partition_selector = partition_selector; data->read_only = read_only;
    data->writable = writable; data->skip_backup = skip_backup;
    data->current_target = current;
    data->opposite_target = opposite; data->browse_only = browse_only;
    g_object_set_data_full(G_OBJECT(dialog), "dopen-image-dialog", data,
                           (GDestroyNotify)image_dialog_data_free);
    g_signal_connect(dialog, "response", G_CALLBACK(image_dialog_response), data);
    gtk_window_present(GTK_WINDOW(dialog));
}

gboolean dopen_pfs3_browse(DOpenPFS3Manager *manager, GFile *image,
                           DOpenLister *target)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GPtrArray) partitions = NULL;
    g_autofree char *path = NULL;
    PFS3Mount *existing;
    if (manager == NULL || !dopen_pfs3_is_image(image)) return FALSE;
    path = g_file_get_path(image);
    /* Probe takes a shared lock. Reuse our own exclusive mount first. */
    for (guint i = 0; i < manager->mounts->len; i++) {
        existing = g_ptr_array_index(manager->mounts, i);
        if (g_strcmp0(path, existing->image_path) != 0) continue;
        if (existing->poll_id)
            dopen_lister_set_status(target, "Opening PFS3 volume…");
        else if (mountpoint_is_active(existing->mount_path))
            dopen_lister_open_path(target, existing->mount_path);
        else
            show_error(manager, "Mount disconnected", "Eject this volume before reopening it.");
        return TRUE;
    }
    gboolean writable = path &&
                        g_access(path, W_OK) == 0;
    partitions = probe_image(manager, image, &error);
    if (partitions == NULL) {
        show_error(manager, "Could not open PFS3 image", error->message); return TRUE;
    }
    if (partitions->len == 1) {
        PFS3Partition *partition = g_ptr_array_index(partitions, 0);
        begin_mount(manager, image, partition, writable, FALSE, target);
    } else show_image_dialog(manager, image, partitions, target, !writable);
    return TRUE;
}

void dopen_pfs3_show_image_actions(DOpenPFS3Manager *manager,
                                   DOpenLister *active)
{
    g_autoptr(GPtrArray) selected = NULL;
    g_autoptr(GError) error = NULL;
    g_autoptr(GPtrArray) partitions = NULL;
    GFile *image;
    if (manager == NULL || active == NULL) return;
    selected = dopen_lister_get_selected_files(active);
    if (selected == NULL || selected->len != 1 ||
        !dopen_pfs3_is_image(g_ptr_array_index(selected, 0))) {
        show_error(manager, "Select one PFS3 HDF",
                   "Image Actions currently supports local .hdf, .pfs and .pfs3 images containing PFS1/PFS2 volumes.");
        return;
    }
    image = g_ptr_array_index(selected, 0);
    g_autofree char *path = g_file_get_path(image);
    for (guint i = 0; i < manager->mounts->len; i++) {
        PFS3Mount *m = g_ptr_array_index(manager->mounts, i);
        if (g_strcmp0(m->image_path, path) != 0) continue;
        if (m->poll_id) {
            dopen_lister_set_status(active, "Opening PFS3 volume…");
            return;
        }
        partitions = g_ptr_array_new_with_free_func((GDestroyNotify)partition_free);
        PFS3Partition *part = g_new0(PFS3Partition, 1);
        part->index = m->partition;
        part->name = g_strdup(m->label);
        part->dostype = g_strdup("Mounted");
        g_ptr_array_add(partitions, part);
        show_image_dialog(manager, image, partitions, active, !m->writable);
        return;
    }
    partitions = probe_image(manager, image, &error);
    if (partitions == NULL) {
        show_error(manager, "Could not inspect PFS3 image", error->message); return;
    }
    show_image_dialog(manager, image, partitions, active, !path || g_access(path, W_OK) != 0);
}

DOpenPFS3Manager *dopen_pfs3_manager_new(GtkWindow *window, DOpenLister *left,
                                         DOpenLister *right, AmiDrives *drives)
{
    DOpenPFS3Manager *manager = g_new0(DOpenPFS3Manager, 1);
    const char *runtime = g_get_user_runtime_dir();
    manager->window = window; manager->left = left; manager->right = right;
    manager->drives = drives;
    manager->mounts = g_ptr_array_new_with_free_func((GDestroyNotify)mount_free);
    manager->helper = find_helper();
    manager->mount_root = g_build_filename(runtime != NULL ? runtime : g_get_user_cache_dir(),
                                            "dopen", "pfs3-mounts", NULL);
    manager->backup_root = g_build_filename(g_get_user_data_dir(),
                                             "dopen", "hdf-backups", NULL);
    g_mkdir_with_parents(manager->mount_root, 0700);
    g_mkdir_with_parents(manager->backup_root, 0700);
    return manager;
}

gboolean dopen_pfs3_unmount_all(DOpenPFS3Manager *manager)
{
    gboolean all_unmounted = TRUE;

    if (manager == NULL || manager->mounts == NULL) return TRUE;
    for (gint i = (gint)manager->mounts->len - 1; i >= 0; i--) {
        PFS3Mount *mount = g_ptr_array_index(manager->mounts, (guint)i);
        if (unmount_one(mount))
            g_ptr_array_remove_index(manager->mounts, (guint)i);
        else
            all_unmounted = FALSE;
    }
    return all_unmounted;
}

void dopen_pfs3_manager_free(DOpenPFS3Manager *manager)
{
    if (manager == NULL) return;
    (void)dopen_pfs3_unmount_all(manager);
    g_clear_pointer(&manager->mounts, g_ptr_array_unref);
    g_free(manager->helper); g_free(manager->mount_root); g_free(manager->backup_root);
    g_free(manager);
}
