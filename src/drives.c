/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "drives.h"
#include "cloud.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

typedef struct {
    char *name;
    char *path;
    gboolean is_assign;
} DriveEntry;

typedef struct {
    char *name;
    char *mount_path;
    char *source_path;
    gboolean writable;
    AmiDriveEjectFunc eject_func;
    gpointer eject_data;
} TemporaryMount;

struct _AmiDrives {
    GtkWidget *root;
    GtkWidget *list_box;
    GtkWidget *remove_button;
    GtkWidget *edit_button;
    GtkWidget *status_label;
    GtkWidget *cloud_manager;
    GtkWidget *cloud_manager_list;
    GtkWindow *parent;

    GPtrArray *entries;
    GPtrArray *temporary_mounts; /* TemporaryMount*; not persisted */
    GPtrArray *owned_cloud_mounts; /* char*; only mounts started by this process */
    char *config_path;

    AmiDriveOpenFunc open_func;
    gpointer open_data;

    int dragged_index;
};

static void attach_drive_drag(AmiDrives *self, GtkWidget *row);
static gboolean on_drive_drop(GtkDropTarget *target, const GValue *value,
                              double x, double y, gpointer user_data);

static void
entry_free(DriveEntry *entry)
{
    if (entry == NULL)
        return;
    g_free(entry->name);
    g_free(entry->path);
    g_free(entry);
}

static void
temporary_mount_free(TemporaryMount *mount)
{
    if (mount == NULL)
        return;
    g_free(mount->name);
    g_free(mount->mount_path);
    g_free(mount->source_path);
    g_free(mount);
}

static void
set_status(AmiDrives *self, const char *message)
{
    gtk_label_set_text(GTK_LABEL(self->status_label),
                       message != NULL ? message : "");
}

static char *
normalise_name(const char *name)
{
    g_autofree char *copy = g_strdup(name != NULL ? name : "Drive");
    g_strstrip(copy);
    while (g_str_has_suffix(copy, ":"))
        copy[strlen(copy) - 1] = '\0';
    return *copy != '\0' ? g_steal_pointer(&copy) : g_strdup("Drive");
}

static char *
suggested_name_for_path(const char *path)
{
    g_autofree char *canonical = g_canonicalize_filename(path != NULL ? path : g_get_home_dir(), NULL);
    g_autofree char *basename = NULL;

    if (g_strcmp0(canonical, G_DIR_SEPARATOR_S) == 0)
        return g_strdup("Root");
    basename = g_path_get_basename(canonical);
    if (basename == NULL || *basename == '\0' || g_strcmp0(basename, ".") == 0)
        return g_strdup("Drive");
    return normalise_name(basename);
}

static GtkWidget *
make_drive_row(const DriveEntry *entry)
{
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    GtkWidget *icon = gtk_image_new_from_icon_name(
        entry->is_assign ? "emblem-symbolic-link-symbolic"
                         : "drive-harddisk-symbolic");
    g_autofree char *display_name = g_strdup_printf("%s:", entry->name);
    GtkWidget *label = gtk_label_new(display_name);

    gtk_widget_set_margin_start(box, 5);
    gtk_widget_set_margin_end(box, 5);
    gtk_widget_set_margin_top(box, 4);
    gtk_widget_set_margin_bottom(box, 4);

    gtk_image_set_pixel_size(GTK_IMAGE(icon), 17);
    gtk_box_append(GTK_BOX(box), icon);

    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_box_append(GTK_BOX(box), label);

    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    gtk_widget_set_tooltip_text(row, entry->path);
    g_object_set_data_full(G_OBJECT(row),
                           "drive-path",
                           g_strdup(entry->path),
                           g_free);
    return row;
}

static void
on_temporary_eject_clicked(GtkButton *button, gpointer user_data)
{
    TemporaryMount *mount = user_data;
    (void)button;
    if (mount->eject_func != NULL)
        mount->eject_func(mount->mount_path, mount->eject_data);
}

static GtkWidget *
make_temporary_mount_row(TemporaryMount *mount)
{
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    GtkWidget *icon = gtk_image_new_from_icon_name("drive-harddisk-symbolic");
    g_autofree char *display = g_strdup_printf("%s:", mount->name);
    g_autofree char *tooltip = g_strdup_printf("%s PFS3 mount\n%s",
        mount->writable ? "Writable" : "Read-only", mount->source_path);
    GtkWidget *label = gtk_label_new(display);
    GtkWidget *eject = gtk_button_new_from_icon_name("media-eject-symbolic");

    gtk_widget_set_margin_start(box, 5);
    gtk_widget_set_margin_end(box, 3);
    gtk_widget_set_margin_top(box, 3);
    gtk_widget_set_margin_bottom(box, 3);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 17);
    gtk_box_append(GTK_BOX(box), icon);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_box_append(GTK_BOX(box), label);
    gtk_widget_add_css_class(eject, "flat");
    gtk_widget_set_tooltip_text(eject, "Eject PFS3 image safely");
    g_signal_connect(eject, "clicked", G_CALLBACK(on_temporary_eject_clicked), mount);
    gtk_box_append(GTK_BOX(box), eject);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    gtk_widget_set_tooltip_text(row, tooltip);
    g_object_set_data_full(G_OBJECT(row), "drive-path",
                           g_strdup(mount->mount_path), g_free);
    g_object_set_data(G_OBJECT(row), "dopen-temporary-mount", mount);
    return row;
}

