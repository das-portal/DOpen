/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _XOPEN_SOURCE 700
#include "pfs3_mount.h"
#include "amiga_bridge.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <signal.h>
#include <stdlib.h>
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
    GStatBuf image_stat;
    gboolean has_image_stat;
    char *mount_path;
    char *label;
    int partition;
    gboolean writable;
    DOpenLister *target;
    DOpenLister *second_target;
    GSubprocess *process;
    char *helper_error;
    gboolean exited;
    gboolean ready;
    gboolean linux_pending;
    gboolean linux_opened;
    gboolean lost;
    int backing_fd;
    guint64 mount_id;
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
};

static DOpenPFS3Manager *active_manager;

typedef struct {
    DOpenPFS3Manager *manager;
    GFile *image;
    GPtrArray *partitions;
    DOpenLister *default_target;
    GtkWidget *partition_selector;
    GtkWidget *writable;
    GtkWidget *opposite_target;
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
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", title);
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
        if (standard_error != NULL && strstr(standard_error, "recovery required:") != NULL) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                "This HDF has a pending PFS3 transaction. Close any mounts or emulators using it "
                "and preserve the image and its .pfs3-undo file. Run pfs3rw recover IMAGE "
                "from libPFS3 on the original image in place, then reopen it in Directory Open.");
            return NULL;
        }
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

static guint64 mountpoint_id(const char *mount_path)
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
            return g_ascii_strtoull(fields[0], NULL, 10);
    }
    return FALSE;
}

static gboolean mountpoint_is_active(const char *path)
{
    return mountpoint_id(path) != 0;
}

static gboolean mount_live(PFS3Mount *mount)
{
    return mount->ready && !mount->lost && !mount->exited &&
           mount->mount_id != 0 && mountpoint_id(mount->mount_path) == mount->mount_id;
}

gboolean dopen_pfs3_is_managed_path(GFile *file)
{
    g_autofree char *path = file ? g_file_get_path(file) : NULL;
    return active_manager && path_has_prefix(path,active_manager->mount_root);
}

GFile *dopen_pfs3_get_mount_root(GFile *file)
{
    g_autofree char *path = file ? g_file_get_path(file) : NULL;
    if (!active_manager || !path_has_prefix(path,active_manager->mount_root)) return NULL;
    for (guint i=0; i<active_manager->mounts->len; i++) {
        PFS3Mount *mount = g_ptr_array_index(active_manager->mounts,i);
        if (path_has_prefix(path,mount->mount_path) && mount_live(mount))
            return g_file_new_for_path(mount->mount_path);
    }
    return NULL;
}

gboolean dopen_pfs3_check_file(GFile *file, GError **error)
{
    g_autofree char *path = file ? g_file_get_path(file) : NULL;
    if (!active_manager || !path_has_prefix(path, active_manager->mount_root))
        return TRUE;
    for (guint i=0; i<active_manager->mounts->len; i++) {
        PFS3Mount *mount = g_ptr_array_index(active_manager->mounts,i);
        if (path_has_prefix(path,mount->mount_path) && mount_live(mount))
            return TRUE;
    }
    g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,
        "Amiga drive disconnected. Eject it and check the image before reopening.");
    return FALSE;
}

static void helper_finished(GObject *source, GAsyncResult *result, gpointer user_data)
{
    GSubprocess *process = G_SUBPROCESS(source);
    PFS3Mount *mount = g_object_get_data(source, "dopen-pfs3-mount");
    g_autoptr(GBytes) output = NULL;
    g_autoptr(GError) error = NULL;

    (void)user_data;
    g_subprocess_communicate_finish(process, result, NULL, &output, &error);
    if (mount == NULL) return;

    mount->exited = TRUE;
    if (output != NULL && g_bytes_get_size(output) > 0) {
        gsize length;
        const char *bytes = g_bytes_get_data(output, &length);
        mount->helper_error = g_utf8_make_valid(bytes, length);
    } else if (error != NULL) {
        mount->helper_error = g_strdup(error->message);
    }
}