static void
clear_list_box(GtkListBox *list_box)
{
    GtkWidget *child;

    if (list_box == NULL)
        return;
    child = gtk_widget_get_first_child(GTK_WIDGET(list_box));
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(list_box, child);
        child = next;
    }
}

static GtkWidget *
make_cloud_row(const char *remote_name)
{
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    GtkWidget *icon = gtk_image_new_from_icon_name("folder-remote-symbolic");
    GtkWidget *label = gtk_label_new(remote_name);
    g_autofree char *tooltip = g_strdup_printf("Open rclone remote %s:", remote_name);

    gtk_widget_set_margin_start(box, 5);
    gtk_widget_set_margin_end(box, 5);
    gtk_widget_set_margin_top(box, 4);
    gtk_widget_set_margin_bottom(box, 4);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 17);
    gtk_box_append(GTK_BOX(box), icon);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_box_append(GTK_BOX(box), label);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    gtk_widget_set_tooltip_text(row, tooltip);
    g_object_set_data_full(G_OBJECT(row),
                           "dopen-cloud-remote",
                           g_strdup(remote_name),
                           g_free);
    return row;
}

static GtkWidget *
make_cloud_message_row(const char *message)
{
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *label = gtk_label_new(message);

    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_widget_set_margin_start(label, 14);
    gtk_widget_set_margin_end(label, 5);
    gtk_widget_set_margin_top(label, 5);
    gtk_widget_set_margin_bottom(label, 5);
    gtk_widget_add_css_class(label, "dim-label");
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
    return row;
}

static void
populate_cloud_manager_list(GtkListBox *list_box,
                            GPtrArray *remotes,
                            const char *error_message)
{
    clear_list_box(list_box);
    if (remotes != NULL && remotes->len > 0) {
        for (guint i = 0; i < remotes->len; i++) {
            DOpenCloudRemote *remote = g_ptr_array_index(remotes, i);
            gtk_list_box_append(list_box, make_cloud_row(remote->name));
        }
    } else {
        gtk_list_box_append(list_box,
                            make_cloud_message_row(error_message != NULL
                                                       ? error_message
                                                       : "No cloud accounts configured"));
    }
}

static void
append_cloud_rows(GtkListBox *list_box, GPtrArray *remotes)
{
    if (remotes == NULL)
        return;
    for (guint i = 0; i < remotes->len; i++) {
        DOpenCloudRemote *remote = g_ptr_array_index(remotes, i);
        gtk_list_box_append(list_box, make_cloud_row(remote->name));
    }
}

static void
rebuild_drive_rows_with_remotes(AmiDrives *self, GPtrArray *remotes)
{
    clear_list_box(GTK_LIST_BOX(self->list_box));
    for (guint i = 0; i < self->entries->len; i++)
        {
            GtkWidget *row = make_drive_row(g_ptr_array_index(self->entries, i));
            attach_drive_drag(self, row);
            gtk_list_box_append(GTK_LIST_BOX(self->list_box), row);
        }
    for (guint i = 0; i < self->temporary_mounts->len; i++)
        gtk_list_box_append(GTK_LIST_BOX(self->list_box),
                            make_temporary_mount_row(
                                g_ptr_array_index(self->temporary_mounts, i)));
    append_cloud_rows(GTK_LIST_BOX(self->list_box), remotes);
    gtk_widget_set_sensitive(self->remove_button, FALSE);
    gtk_widget_set_sensitive(self->edit_button, FALSE);
}

static void
reload_cloud_rows(AmiDrives *self)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GPtrArray) remotes = dopen_cloud_list_remotes(&error);
    const char *message = error != NULL ? error->message : NULL;

    rebuild_drive_rows_with_remotes(self, remotes);
    if (self->cloud_manager_list != NULL)
        populate_cloud_manager_list(GTK_LIST_BOX(self->cloud_manager_list),
                                    remotes,
                                    message);
}

static gboolean
owned_mount_contains(AmiDrives *self, const char *path)
{
    for (guint i = 0; i < self->owned_cloud_mounts->len; i++) {
        if (g_strcmp0(g_ptr_array_index(self->owned_cloud_mounts, i), path) == 0)
            return TRUE;
    }
    return FALSE;
}

typedef struct {
    char *remote;
} CloudMountTaskData;

static void
cloud_mount_task_data_free(CloudMountTaskData *data)
{
    if (data == NULL)
        return;
    g_free(data->remote);
    g_free(data);
}

static void
cloud_mount_worker(GTask *task,
                   gpointer source_object,
                   gpointer task_data,
                   GCancellable *cancellable)
{
    CloudMountTaskData *data = task_data;
    g_autoptr(GError) error = NULL;
    DOpenCloudMountResult *result;

    (void)source_object;
    (void)cancellable;
    result = dopen_cloud_mount_remote(data->remote, &error);
    if (result == NULL) {
        if (error == NULL)
            g_set_error_literal(&error,
                                G_IO_ERROR,
                                G_IO_ERROR_FAILED,
                                "Unknown cloud mount error.");
        g_task_return_error(task, g_steal_pointer(&error));
    } else
        g_task_return_pointer(task,
                              result,
                              (GDestroyNotify)dopen_cloud_mount_result_free);
}

static void
cloud_mount_finished(GObject *source_object,
                     GAsyncResult *result,
                     gpointer user_data)
{
    GtkWidget *root = GTK_WIDGET(source_object);
    AmiDrives *self = g_object_get_data(G_OBJECT(root), "ami-drives-state");
    g_autoptr(GError) error = NULL;
    g_autoptr(DOpenCloudMountResult) mount = NULL;

    (void)user_data;
    if (self == NULL)
        return;

    mount = g_task_propagate_pointer(G_TASK(result), &error);
    if (mount == NULL) {
        g_autofree char *message = g_strdup_printf("Cloud could not be opened: %s",
                                                   error != NULL
                                                       ? error->message
                                                       : "unknown rclone error");
        set_status(self, message);
        return;
    }

    /* GTask keeps the sidebar alive while rclone starts, but the main window
     * may have been closed in the meantime. Do not call the stale open_data
     * callback after the sidebar has been detached from a window. */
    if (gtk_widget_get_root(root) == NULL) {
        if (mount->mounted_by_dopen)
            dopen_cloud_unmount_path(mount->mount_path, NULL);
        return;
    }

    if (mount->mounted_by_dopen &&
        !owned_mount_contains(self, mount->mount_path)) {
        g_ptr_array_add(self->owned_cloud_mounts, g_strdup(mount->mount_path));
    }
    set_status(self, "Cloud account opened. Dragging to or from Cloud copies by default.");
    if (self->open_func != NULL)
        self->open_func(mount->mount_path, self->open_data);
}

static void
open_cloud_remote(AmiDrives *self, const char *remote)
{
    GTask *task;
    CloudMountTaskData *data;
    g_autofree char *message = NULL;

    if (remote == NULL || *remote == '\0')
        return;

    message = g_strdup_printf("Opening %s…", remote);
    set_status(self, message);
    data = g_new0(CloudMountTaskData, 1);
    data->remote = g_strdup(remote);
    task = g_task_new(self->root, NULL, cloud_mount_finished, NULL);
    g_task_set_task_data(task,
                         data,
                         (GDestroyNotify)cloud_mount_task_data_free);
    g_task_run_in_thread(task, cloud_mount_worker);
    g_object_unref(task);
}

static void
cloud_config_child_finished(GPid pid, gint wait_status, gpointer user_data)
{
    GtkWidget *root = user_data;
    AmiDrives *self = g_object_get_data(G_OBJECT(root), "ami-drives-state");

    (void)wait_status;
    g_spawn_close_pid(pid);
    if (self != NULL) {
        reload_cloud_rows(self);
        set_status(self, "Cloud account list refreshed.");
    }
    g_object_unref(root);
}

static gboolean
open_rclone_config(AmiDrives *self)
{
    g_autofree char *terminal = dopen_cloud_find_terminal();
    g_autofree char *rclone = g_find_program_in_path("rclone");
    g_autoptr(GError) error = NULL;
    GPid pid = 0;
    char *argv_default[] = {terminal, "-e", rclone, "config", NULL};
    char *argv_gnome[] = {terminal, "--", rclone, "config", NULL};
    char *argv_foot[] = {terminal, rclone, "config", NULL};
    char **argv = argv_default;
    g_autofree char *basename = terminal != NULL ? g_path_get_basename(terminal) : NULL;

    if (rclone == NULL) {
        set_status(self, "Install FUSE and a current official rclone release; see install-dependencies.sh");
        return FALSE;
    }
    if (terminal == NULL) {
        set_status(self, "No terminal was found. Run 'rclone config' in a terminal, then press Refresh.");
        return FALSE;
    }
    if (g_strcmp0(basename, "gnome-terminal") == 0)
        argv = argv_gnome;
    else if (g_strcmp0(basename, "foot") == 0)
        argv = argv_foot;

    if (!g_spawn_async(NULL,
                       argv,
                       NULL,
                       G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD,
                       NULL,
                       NULL,
                       &pid,
                       &error)) {
        g_autofree char *message = g_strdup_printf("Could not open rclone setup: %s",
                                                   error->message);
        set_status(self, message);
        return FALSE;
    }

    g_child_watch_add(pid,
                      cloud_config_child_finished,
                      g_object_ref(self->root));
    set_status(self, "rclone account setup opened. Add, edit or remove any number of accounts.");
    return TRUE;
}

static void
on_cloud_config_clicked(GtkButton *button, gpointer user_data)
{
    AmiDrives *self = user_data;
    (void)button;
    open_rclone_config(self);
}

static void
on_cloud_refresh_clicked(GtkButton *button, gpointer user_data)
{
    AmiDrives *self = user_data;
    (void)button;
    reload_cloud_rows(self);
    set_status(self, "Cloud account list refreshed.");
}

static void
on_cloud_manager_destroy(GtkWidget *widget, gpointer user_data)
{
    AmiDrives *self = user_data;
    (void)widget;
    self->cloud_manager = NULL;
    self->cloud_manager_list = NULL;
}