static gboolean image_matches(PFS3Mount *mount, const char *path, const GStatBuf *info)
{
    if (info != NULL && mount->has_image_stat)
        return mount->image_stat.st_dev == info->st_dev &&
               mount->image_stat.st_ino == info->st_ino;
    return g_strcmp0(mount->image_path, path) == 0;
}

static PFS3Mount *find_mount(DOpenPFS3Manager *manager, const char *path)
{
    GStatBuf info;
    gboolean have_info = path != NULL && g_stat(path, &info) == 0;

    for (guint i = 0; i < manager->mounts->len; i++) {
        PFS3Mount *mount = g_ptr_array_index(manager->mounts, i);
        if (image_matches(mount, path, have_info ? &info : NULL))
            return mount;
    }
    return NULL;
}

static void open_parent_if_mounted(DOpenLister *lister, PFS3Mount *mount)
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
    g_autoptr(GError) error = NULL;

    if (mount->ready) {
        /* Detach our lister monitors before the normal FUSE unmount. */
        open_parent_if_mounted(manager->left, mount);
        open_parent_if_mounted(manager->right, mount);
    }

    if (!mount->ready && !mount->exited && !mountpoint_is_active(mount->mount_path)) {
        /* The helper can create the FUSE mount while we cancel startup.
         * SIGTERM lets libfuse stop cleanly if its signal handler is ready.
         * The helper's auto-unmount and the check below cover earlier exits. */
        g_subprocess_send_signal(mount->process, SIGTERM);
        (void)g_subprocess_wait(mount->process, NULL, NULL);
    }

    if (mountpoint_is_active(mount->mount_path)) {
        if (mount->mount_id && mountpoint_id(mount->mount_path) != mount->mount_id) {
            show_error(manager,"Mount identity changed","Directory Open will not unmount a replacement filesystem.");
            return FALSE;
        }
        g_autofree char *fusermount = g_find_program_in_path("fusermount3");
        gint status;
        if (fusermount == NULL) fusermount = g_find_program_in_path("fusermount");
        if (fusermount == NULL) {
            show_error(manager, "Could not eject PFS3 image",
                       "fusermount3 is not installed. The HDF remains mounted to protect pending writes.");
            return FALSE;
        }

        char *argv[] = { fusermount, "-u", mount->mount_path, NULL };
        gboolean unmount_started = g_spawn_sync(NULL, argv, NULL, G_SPAWN_DEFAULT,
                                                NULL, NULL, NULL, NULL, &status, &error);
        if (!unmount_started || !g_spawn_check_wait_status(status, &error) ||
            mountpoint_is_active(mount->mount_path)) {
            g_autofree char *message = g_strdup_printf(
                "The HDF remains mounted to protect pending writes. Close any files using it and try Eject again.%s%s",
                error != NULL ? "\n\n" : "",
                error != NULL ? error->message : "");
            show_error(manager, "Could not eject PFS3 image", message);
            return FALSE;
        }
    }

    if (mount->ready) {
        ami_drives_remove_temporary_mount(manager->drives, mount->mount_path);
        dopen_unregister_temporary_assign(mount->mount_path);
    } else if (mount->poll_id != 0) {
        if (mount->target) dopen_lister_set_status(mount->target, "Stopped opening PFS3 volume.");
        if (mount->second_target != NULL)
            dopen_lister_set_status(mount->second_target, "Stopped opening PFS3 volume.");
    }
    (void)g_subprocess_wait(mount->process, NULL, NULL);
    return TRUE;
}