static void
show_cloud_manager(AmiDrives *self)
{
    GtkWidget *window;
    GtkWidget *root;
    GtkWidget *heading;
    GtkWidget *description;
    GtkWidget *scroller;
    GtkWidget *buttons;
    GtkWidget *configure;
    GtkWidget *refresh;
    GtkWidget *close;

    if (self->cloud_manager != NULL) {
        gtk_window_present(GTK_WINDOW(self->cloud_manager));
        return;
    }

    window = gtk_window_new();
    self->cloud_manager = window;
    gtk_window_set_title(GTK_WINDOW(window), "Directory Open — Cloud Accounts");
    gtk_window_set_transient_for(GTK_WINDOW(window), self->parent);
    gtk_window_set_modal(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 520, 390);
    g_signal_connect(window,
                     "destroy",
                     G_CALLBACK(on_cloud_manager_destroy),
                     self);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(root, 14);
    gtk_widget_set_margin_end(root, 14);
    gtk_widget_set_margin_top(root, 14);
    gtk_widget_set_margin_bottom(root, 14);
    gtk_window_set_child(GTK_WINDOW(window), root);

    heading = gtk_label_new("Cloud Accounts");
    gtk_widget_add_css_class(heading, "title-2");
    gtk_label_set_xalign(GTK_LABEL(heading), 0.0f);
    gtk_box_append(GTK_BOX(root), heading);

    description = gtk_label_new(
        "Directory Open uses rclone for cloud accounts. Configure Accounts opens "
        "rclone's guided setup; you can add multiple OneDrive, Google Drive, Dropbox, "
        "WebDAV, SFTP and other accounts. Each account appears in the Drives list.");
    gtk_label_set_wrap(GTK_LABEL(description), TRUE);
    gtk_label_set_xalign(GTK_LABEL(description), 0.0f);
    gtk_box_append(GTK_BOX(root), description);

    self->cloud_manager_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->cloud_manager_list),
                                    GTK_SELECTION_NONE);
    gtk_widget_add_css_class(self->cloud_manager_list, "boxed-list");
    scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller),
                                  self->cloud_manager_list);
    gtk_widget_set_vexpand(scroller, TRUE);
    gtk_box_append(GTK_BOX(root), scroller);

    buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    configure = gtk_button_new_with_label("Configure Accounts…");
    refresh = gtk_button_new_with_label("Refresh");
    close = gtk_button_new_with_label("Close");
    g_signal_connect(configure, "clicked", G_CALLBACK(on_cloud_config_clicked), self);
    g_signal_connect(refresh, "clicked", G_CALLBACK(on_cloud_refresh_clicked), self);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy), window);
    gtk_box_append(GTK_BOX(buttons), configure);
    gtk_box_append(GTK_BOX(buttons), refresh);
    gtk_box_append(GTK_BOX(buttons), close);
    gtk_box_append(GTK_BOX(root), buttons);

    reload_cloud_rows(self);
    gtk_window_present(GTK_WINDOW(window));
}

static void
save_entries(AmiDrives *self)
{
    g_autoptr(GKeyFile) key_file = g_key_file_new();
    g_autofree char *directory = g_path_get_dirname(self->config_path);
    g_autofree char *data = NULL;
    gsize length = 0;
    g_autoptr(GError) error = NULL;

    g_key_file_set_integer(key_file,
                           "General",
                           "Count",
                           (gint)self->entries->len);

    for (guint i = 0; i < self->entries->len; i++) {
        const DriveEntry *entry = g_ptr_array_index(self->entries, i);
        g_autofree char *group = g_strdup_printf("Drive %u", i);

        g_key_file_set_string(key_file, group, "Name", entry->name);
        g_key_file_set_string(key_file, group, "Path", entry->path);
        g_key_file_set_string(key_file,
                              group,
                              "Kind",
                              entry->is_assign ? "Assign" : "Drive");
    }

    data = g_key_file_to_data(key_file, &length, NULL);
    g_mkdir_with_parents(directory, 0700);

    if (!g_file_set_contents(self->config_path,
                             data,
                             (gssize)length,
                             &error)) {
        g_autofree char *message = g_strdup_printf("Could not save drives: %s",
                                                    error->message);
        set_status(self, message);
    }
}

static gboolean
path_already_added(AmiDrives *self, const char *path)
{
    for (guint i = 0; i < self->entries->len; i++) {
        const DriveEntry *entry = g_ptr_array_index(self->entries, i);
        if (g_strcmp0(entry->path, path) == 0)
            return TRUE;
    }
    return FALSE;
}

static gboolean
name_already_added(AmiDrives *self, const char *name)
{
    for (guint i = 0; i < self->entries->len; i++) {
        const DriveEntry *entry = g_ptr_array_index(self->entries, i);
        if (g_ascii_strcasecmp(entry->name, name) == 0)
            return TRUE;
    }
    return FALSE;
}

static void
append_entry(AmiDrives *self, DriveEntry *entry)
{
    g_ptr_array_add(self->entries, entry);
    {
        GtkWidget *row = make_drive_row(entry);
        attach_drive_drag(self, row);
        gtk_list_box_insert(GTK_LIST_BOX(self->list_box), row,
                            (int)self->entries->len - 1);
    }
}