static void mount_free(PFS3Mount *mount)
{
    if (mount == NULL) return;
    if (mount->poll_id != 0) g_source_remove(mount->poll_id);
    if (mount->backing_fd >= 0) close(mount->backing_fd);
    if (mount->mount_path != NULL) g_rmdir(mount->mount_path);
    if (mount->process != NULL)
        g_object_set_data(G_OBJECT(mount->process), "dopen-pfs3-mount", NULL);
    g_clear_object(&mount->process);
    g_free(mount->helper_error);
    g_free(mount->image_path);
    g_free(mount->mount_path);
    g_free(mount->label);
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

/* The directory is published only after the genuine FUSE mount is ready and
 * the hidden Linux backing directory has been protected. Use the user's
 * default directory handler, without creating a second filesystem mount. */
static void launch_linux_folder(PFS3Mount *mount)
{
    g_autoptr(GError) error = NULL;
    mount->linux_pending = FALSE;
    if (!mount_live(mount)) {
        show_error(mount->manager, "Mount disconnected", "Eject this volume before reopening it.");
        return;
    }
    g_autoptr(GFile) folder = g_file_new_for_path(mount->mount_path);
    g_autoptr(GAppInfo) app = g_app_info_get_default_for_type("inode/directory", FALSE);
    GList files = { .data = folder };
    if (!app || !g_app_info_launch(app, &files, NULL, &error)) {
        show_error(mount->manager, "Could not open in Linux",
                   error ? error->message : "No default Linux file manager is configured. The image remains mounted in Directory Open; eject it when finished.");
        return;
    }
    mount->linux_opened = TRUE;
}

static gboolean poll_mount_ready(gpointer user_data)
{
    PFS3Mount *mount = user_data;
    DOpenPFS3Manager *manager = mount->manager;
    if (mount->ready) {
        if (!mount_live(mount)) {
            mount->lost = TRUE;
            mount->poll_id = 0;
            DOpenLister *listers[] = {manager->left, manager->right};
            for (guint i=0; i<2; i++) {
                g_autoptr(GFile) dir = dopen_lister_get_current_dir(listers[i]);
                g_autofree char *path = dir ? g_file_get_path(dir) : NULL;
                if (path_has_prefix(path,mount->mount_path)) {
                    dopen_lister_refresh(listers[i]);
                    dopen_lister_set_status(listers[i],"Amiga drive disconnected — eject and check before reopening.");
                }
            }
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }
    mount->polls++;
    if (!mount->exited && mountpoint_is_active(mount->mount_path)) {
        const char *status = mount->writable
            ? "Writable PFS3 mounted. Eject to close safely."
            : "PFS3 mounted read-only.";
        mount->mount_id = mountpoint_id(mount->mount_path);
        /* The opened descriptor still refers to the hidden host directory.
         * Never allow a stale path to publish to Linux after FUSE disconnects. */
        if (!mount->mount_id || fchmod(mount->backing_fd, 0000) != 0) {
            mount->poll_id = 0;
            show_error(manager,"Could not protect mount","No files were opened. Eject the image before retrying.");
            if (unmount_one(mount)) g_ptr_array_remove(manager->mounts,mount);
            return G_SOURCE_REMOVE;
        }
        mount->ready = TRUE;
        ami_drives_add_temporary_mount(manager->drives, mount->label,
            mount->mount_path, mount->image_path, mount->writable,
            on_drive_eject, manager);
        dopen_register_temporary_assign(mount->label, mount->mount_path);
        if (mount->target) {
            dopen_lister_open_path(mount->target, mount->mount_path);
            dopen_lister_set_status(mount->target, status);
        }
        if (mount->second_target != NULL) {
            dopen_lister_open_path(mount->second_target, mount->mount_path);
            dopen_lister_set_status(mount->second_target, status);
        }
        if (mount->linux_pending) launch_linux_folder(mount);
        return G_SOURCE_CONTINUE;
    }
    if (mount->exited || mount->polls >= 36000) {
        const char *message = mount->helper_error;
        mount->poll_id = 0;
        if (!unmount_one(mount)) return G_SOURCE_REMOVE;
        if (message == NULL)
            message = "The mount helper did not become ready. Check that fuse3 is installed and user mounts are enabled.";
        else if (strstr(message, "this volume requires read-only access") != NULL)
            message = "This PFS3 volume requires read-only access. Choose Read-only in Image Actions.";
        show_error(manager, "Could not mount PFS3 image", message);
        if (mount->target) dopen_lister_set_status(mount->target, "Could not mount PFS3 image.");
        if (mount->second_target != NULL)
            dopen_lister_set_status(mount->second_target, "Could not mount PFS3 image.");
        g_ptr_array_remove(manager->mounts, mount);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void open_existing_mount(PFS3Mount *mount, DOpenLister *target)
{
    if (target == NULL) {
        if (!mount->ready && mount->poll_id) mount->linux_pending = TRUE;
        else launch_linux_folder(mount);
        return;
    }
    if (!mount->ready && mount->poll_id) {
        if (!mount->target) mount->target = target;
        else if (target != mount->target) mount->second_target = target;
        dopen_lister_set_status(target, "Opening PFS3 volume…");
    } else if (mount_live(mount)) {
        dopen_lister_open_path(target, mount->mount_path);
    } else {
        show_error(mount->manager, "Mount disconnected", "Eject this volume before reopening it.");
    }
}

static void begin_mount(DOpenPFS3Manager *manager, GFile *image,
                        PFS3Partition *partition, gboolean writable,
                        DOpenLister *target)
{
    g_autofree char *image_path = g_file_get_path(image);
    g_autofree char *mount_path = NULL;
    g_autofree char *partition_text = NULL;
    g_autoptr(GSubprocessLauncher) launcher = NULL;
    g_autoptr(GError) error = NULL;
    GPtrArray *argv;
    PFS3Mount *existing;
    PFS3Mount *mount;

    existing = find_mount(manager, image_path);
    if (existing != NULL) {
        if (existing->partition == partition->index && existing->writable == writable) {
            open_existing_mount(existing, target);
            return;
        }
        show_error(manager, "Image already mounted",
                   "Eject the current mount before changing its partition or access mode.");
        return;
    }
    mount_path = g_build_filename(manager->mount_root, "volume-XXXXXX", NULL);
    if (g_mkdtemp(mount_path) == NULL) {
        show_error(manager, "Could not create mount point", g_strerror(errno));
        return;
    }
    mount = g_new0(PFS3Mount, 1);
    mount->manager = manager;
    mount->backing_fd = open(mount_path,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if (mount->backing_fd < 0) {
        show_error(manager,"Could not protect mount",g_strerror(errno));
        g_rmdir(mount_path); g_free(mount); return;
    }
    mount->image_path = g_strdup(image_path);
    mount->has_image_stat = g_stat(image_path, &mount->image_stat) == 0;
    mount->mount_path = g_steal_pointer(&mount_path);
    mount->label = g_strdup(partition->name != NULL && *partition->name != '\0'
                                ? partition->name : "PFS3");
    mount->partition = partition->index;
    mount->writable = writable;
    mount->target = target;
    mount->linux_pending = target == NULL;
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
        g_ptr_array_add(argv, g_strdup("--no-backup"));
    } else g_ptr_array_add(argv, g_strdup("--read-only"));
    g_ptr_array_add(argv, NULL);
    launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                         G_SUBPROCESS_FLAGS_STDERR_PIPE);
    mount->process = g_subprocess_launcher_spawnv(launcher,
                                                   (const char * const *)argv->pdata,
                                                   &error);
    g_ptr_array_unref(argv);
    if (mount->process == NULL) {
        show_error(manager, "Could not start PFS3 mount", error->message);
        mount_free(mount); return;
    }
    g_object_set_data(G_OBJECT(mount->process), "dopen-pfs3-mount", mount);
    g_subprocess_communicate_async(mount->process, NULL, NULL, helper_finished, NULL);
    g_ptr_array_add(manager->mounts, mount);
    if (target) dopen_lister_set_status(target,
        writable ? "Opening PFS3 image writable…" : "Opening PFS3 image read-only…");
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
        DOpenLister *target = data->default_target;
        if (gtk_check_button_get_active(GTK_CHECK_BUTTON(data->opposite_target)))
            target = data->default_target == data->manager->left
                ? data->manager->right : data->manager->left;
        if (selected < data->partitions->len) {
            begin_mount(data->manager, data->image,
                        g_ptr_array_index(data->partitions, selected),
                        writable, target);
        }
    } else if (response == 1001) {
        g_autofree char *path = g_file_get_path(data->image);
        PFS3Mount *mount = find_mount(data->manager, path);
        if (mount != NULL) {
            if (!unmount_one(mount)) return;
            g_ptr_array_remove(data->manager->mounts, mount);
        }
    }
    close_dialog_later(dialog);
}

static void show_image_dialog(DOpenPFS3Manager *manager, GFile *image,
                              GPtrArray *partitions, DOpenLister *target,
                              gboolean browse_only)
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons("PFS3 Image Actions",
        manager->window, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "Cancel", GTK_RESPONSE_CANCEL, "Mount / Open", GTK_RESPONSE_OK, NULL);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *partition_label = gtk_label_new("Partition");
    GtkWidget *partition_selector = gtk_combo_box_text_new();
    GtkWidget *mode_label = gtk_label_new("Access");
    GtkWidget *read_only = gtk_check_button_new_with_label("Read-only");
    GtkWidget *writable = gtk_check_button_new_with_label("Read & write");
    GtkWidget *target_label = gtk_label_new("Open in");
    GtkWidget *current = gtk_check_button_new_with_label("This lister");
    GtkWidget *opposite = gtk_check_button_new_with_label("Opposite lister");
    ImageDialogData *data = g_new0(ImageDialogData, 1);
    g_autofree char *image_path = g_file_get_path(image);
    PFS3Mount *existing = find_mount(manager, image_path);
    gboolean have_existing = existing != NULL;

    for (guint i = 0; i < partitions->len; i++) {
        PFS3Partition *partition = g_ptr_array_index(partitions, i);
        g_autofree char *size = g_format_size_full(partition->size, G_FORMAT_SIZE_IEC_UNITS);
        g_autofree char *text = g_strdup_printf("%s: — %s %s",
            partition->name, partition->dostype, partition->size ? size : "");
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(partition_selector), text);
    }
    if (have_existing) {
        gtk_widget_set_sensitive(read_only, FALSE);
        gtk_dialog_add_button(GTK_DIALOG(dialog),
            !existing->ready && existing->poll_id != 0 ? "Cancel opening" : "Eject mounted partition", 1001);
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
    gtk_check_button_set_group(GTK_CHECK_BUTTON(opposite), GTK_CHECK_BUTTON(current));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(current), TRUE);
    gtk_box_append(GTK_BOX(box), partition_label); gtk_box_append(GTK_BOX(box), partition_selector);
    gtk_box_append(GTK_BOX(box), mode_label); gtk_box_append(GTK_BOX(box), read_only);
    gtk_box_append(GTK_BOX(box), writable);
    gtk_box_append(GTK_BOX(box), target_label);
    gtk_box_append(GTK_BOX(box), current); gtk_box_append(GTK_BOX(box), opposite);
    gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), box);
    data->manager = manager; data->image = g_object_ref(image);
    data->partitions = g_ptr_array_ref(partitions); data->default_target = target;
    data->partition_selector = partition_selector;
    data->writable = writable;
    data->opposite_target = opposite;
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
    existing = find_mount(manager, path);
    if (existing != NULL) {
        open_existing_mount(existing, target);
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
        begin_mount(manager, image, partition, writable, target);
    } else show_image_dialog(manager, image, partitions, target, !writable);
    return TRUE;
}

gboolean dopen_pfs3_open_partition(DOpenPFS3Manager *manager, GFile *image,
                                  int index, gboolean writable, DOpenLister *target)
{
    g_autofree char *path = g_file_get_path(image);
    g_autofree char *lower = path ? g_ascii_strdown(path,-1) : NULL;
    g_autoptr(GError) error = NULL;
    g_autoptr(GPtrArray) parts = NULL;
    if (!path || (writable && (g_str_has_suffix(lower, ".bak") || g_access(path,W_OK)!=0))) {
        show_error(manager, "Cannot open image", "Choose a local writable image, or open read-only.");
        return FALSE;
    }
    PFS3Mount *existing = find_mount(manager,path);
    if (existing) {
        if (existing->partition == index && existing->writable == writable) {
            open_existing_mount(existing,target);
            return TRUE;
        }
        show_error(manager,"Image already open","Eject the image before changing partition or access mode.");
        return FALSE;
    }
    parts = probe_image(manager,image,&error);
    if (!parts) {
        show_error(manager,"Cannot inspect image",error->message);
        return FALSE;
    }
    for (guint i=0;i<parts->len;i++) {
        PFS3Partition *part = g_ptr_array_index(parts,i);
        if (part->index==index) {
            begin_mount(manager,image,part,writable,target);
            return TRUE;
        }
    }
    show_error(manager,"Partition not found","Refresh the image and select a supported partition.");
    return FALSE;
}