static void
load_entries(AmiDrives *self)
{
    g_autoptr(GKeyFile) key_file = g_key_file_new();
    g_autoptr(GError) error = NULL;
    gint count;

    if (!g_key_file_load_from_file(key_file,
                                   self->config_path,
                                   G_KEY_FILE_NONE,
                                   &error)) {
        if (!g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
            set_status(self, "Drive list could not be read; starting empty.");
        return;
    }

    count = g_key_file_get_integer(key_file, "General", "Count", NULL);
    for (gint i = 0; i < MAX(count, 0); i++) {
        g_autofree char *group = g_strdup_printf("Drive %d", i);
        g_autofree char *name = g_key_file_get_string(key_file, group, "Name", NULL);
        g_autofree char *path = g_key_file_get_string(key_file, group, "Path", NULL);
        g_autofree char *kind = g_key_file_get_string(key_file, group, "Kind", NULL);
        DriveEntry *entry;

        if (name == NULL || path == NULL)
            continue;

        entry = g_new0(DriveEntry, 1);
        entry->name = normalise_name(name);
        entry->path = g_strdup(path);
        entry->is_assign = g_strcmp0(kind, "Assign") == 0;
        append_entry(self, entry);
    }
}

static void
on_drive_activated(GtkListBox *box,
                   GtkListBoxRow *row,
                   gpointer user_data)
{
    AmiDrives *self = user_data;
    const char *path = g_object_get_data(G_OBJECT(row), "drive-path");
    const char *remote = g_object_get_data(G_OBJECT(row), "dopen-cloud-remote");

    (void)box;
    if (remote != NULL)
        open_cloud_remote(self, remote);
    else if (path != NULL && self->open_func != NULL)
        self->open_func(path, self->open_data);
}

static void
on_drive_selected(GtkListBox *box,
                  GtkListBoxRow *row,
                  gpointer user_data)
{
    AmiDrives *self = user_data;
    gboolean editable = row != NULL &&
        g_object_get_data(G_OBJECT(row), "drive-path") != NULL &&
        g_object_get_data(G_OBJECT(row), "dopen-temporary-mount") == NULL &&
        (guint)gtk_list_box_row_get_index(row) < self->entries->len;

    (void)box;
    gtk_widget_set_sensitive(self->remove_button, editable);
    gtk_widget_set_sensitive(self->edit_button, editable);
}

typedef struct {
    AmiDrives *self;
    guint index;
    GtkWidget *name_entry;
    GtkWidget *path_entry;
} EditDriveData;

static void
rebuild_drive_rows(AmiDrives *self)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GPtrArray) remotes = dopen_cloud_list_remotes(&error);

    rebuild_drive_rows_with_remotes(self, remotes);
}

static gboolean
name_used_by_other_entry(AmiDrives *self, const char *name, guint except_index)
{
    for (guint i = 0; i < self->entries->len; i++) {
        DriveEntry *entry = g_ptr_array_index(self->entries, i);
        if (i != except_index && g_ascii_strcasecmp(entry->name, name) == 0)
            return TRUE;
    }
    return FALSE;
}

static void
on_edit_drive_response(GtkDialog *dialog, int response, gpointer user_data)
{
    EditDriveData *data = user_data;

    if (response == GTK_RESPONSE_OK && data->index < data->self->entries->len) {
        const char *entered_name = gtk_editable_get_text(GTK_EDITABLE(data->name_entry));
        const char *entered_path = gtk_editable_get_text(GTK_EDITABLE(data->path_entry));
        g_autofree char *name = normalise_name(entered_name);
        g_autofree char *path = NULL;
        DriveEntry *entry = g_ptr_array_index(data->self->entries, data->index);

        if (entered_path == NULL || *entered_path == '\0') {
            set_status(data->self, "Enter an existing local target directory.");
            return;
        }
        path = g_canonicalize_filename(entered_path, NULL);
        if (!g_file_test(path, G_FILE_TEST_IS_DIR)) {
            set_status(data->self, "The target must be an existing local directory.");
            return;
        }
        if (name_used_by_other_entry(data->self, name, data->index)) {
            set_status(data->self, "That name is already used by another drive or assign.");
            return;
        }

        g_free(entry->name);
        g_free(entry->path);
        entry->name = g_steal_pointer(&name);
        entry->path = g_steal_pointer(&path);
        save_entries(data->self);
        rebuild_drive_rows(data->self);
        set_status(data->self, "Named location updated.");
    }

    gtk_window_destroy(GTK_WINDOW(dialog));
    g_free(data);
}

static void
on_edit_clicked(GtkButton *button, gpointer user_data)
{
    AmiDrives *self = user_data;
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(self->list_box));
    GtkWidget *dialog;
    GtkWidget *area;
    GtkWidget *grid;
    GtkWidget *name_entry;
    GtkWidget *path_entry;
    EditDriveData *data;
    int index;
    DriveEntry *entry;

    (void)button;
    if (row == NULL)
        return;
    index = gtk_list_box_row_get_index(row);
    if (index < 0 || (guint)index >= self->entries->len)
        return;
    entry = g_ptr_array_index(self->entries, (guint)index);

    dialog = gtk_dialog_new_with_buttons("Edit named location",
                                         self->parent,
                                         GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                         "Cancel", GTK_RESPONSE_CANCEL,
                                         "Save", GTK_RESPONSE_OK,
                                         NULL);
    area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_widget_set_margin_start(grid, 14);
    gtk_widget_set_margin_end(grid, 14);
    gtk_widget_set_margin_top(grid, 12);
    gtk_widget_set_margin_bottom(grid, 12);

    name_entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(name_entry), entry->name);
    path_entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(path_entry), entry->path);
    gtk_widget_set_hexpand(path_entry, TRUE);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Name"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), name_entry, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Target"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), path_entry, 1, 1, 1, 1);
    gtk_box_append(GTK_BOX(area), grid);

    data = g_new0(EditDriveData, 1);
    data->self = self;
    data->index = (guint)index;
    data->name_entry = name_entry;
    data->path_entry = path_entry;
    g_signal_connect(dialog, "response", G_CALLBACK(on_edit_drive_response), data);
    gtk_window_present(GTK_WINDOW(dialog));
}

static gboolean
empty_trash_contents(GError **error)
{
    g_autoptr(GFile) trash = g_file_new_for_uri("trash:///");
    g_autoptr(GFileEnumerator) enumerator = NULL;

    enumerator = g_file_enumerate_children(trash,
                                           G_FILE_ATTRIBUTE_STANDARD_NAME,
                                           G_FILE_QUERY_INFO_NONE,
                                           NULL,
                                           error);
    if (enumerator == NULL)
        return FALSE;

    while (TRUE) {
        g_autoptr(GFileInfo) info = g_file_enumerator_next_file(enumerator,
                                                                NULL,
                                                                error);
        if (info == NULL)
            break;

        const char *name = g_file_info_get_name(info);
        g_autoptr(GFile) child = g_file_get_child(trash, name);
        if (!g_file_delete(child, NULL, error))
            return FALSE;
    }

    return error == NULL || *error == NULL;
}

static void
on_empty_trash_response(GObject *source_object,
                        GAsyncResult *result,
                        gpointer user_data)
{
    AmiDrives *self = user_data;
    g_autoptr(GError) error = NULL;
    int response = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source_object),
                                                   result,
                                                   &error);

    if (error != NULL || response != 1)
        return;

    if (!empty_trash_contents(&error))
        set_status(self, error != NULL ? error->message : "Trash could not be emptied.");
    else
        set_status(self, "Trash emptied.");
}

static void
on_empty_trash_clicked(GtkButton *button, gpointer user_data)
{
    AmiDrives *self = user_data;
    GtkAlertDialog *dialog = gtk_alert_dialog_new("Permanently delete all items in Trash?");
    const char *buttons[] = {"Cancel", "Empty Trash", NULL};

    (void)button;
    gtk_alert_dialog_set_detail(dialog, "This cannot be undone.");
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_choose(dialog,
                            self->parent,
                            NULL,
                            on_empty_trash_response,
                            self);
    g_object_unref(dialog);
}

static void
on_folder_selected(GObject *source_object,
                   GAsyncResult *result,
                   gpointer user_data)
{
    AmiDrives *self = user_data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) folder = NULL;
    g_autofree char *path = NULL;
    g_autofree char *basename = NULL;
    DriveEntry *entry;

    folder = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source_object),
                                                   result,
                                                   &error);
    if (folder == NULL) {
        if (error != NULL &&
            !g_error_matches(error,
                             GTK_DIALOG_ERROR,
                             GTK_DIALOG_ERROR_DISMISSED)) {
            set_status(self, error->message);
        }
        return;
    }

    path = g_file_get_path(folder);
    if (path == NULL) {
        set_status(self, "Only local folders can be added as drives.");
        return;
    }

    if (path_already_added(self, path)) {
        set_status(self, "That folder is already in the drive list.");
        return;
    }

    basename = suggested_name_for_path(path);
    entry = g_new0(DriveEntry, 1);
    entry->name = g_steal_pointer(&basename);
    entry->path = g_strdup(path);
    entry->is_assign = FALSE;

    append_entry(self, entry);
    save_entries(self);
    set_status(self, "Drive added.");
}

static void
on_add_clicked(GtkButton *button, gpointer user_data)
{
    AmiDrives *self = user_data;
    GtkFileDialog *dialog = gtk_file_dialog_new();

    (void)button;
    gtk_file_dialog_set_title(dialog, "Add folder as drive");
    gtk_file_dialog_set_accept_label(dialog, "Add Drive");
    gtk_file_dialog_select_folder(dialog,
                                  self->parent,
                                  NULL,
                                  on_folder_selected,
                                  self);
    g_object_unref(dialog);
}

static void
on_remove_clicked(GtkButton *button, gpointer user_data)
{
    AmiDrives *self = user_data;
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(self->list_box));
    int index;

    (void)button;
    if (row == NULL)
        return;

    index = gtk_list_box_row_get_index(row);
    if (index < 0 || (guint)index >= self->entries->len)
        return;

    g_ptr_array_remove_index(self->entries, (guint)index);
    gtk_list_box_remove(GTK_LIST_BOX(self->list_box), GTK_WIDGET(row));
    save_entries(self);
    set_status(self, "Drive or assign removed.");
}

static void
ami_drives_free(gpointer data)
{
    AmiDrives *self = data;

    if (self->cloud_manager != NULL)
        gtk_window_destroy(GTK_WINDOW(self->cloud_manager));
    if (self->owned_cloud_mounts != NULL) {
        for (guint i = 0; i < self->owned_cloud_mounts->len; i++) {
            const char *path = g_ptr_array_index(self->owned_cloud_mounts, i);
            dopen_cloud_unmount_path(path, NULL);
        }
    }
    g_clear_pointer(&self->owned_cloud_mounts, g_ptr_array_unref);
    g_clear_pointer(&self->temporary_mounts, g_ptr_array_unref);
    g_clear_pointer(&self->entries, g_ptr_array_unref);
    g_free(self->config_path);
    g_free(self);
}