void dopen_pfs3_show_mounted_linux(DOpenPFS3Manager *manager, GFile *image)
{
    g_autofree char *path = g_file_get_path(image);
    PFS3Mount *mount = path ? find_mount(manager,path) : NULL;
    if (mount) open_existing_mount(mount,NULL);
    else show_error(manager,"Image is not mounted","Refresh the Drive Manager and choose a partition.");
}

gboolean dopen_pfs3_has_image(DOpenPFS3Manager *manager,const char *path)
{
    return manager && find_mount(manager,path) != NULL;
}

char *dopen_pfs3_mount_status(DOpenPFS3Manager *manager)
{
    if (!manager || !manager->mounts->len) return NULL;
    GString *text=g_string_new(NULL);
    for(guint i=0;i<manager->mounts->len;i++){
        PFS3Mount *m=g_ptr_array_index(manager->mounts,i);
        if(i) g_string_append(text,"  |  ");
        g_autofree char *name=g_path_get_basename(m->image_path);
        g_string_append_printf(text,"%s: %s · %s · %s",
            (m->linux_opened || m->linux_pending) ? "Linux / Files" : "Files",name,m->label,
            !m->ready?"Opening":!mount_live(m)?"Disconnected — eject and check":
            m->writable?"Read & write — Eject in Directory Open":"Read-only — Eject in Directory Open");
    }
    return g_string_free(text,FALSE);
}