static GdkContentProvider *
on_drive_drag_prepare(GtkDragSource *source, double x, double y, gpointer user_data)
{
    AmiDrives *self = user_data;
    GtkWidget *row_widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
    GtkListBoxRow *row = GTK_LIST_BOX_ROW(row_widget);
    int index = gtk_list_box_row_get_index(row);
    (void)x; (void)y;

    if (index < 0 || (guint)index >= self->entries->len)
        return NULL; /* Cloud entries are managed by rclone and remain after assigns. */
    self->dragged_index = index;
    return gdk_content_provider_new_typed(G_TYPE_INT, index);
}

static gboolean
on_drive_drop(GtkDropTarget *target, const GValue *value, double x, double y, gpointer user_data)
{
    AmiDrives *self = user_data;
    GtkWidget *list = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    GtkListBoxRow *row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(list), (int)y);
    int from = self->dragged_index;
    int to = row != NULL ? gtk_list_box_row_get_index(row) : (int)self->entries->len - 1;
    gpointer entry;
    (void)value; (void)x;

    if (from < 0 || (guint)from >= self->entries->len)
        return FALSE;
    if (to < 0) to = 0;
    if ((guint)to >= self->entries->len) to = (int)self->entries->len - 1;
    if (from == to) return TRUE;

    entry = g_ptr_array_steal_index(self->entries, (guint)from);
    if (from < to) to--;
    g_ptr_array_insert(self->entries, (guint)MAX(to, 0), entry);
    save_entries(self);
    reload_cloud_rows(self);
    set_status(self, "Drive order saved.");
    return TRUE;
}

static void
attach_drive_drag(AmiDrives *self, GtkWidget *row)
{
    GtkDragSource *drag = gtk_drag_source_new();
    gtk_drag_source_set_actions(drag, GDK_ACTION_MOVE);
    g_signal_connect(drag, "prepare", G_CALLBACK(on_drive_drag_prepare), self);
    gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(drag));
}

static void
on_sidebar_trash_clicked(GtkButton *button, gpointer user_data)
{
    AmiDrives *self = user_data;
    (void)button;
    ami_drives_open_trash(self);
}

AmiDrives *
ami_drives_new(GtkWindow *parent,
               AmiDriveOpenFunc open_func,
               gpointer user_data)
{
    AmiDrives *self = g_new0(AmiDrives, 1);
    GtkWidget *header;
    GtkWidget *title;
    GtkWidget *scroller;
    GtkWidget *add_button;
    GtkWidget *trash_button;

    self->parent = parent;
    self->open_func = open_func;
    self->open_data = user_data;
    self->entries = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
    self->temporary_mounts = g_ptr_array_new_with_free_func(
        (GDestroyNotify)temporary_mount_free);
    self->owned_cloud_mounts = g_ptr_array_new_with_free_func(g_free);
    self->dragged_index = -1;
    self->config_path = g_build_filename(g_get_user_config_dir(),
                                         "dopen",
                                         "drives.ini",
                                         NULL);

    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_widget_add_css_class(self->root, "dopen-compact");
    gtk_widget_set_size_request(self->root, 126, -1);
    gtk_widget_set_margin_start(self->root, 5);
    gtk_widget_set_margin_end(self->root, 5);
    gtk_widget_set_margin_top(self->root, 5);
    gtk_widget_set_margin_bottom(self->root, 5);
    gtk_widget_add_css_class(self->root, "sidebar");
    g_object_set_data_full(G_OBJECT(self->root),
                           "ami-drives-state",
                           self,
                           ami_drives_free);

    header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    gtk_widget_add_css_class(header, "drive-header");

    title = gtk_label_new("Drives");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_set_hexpand(title, TRUE);
    gtk_widget_add_css_class(title, "heading");
    gtk_box_append(GTK_BOX(header), title);

    add_button = gtk_button_new_from_icon_name("list-add-symbolic");
    gtk_widget_set_tooltip_text(add_button, "Add folder as drive");
    g_signal_connect(add_button, "clicked", G_CALLBACK(on_add_clicked), self);
    gtk_box_append(GTK_BOX(header), add_button);

    self->edit_button = gtk_button_new_from_icon_name("document-edit-symbolic");
    gtk_widget_set_tooltip_text(self->edit_button,
                                "Rename or retarget selected drive or assign");
    gtk_widget_set_sensitive(self->edit_button, FALSE);
    g_signal_connect(self->edit_button,
                     "clicked",
                     G_CALLBACK(on_edit_clicked),
                     self);
    gtk_box_append(GTK_BOX(header), self->edit_button);

    self->remove_button = gtk_button_new_from_icon_name("list-remove-symbolic");
    gtk_widget_set_tooltip_text(self->remove_button,
                                "Remove selected drive or assign");
    gtk_widget_set_sensitive(self->remove_button, FALSE);
    g_signal_connect(self->remove_button,
                     "clicked",
                     G_CALLBACK(on_remove_clicked),
                     self);
    gtk_box_append(GTK_BOX(header), self->remove_button);

    trash_button = gtk_button_new_from_icon_name("user-trash-symbolic");
    gtk_widget_set_tooltip_text(trash_button, "Open Trash");
    g_signal_connect(trash_button, "clicked",
                     G_CALLBACK(on_sidebar_trash_clicked), self);
    gtk_box_append(GTK_BOX(header), trash_button);
    gtk_box_append(GTK_BOX(self->root), header);

    self->list_box = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->list_box),
                                    GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(self->list_box), TRUE);
    gtk_widget_add_css_class(self->list_box, "navigation-sidebar");
    {
        GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_INT, GDK_ACTION_MOVE);
        g_signal_connect(drop, "drop", G_CALLBACK(on_drive_drop), self);
        gtk_widget_add_controller(self->list_box, GTK_EVENT_CONTROLLER(drop));
    }
    g_signal_connect(self->list_box,
                     "row-activated",
                     G_CALLBACK(on_drive_activated),
                     self);
    g_signal_connect(self->list_box,
                     "row-selected",
                     G_CALLBACK(on_drive_selected),
                     self);

    scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), self->list_box);
    gtk_widget_set_vexpand(scroller, TRUE);
    gtk_box_append(GTK_BOX(self->root), scroller);

    self->status_label = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(self->status_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(self->status_label), 0.0f);
    gtk_widget_add_css_class(self->status_label, "dim-label");
    gtk_box_append(GTK_BOX(self->root), self->status_label);


    load_entries(self);
    reload_cloud_rows(self);
    return self;
}

void
ami_drives_show_cloud_accounts(AmiDrives *drives)
{
    g_return_if_fail(drives != NULL);
    show_cloud_manager(drives);
}

void
ami_drives_reload_cloud_accounts(AmiDrives *drives)
{
    g_return_if_fail(drives != NULL);
    reload_cloud_rows(drives);
    set_status(drives, "Cloud account list refreshed.");
}

void
ami_drives_open_trash(AmiDrives *drives)
{
    g_return_if_fail(drives != NULL);
    if (drives->open_func != NULL)
        drives->open_func("trash:///", drives->open_data);
}

void
ami_drives_empty_trash(AmiDrives *drives)
{
    g_return_if_fail(drives != NULL);
    on_empty_trash_clicked(NULL, drives);
}

GtkWidget *
ami_drives_get_widget(AmiDrives *drives)
{
    g_return_val_if_fail(drives != NULL, NULL);
    return drives->root;
}

const char *
ami_drives_get_path(AmiDrives *drives, guint index)
{
    const DriveEntry *entry;

    g_return_val_if_fail(drives != NULL, NULL);
    if (index >= drives->entries->len)
        return NULL;
    entry = g_ptr_array_index(drives->entries, index);
    return entry->path;
}

gboolean
ami_drives_add_assign(AmiDrives *drives,
                      const char *name,
                      const char *path,
                      GError **error)
{
    g_autofree char *clean_name = NULL;
    g_autofree char *canonical = NULL;
    DriveEntry *entry;

    g_return_val_if_fail(drives != NULL, FALSE);
    g_return_val_if_fail(name != NULL, FALSE);
    g_return_val_if_fail(path != NULL, FALSE);

    clean_name = normalise_name(name);
    canonical = g_canonicalize_filename(path, NULL);
    if (!g_file_test(canonical, G_FILE_TEST_IS_DIR)) {
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_NOT_DIRECTORY,
                    "%s is not a local directory.",
                    canonical);
        return FALSE;
    }
    if (name_already_added(drives, clean_name)) {
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_EXISTS,
                    "The assign %s: already exists.",
                    clean_name);
        return FALSE;
    }

    entry = g_new0(DriveEntry, 1);
    entry->name = g_steal_pointer(&clean_name);
    entry->path = g_steal_pointer(&canonical);
    entry->is_assign = TRUE;
    append_entry(drives, entry);
    save_entries(drives);
    set_status(drives, "Assign added.");
    return TRUE;
}

void
ami_drives_add_temporary_mount(AmiDrives *drives,
                               const char *name,
                               const char *mount_path,
                               const char *source_path,
                               gboolean writable,
                               AmiDriveEjectFunc eject_func,
                               gpointer eject_data)
{
    TemporaryMount *mount;

    g_return_if_fail(drives != NULL);
    g_return_if_fail(mount_path != NULL);
    for (guint i = 0; i < drives->temporary_mounts->len; i++) {
        TemporaryMount *existing = g_ptr_array_index(drives->temporary_mounts, i);
        if (g_strcmp0(existing->mount_path, mount_path) == 0)
            return;
    }

    mount = g_new0(TemporaryMount, 1);
    mount->name = normalise_name(name != NULL ? name : "PFS3");
    mount->mount_path = g_strdup(mount_path);
    mount->source_path = g_strdup(source_path != NULL ? source_path : mount_path);
    mount->writable = writable;
    mount->eject_func = eject_func;
    mount->eject_data = eject_data;
    g_ptr_array_add(drives->temporary_mounts, mount);
    rebuild_drive_rows(drives);
    set_status(drives, writable
        ? "Writable PFS3 image mounted. Use eject before opening it in Amiberry."
        : "PFS3 image mounted read-only.");
}

void
ami_drives_remove_temporary_mount(AmiDrives *drives, const char *mount_path)
{
    g_return_if_fail(drives != NULL);
    for (guint i = 0; i < drives->temporary_mounts->len; i++) {
        TemporaryMount *mount = g_ptr_array_index(drives->temporary_mounts, i);
        if (g_strcmp0(mount->mount_path, mount_path) == 0) {
            g_ptr_array_remove_index(drives->temporary_mounts, i);
            rebuild_drive_rows(drives);
            set_status(drives, "PFS3 image ejected safely.");
            return;
        }
    }
}