gboolean dopen_pfs3_eject_image(DOpenPFS3Manager *manager, GFile *image)
{
    g_autofree char *path = g_file_get_path(image);
    if (!path) return FALSE;
    PFS3Mount *mount = find_mount(manager,path);
    if (!mount) {
        show_error(manager,"Image is not open in Directory Open","If another tool or emulator has it open, close it there.");
        return FALSE;
    }
    if (!unmount_one(mount)) return FALSE;
    g_ptr_array_remove(manager->mounts,mount);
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
    PFS3Mount *m = find_mount(manager, path);
    if (m != NULL) {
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
    active_manager = manager;
    manager->mounts = g_ptr_array_new_with_free_func((GDestroyNotify)mount_free);
    manager->helper = find_helper();
    manager->mount_root = g_build_filename(runtime != NULL ? runtime : g_get_user_cache_dir(),
                                            "dopen", "pfs3-mounts", NULL);
    g_mkdir_with_parents(manager->mount_root, 0700);
    /* Use the physical spelling that the kernel records in mountinfo. */
    g_autofree char *mount_root = realpath(manager->mount_root, NULL);
    if (mount_root != NULL) {
        g_free(manager->mount_root);
        manager->mount_root = g_steal_pointer(&mount_root);
    }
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
    if (active_manager == manager) active_manager = NULL;
    g_free(manager->helper); g_free(manager->mount_root);
    g_free(manager);
}
