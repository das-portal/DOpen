/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "operations.h"
#include "amiga_bridge.h"
#include "cloud.h"
#include "pfs3_mount.h"
#include "pattern.h"
#include "tar_safe.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>
#include <sys/xattr.h>
#include <fcntl.h>
#include <time.h>

typedef struct {
    GtkWidget *window;
    GtkWidget *bar;
    GtkWidget *label;
    GCancellable *cancellable;
    goffset current_total;
} TransferProgress;

/* Keep the existing qualified Amiga mount guard and also fail closed for
 * disconnected/replaced cloud mounts. Ordinary native files are unaffected. */
static gboolean operation_check_file(GFile *file, GError **error)
{
    if (!file) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_ARGUMENT,"No file or drawer is open.");
        return FALSE;
    }
    g_autofree char *path=g_file_get_path(file);
    return dopen_pfs3_check_file(file,error) &&
           (!path || dopen_cloud_check_path(path,error));
}
static gboolean operation_is_cloud(GFile *file)
{
    g_autofree char *path=file?g_file_get_path(file):NULL;
    return path && dopen_cloud_path_is_mount(path);
}

static TransferProgress *active_progress = NULL;

static gboolean transfer_files_to_trash(DOpenOperationContext *ctx,
                                        DOpenLister *source,
                                        DOpenLister *target,
                                        GPtrArray *files);

static void
pump_events(void)
{
    while (g_main_context_pending(NULL))
        g_main_context_iteration(NULL, FALSE);
}

static void
on_progress_cancel(GtkButton *button, gpointer user_data)
{
    TransferProgress *progress = user_data;
    (void)button;
    g_cancellable_cancel(progress->cancellable);
    gtk_label_set_text(GTK_LABEL(progress->label), "Cancelling…");
}

static TransferProgress *
progress_begin(DOpenOperationContext *ctx, const char *title)
{
    TransferProgress *progress = g_new0(TransferProgress, 1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");

    progress->window = gtk_window_new();
    progress->bar = gtk_progress_bar_new();
    progress->label = gtk_label_new("Preparing transfer…");
    progress->cancellable = g_cancellable_new();
    gtk_window_set_title(GTK_WINDOW(progress->window), title);
    gtk_window_set_transient_for(GTK_WINDOW(progress->window), ctx->window);
    gtk_window_set_modal(GTK_WINDOW(progress->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(progress->window), 430, -1);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_label_set_xalign(GTK_LABEL(progress->label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(progress->label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress->bar), TRUE);
    gtk_box_append(GTK_BOX(box), progress->label);
    gtk_box_append(GTK_BOX(box), progress->bar);
    gtk_widget_set_halign(cancel, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(box), cancel);
    gtk_window_set_child(GTK_WINDOW(progress->window), box);
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_progress_cancel), progress);
    gtk_window_present(GTK_WINDOW(progress->window));
    pump_events();
    active_progress = progress;
    return progress;
}

static void
progress_set_item(GFile *file)
{
    if (active_progress == NULL) return;
    g_autofree char *name = g_file_get_basename(file);
    gtk_label_set_text(GTK_LABEL(active_progress->label),
                       name != NULL ? name : "Transferring…");
    gtk_progress_bar_pulse(GTK_PROGRESS_BAR(active_progress->bar));
    pump_events();
}

static void
progress_copy_cb(goffset current, goffset total, gpointer user_data)
{
    TransferProgress *progress = user_data;
    if (progress == NULL) return;
    if (total > 0)
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress->bar),
                                      CLAMP((double)current / (double)total, 0.0, 1.0));
    else
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(progress->bar));
    g_autofree char *text = total > 0
        ? g_strdup_printf("%.1f / %.1f MiB", current / 1048576.0, total / 1048576.0)
        : g_strdup_printf("%.1f MiB", current / 1048576.0);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress->bar), text);
    pump_events();
}

static void
progress_end(TransferProgress *progress)
{
    if (progress == NULL) return;
    active_progress = NULL;
    gtk_window_destroy(GTK_WINDOW(progress->window));
    g_clear_object(&progress->cancellable);
    g_free(progress);
}

static DOpenLister *
other_lister(DOpenOperationContext *ctx)
{
    return ctx->active == ctx->source ? ctx->destination : ctx->source;
}

static void
status(DOpenOperationContext *ctx, const char *message)
{
    dopen_lister_set_status(ctx->active, message);
}

static void
alert(DOpenOperationContext *ctx, const char *heading, const char *detail)
{
    GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", heading);
    gtk_alert_dialog_set_detail(dialog, detail != NULL ? detail : "");
    gtk_alert_dialog_show(dialog, ctx->window);
    g_object_unref(dialog);
}

static void
on_output_dialog_response(GtkDialog *dialog,
                          int response,
                          gpointer user_data)
{
    (void)response;
    (void)user_data;
    gtk_window_destroy(GTK_WINDOW(dialog));
}

static void
show_output_dialog(DOpenOperationContext *ctx,
                   const char *title,
                   const char *text)
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        title,
        ctx->window,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "Close",
        GTK_RESPONSE_CLOSE,
        NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *scroller = gtk_scrolled_window_new();
    GtkWidget *view = gtk_text_view_new();
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));

    gtk_window_set_default_size(GTK_WINDOW(dialog), 720, 480);
    gtk_window_set_resizable(GTK_WINDOW(dialog), TRUE);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_NONE);
    gtk_text_buffer_set_text(buffer, text != NULL ? text : "", -1);

    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), view);
    gtk_widget_set_hexpand(scroller, TRUE);
    gtk_widget_set_vexpand(scroller, TRUE);
    gtk_widget_set_margin_start(scroller, 10);
    gtk_widget_set_margin_end(scroller, 10);
    gtk_widget_set_margin_top(scroller, 8);
    gtk_widget_set_margin_bottom(scroller, 8);
    gtk_box_append(GTK_BOX(area), scroller);

    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(on_output_dialog_response),
                     NULL);
    gtk_window_present(GTK_WINDOW(dialog));
}

static char *
truncate_output(const char *text)
{
    const gsize limit = 10000;

    if (text == NULL || *text == '\0')
        return g_strdup("No further details were reported.");
    if (strlen(text) <= limit)
        return g_strdup(text);

    return g_strdup_printf("%.*s\n\n[Output shortened by Directory Open]",
                           (int)limit,
                           text);
}

static gboolean
run_sync(DOpenOperationContext *ctx,
         const char *working_directory,
         char **argv,
         const char *failure_heading,
         char **captured_output)
{
    g_autofree char *standard_output = NULL;
    g_autofree char *standard_error = NULL;
    g_autoptr(GError) spawn_error = NULL;
    g_autoptr(GError) exit_error = NULL;
    gint wait_status = 0;

    if (!g_spawn_sync(working_directory,
                      argv,
                      NULL,
                      G_SPAWN_SEARCH_PATH,
                      NULL,
                      NULL,
                      &standard_output,
                      &standard_error,
                      &wait_status,
                      &spawn_error)) {
        alert(ctx,
              failure_heading,
              spawn_error != NULL ? spawn_error->message
                                  : "The command could not be started.");
        return FALSE;
    }

    if (!g_spawn_check_wait_status(wait_status, &exit_error)) {
        g_autofree char *combined = NULL;
        g_autofree char *shortened = NULL;

        combined = g_strdup_printf("%s%s%s",
                                   exit_error != NULL ? exit_error->message : "Command failed.",
                                   standard_error != NULL && *standard_error != '\0' ? "\n\n" : "",
                                   standard_error != NULL ? standard_error : "");
        shortened = truncate_output(combined);
        alert(ctx, failure_heading, shortened);
        return FALSE;
    }

    if (captured_output != NULL) {
        if (standard_output != NULL && *standard_output != '\0')
            *captured_output = g_steal_pointer(&standard_output);
        else
            *captured_output = g_steal_pointer(&standard_error);
    }

    return TRUE;
}

static gboolean
ensure_active_writable(DOpenOperationContext *ctx, const char *operation)
{
    if (!dopen_lister_is_read_only(ctx->active))
        return TRUE;

    g_autofree char *message = g_strdup_printf(
        "%s cannot change this read-only location. Copy files out first.",
        operation);
    status(ctx, message);
    return FALSE;
}

static gboolean
ensure_other_writable(DOpenOperationContext *ctx, const char *operation)
{
    if (!dopen_lister_is_read_only(other_lister(ctx)))
        return TRUE;

    g_autofree char *message = g_strdup_printf(
        "%s cannot write into this read-only location.",
        operation);
    status(ctx, message);
    return FALSE;
}

static gboolean
file_name_is_info(GFile *file)
{
    g_autofree char *name = g_file_get_basename(file);
    g_autofree char *lower = name != NULL ? g_ascii_strdown(name, -1) : NULL;
    return lower != NULL && g_str_has_suffix(lower, ".info");
}

static gboolean
copy_cloud_file_to_local(GFile *source,
                         GFile *target,
                         GError **error)
{
    g_autoptr(GFileInputStream) input = NULL;
    g_autoptr(GFileOutputStream) output = NULL;
    guint8 buffer[256 * 1024];

    progress_set_item(source);
    if (!operation_check_file(source,error) || !operation_check_file(target,error)) return FALSE;
    input = g_file_read(source, active_progress != NULL ? active_progress->cancellable : NULL, error);
    if (input == NULL)
        return FALSE;

    output = g_file_create(target,
                           G_FILE_CREATE_NONE,
                           active_progress != NULL ? active_progress->cancellable : NULL,
                           error);
    if (output == NULL)
        return FALSE;

    for (;;) {
        gssize bytes_read = g_input_stream_read(G_INPUT_STREAM(input),
                                                buffer,
                                                sizeof buffer,
                                                active_progress != NULL ? active_progress->cancellable : NULL,
                                                error);
        if (bytes_read < 0)
            return FALSE;
        if (bytes_read == 0)
            break;

        if (!g_output_stream_write_all(G_OUTPUT_STREAM(output),
                                       buffer,
                                       (gsize)bytes_read,
                                       NULL,
                                       active_progress != NULL ? active_progress->cancellable : NULL,
                                       error))
            return FALSE;
        if (active_progress != NULL) {
            active_progress->current_total += bytes_read;
            progress_copy_cb(active_progress->current_total, 0, active_progress);
        }
    }

    if (!g_output_stream_close(G_OUTPUT_STREAM(output), NULL, error))
        return FALSE;

    return g_input_stream_close(G_INPUT_STREAM(input), NULL, error) &&
           operation_check_file(source,error) && operation_check_file(target,error);
}

static gboolean delete_tree_file(GFile *file, GError **error);
static gboolean delete_tree_guarded(GFile *file, GFile *destination, GError **error);

static gboolean
copy_tree_to(GFile *source,
             GFile *target,
             GFileCopyFlags flags,
             GError **error)
{
    g_autoptr(GError) local_error = NULL;
    if (error == NULL)
        error = &local_error;
    if (!operation_check_file(source,error) || !operation_check_file(target,error)) return FALSE;
    GFileType type = g_file_query_file_type(source,
                                             G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                             NULL);

    if (type != G_FILE_TYPE_DIRECTORY) {
        g_autofree char *source_path = g_file_get_path(source);
        g_autofree char *target_path = g_file_get_path(target);
        GFileCopyFlags copy_flags = flags | G_FILE_COPY_NOFOLLOW_SYMLINKS;

        /* rclone/FUSE mounts may reject G_FILE_COPY_ALL_METADATA with
         * G_IO_ERROR_INVALID_ARGUMENT even though copying file contents is
         * fully supported.  Preserve metadata for normal local copies, but
         * use the portable content-copy path whenever Cloud is involved. */
        if (dopen_cloud_path_is_mount(source_path) &&
            !dopen_cloud_path_is_mount(target_path)) {
            /* GIO may use splice/copy_file_range for a normal g_file_copy().
             * Some rclone FUSE backends return EIO for that path even though
             * ordinary buffered reads work.  Download using an explicit
             * read/write loop instead. */
            return copy_cloud_file_to_local(source, target, error);
        }

        if (!dopen_cloud_path_is_mount(source_path) &&
            !dopen_cloud_path_is_mount(target_path))
            copy_flags |= G_FILE_COPY_ALL_METADATA;

        progress_set_item(source);
        if (!operation_check_file(source,error) || !operation_check_file(target,error)) return FALSE;
        return g_file_copy(source,
                           target,
                           copy_flags,
                           active_progress != NULL ? active_progress->cancellable : NULL,
                           active_progress != NULL ? progress_copy_cb : NULL,
                           active_progress,
                           error) && operation_check_file(source,error) && operation_check_file(target,error);
    }

    if (active_progress != NULL && g_cancellable_is_cancelled(active_progress->cancellable)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Transfer cancelled.");
        return FALSE;
    }
    progress_set_item(source);
    if (!operation_check_file(source,error) || !operation_check_file(target,error)) return FALSE;

    if (!g_file_make_directory(target, active_progress != NULL ? active_progress->cancellable : NULL, error))
        return FALSE;

    g_autoptr(GFileEnumerator) enumerator = g_file_enumerate_children(
        source,
        G_FILE_ATTRIBUTE_STANDARD_NAME,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        active_progress != NULL ? active_progress->cancellable : NULL,
        error);
    if (enumerator == NULL)
        return FALSE;

    for (;;) {
        g_autoptr(GFileInfo) info = g_file_enumerator_next_file(enumerator,
                                                                active_progress != NULL ? active_progress->cancellable : NULL,
                                                                error);
        if (info == NULL)
            break;

        g_autoptr(GFile) child_source = g_file_get_child(
            source,
            g_file_info_get_name(info));
        g_autoptr(GFile) child_target = g_file_get_child(
            target,
            g_file_info_get_name(info));

        if (!copy_tree_to(child_source, child_target, flags, error))
            return FALSE;
    }

    if (error != NULL && *error != NULL)
        return FALSE;

    /* Directory permissions and timestamps must be applied after its children.
     * Do not request unsupported Unix metadata through rclone/FUSE. */
    {
        g_autofree char *source_path = g_file_get_path(source);
        g_autofree char *target_path = g_file_get_path(target);

        if (!dopen_cloud_path_is_mount(source_path) &&
            !dopen_cloud_path_is_mount(target_path)) {
            g_file_copy_attributes(source,
                                   target,
                                   G_FILE_COPY_ALL_METADATA |
                                       G_FILE_COPY_NOFOLLOW_SYMLINKS,
                                   NULL,
                                   NULL);
        }
    }
    return operation_check_file(source,error) && operation_check_file(target,error);
}

/* GIO can move ordinary files across filesystems, but deliberately refuses to
 * emulate a recursive directory move.  PFS3 images are FUSE filesystems, so a
 * drawer move from an HDF to Linux (or in the other direction) reaches that
 * G_IO_ERROR_WOULD_RECURSE path.  Copy the complete tree first and only then
 * remove the source.  If source removal fails, keep the verified destination:
 * deleting it as "rollback" could lose files already removed from the source. */
static gboolean
move_tree_to(GFile *source,
             GFile *target,
             gboolean *destination_must_be_preserved,
             GError **error)
{
    g_autoptr(GError) move_error = NULL;
    GFileType type;

    if (destination_must_be_preserved != NULL)
        *destination_must_be_preserved = FALSE;

    if (!operation_check_file(source,error) || !operation_check_file(target,error)) return FALSE;
    if (operation_is_cloud(source) || operation_is_cloud(target)) {
        if (!copy_tree_to(source,target,G_FILE_COPY_NONE,error)) return FALSE;
        if (destination_must_be_preserved) *destination_must_be_preserved = TRUE;
        if (!operation_check_file(source,error) || !operation_check_file(target,error) ||
            !delete_tree_guarded(source,target,error)) return FALSE;
        if (destination_must_be_preserved) *destination_must_be_preserved = FALSE;
        return TRUE;
    }
    if (g_file_move(source,
                    target,
                    G_FILE_COPY_NOFOLLOW_SYMLINKS,
                    active_progress != NULL ? active_progress->cancellable : NULL,
                    NULL,
                    NULL,
                    &move_error)) {
        if (operation_check_file(source,error) && operation_check_file(target,error)) return TRUE;
        if (destination_must_be_preserved) *destination_must_be_preserved = TRUE;
        return FALSE;
    }

    type = g_file_query_file_type(source,
                                  G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                  NULL);
    if (type != G_FILE_TYPE_DIRECTORY ||
        (!g_error_matches(move_error, G_IO_ERROR, G_IO_ERROR_WOULD_RECURSE) &&
         !g_error_matches(move_error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))) {
        if (destination_must_be_preserved != NULL &&
            (g_file_query_exists(target, NULL) ||
             !g_file_query_exists(source, NULL)))
            *destination_must_be_preserved = TRUE;
        g_propagate_error(error, g_steal_pointer(&move_error));
        return FALSE;
    }

    if (!copy_tree_to(source, target, G_FILE_COPY_NONE, error))
        return FALSE;

    if (destination_must_be_preserved != NULL)
        *destination_must_be_preserved = TRUE;
    if (!delete_tree_guarded(source, target, error)) {
        if (error != NULL && *error != NULL)
            g_prefix_error(error,
                           "The drawer was copied safely, but its original could not be completely removed: ");
        return FALSE;
    }

    if (destination_must_be_preserved != NULL)
        *destination_must_be_preserved = FALSE;
    return TRUE;
}

static gboolean
delete_tree_guarded(GFile *file, GFile *destination, GError **error)
{
    g_autoptr(GError) local_error = NULL;
    g_autoptr(GFileInfo) file_info = NULL;
    if (error == NULL)
        error = &local_error;

    if (!operation_check_file(file,error) || (destination && !operation_check_file(destination,error))) return FALSE;
    file_info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_TYPE,
                                 G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                 NULL, error);
    if (file_info == NULL) {
        if (g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
            g_clear_error(error);
            return TRUE;
        }
        return FALSE;
    }
    GFileType type = g_file_info_get_file_type(file_info);
    if (type == G_FILE_TYPE_DIRECTORY) {
        g_autoptr(GFileEnumerator) enumerator = g_file_enumerate_children(
            file,
            G_FILE_ATTRIBUTE_STANDARD_NAME,
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            NULL,
            error);
        if (enumerator == NULL)
            return FALSE;

        for (;;) {
            g_autoptr(GFileInfo) info = g_file_enumerator_next_file(enumerator,
                                                                    NULL,
                                                                    error);
            if (info == NULL)
                break;
            g_autoptr(GFile) child = g_file_get_child(
                file, g_file_info_get_name(info));
            if (!delete_tree_guarded(child, destination, error))
                return FALSE;
        }
        if (error != NULL && *error != NULL)
            return FALSE;
    }

    if (!operation_check_file(file,error) || (destination && !operation_check_file(destination,error))) return FALSE;
    return g_file_delete(file, NULL, error);
}
static gboolean delete_tree_file(GFile *file,GError **error)
{
    return delete_tree_guarded(file,NULL,error);
}

static gboolean
name_is_uaem_sidecar(const char *name)
{
    g_autofree char *lower = name != NULL ? g_ascii_strdown(name, -1) : NULL;
    return lower != NULL && g_str_has_suffix(lower, ".uaem");
}

static GFile *
uaem_sidecar_for(GFile *file)
{
    g_autofree char *path = NULL;
    g_autofree char *name = NULL;
    g_autofree char *sidecar_path = NULL;

    if (file == NULL)
        return NULL;
    name = g_file_get_basename(file);
    if (name_is_uaem_sidecar(name))
        return NULL;
    path = g_file_get_path(file);
    if (path == NULL)
        return NULL;
    sidecar_path = g_strconcat(path, ".uaem", NULL);
    return g_file_new_for_path(sidecar_path);
}

static gboolean
uaem_sidecar_has_primary(GFile *sidecar)
{
    g_autofree char *name = NULL;
    g_autofree char *primary_name = NULL;
    g_autoptr(GFile) parent = NULL;
    g_autoptr(GFile) primary = NULL;
    gsize length;

    if (sidecar == NULL)
        return FALSE;
    name = g_file_get_basename(sidecar);
    if (!name_is_uaem_sidecar(name))
        return FALSE;
    length = strlen(name);
    if (length <= strlen(".uaem"))
        return FALSE;
    primary_name = g_strndup(name, length - strlen(".uaem"));
    parent = g_file_get_parent(sidecar);
    if (parent == NULL)
        return FALSE;
    primary = g_file_get_child(parent, primary_name);
    return g_file_query_exists(primary, NULL);
}

static gboolean
object_or_metadata_exists(GFile *file)
{
    g_autoptr(GFile) sidecar = uaem_sidecar_for(file);
    return g_file_query_exists(file, NULL) ||
           (sidecar != NULL && g_file_query_exists(sidecar, NULL));
}

static void
checksum_update_string(GChecksum *checksum, const char *text)
{
    if (text != NULL)
        g_checksum_update(checksum, (const guchar *)text, strlen(text));
    g_checksum_update(checksum, (const guchar *)"\0", 1);
}

static gint
string_ptr_compare(gconstpointer a, gconstpointer b)
{
    const char *string_a = *(char * const *)a;
    const char *string_b = *(char * const *)b;
    return g_strcmp0(string_a, string_b);
}

static gboolean
signature_walk(GChecksum *checksum,
               GFile *file,
               const char *relative,
               GError **error)
{
    g_autoptr(GFileInfo) info = g_file_query_info(
        file,
        G_FILE_ATTRIBUTE_STANDARD_NAME ","
        G_FILE_ATTRIBUTE_STANDARD_TYPE ","
        G_FILE_ATTRIBUTE_STANDARD_SIZE ","
        G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET ","
        G_FILE_ATTRIBUTE_TIME_MODIFIED ","
        G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        NULL,
        error);
    GFileType type;
    char number[96];

    if (info == NULL)
        return FALSE;

    type = g_file_info_get_file_type(info);
    checksum_update_string(checksum, relative != NULL ? relative : "");
    g_snprintf(number,
               sizeof number,
               "%u:%" G_GOFFSET_FORMAT ":%" G_GUINT64_FORMAT ":%u",
               (guint)type,
               g_file_info_get_size(info),
               g_file_info_get_attribute_uint64(info,
                                                G_FILE_ATTRIBUTE_TIME_MODIFIED),
               g_file_info_get_attribute_uint32(info,
                                                G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC));
    checksum_update_string(checksum, number);
    checksum_update_string(
        checksum,
        g_file_info_has_attribute(info,
                                  G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET)
            ? g_file_info_get_symlink_target(info)
            : NULL);

    if (type == G_FILE_TYPE_DIRECTORY) {
        g_autoptr(GFileEnumerator) enumerator = g_file_enumerate_children(
            file,
            G_FILE_ATTRIBUTE_STANDARD_NAME,
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            NULL,
            error);
        g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);

        if (enumerator == NULL)
            return FALSE;
        for (;;) {
            g_autoptr(GFileInfo) child_info = g_file_enumerator_next_file(
                enumerator, NULL, error);
            const char *name;
            if (child_info == NULL)
                break;
            name = g_file_info_get_name(child_info);
            if (name != NULL)
                g_ptr_array_add(names, g_strdup(name));
        }
        if (error != NULL && *error != NULL)
            return FALSE;
        g_ptr_array_sort(names, string_ptr_compare);
        for (guint i = 0; i < names->len; i++) {
            const char *name = g_ptr_array_index(names, i);
            g_autoptr(GFile) child = g_file_get_child(file, name);
            g_autofree char *child_relative = relative != NULL && *relative != '\0'
                ? g_build_filename(relative, name, NULL)
                : g_strdup(name);
            if (!signature_walk(checksum, child, child_relative, error))
                return FALSE;
        }
    }
    return TRUE;
}

static char *
file_signature(GFile *file, GError **error)
{
    GChecksum *checksum = g_checksum_new(G_CHECKSUM_SHA256);
    char *signature = NULL;

    if (!signature_walk(checksum, file, "", error)) {
        g_checksum_free(checksum);
        return NULL;
    }
    signature = g_strdup(g_checksum_get_string(checksum));
    g_checksum_free(checksum);
    return signature;
}

typedef enum {
    UNDO_RESTORE_TRASH,
    UNDO_MOVE_BACK,
    UNDO_DELETE_CREATED,
    UNDO_REMOVE_EMPTY_DIR,
    UNDO_RESTORE_BACKUP
} UndoActionType;

typedef struct {
    UndoActionType type;
    char *path;
    char *other_path;
    char *signature;
    gboolean preserve_backup;
} UndoAction;

typedef struct {
    char *label;
    GPtrArray *actions;
} UndoEntry;

static void
undo_action_free(UndoAction *action)
{
    if (action == NULL)
        return;
    if (action->type == UNDO_RESTORE_BACKUP &&
        !action->preserve_backup && action->other_path != NULL) {
        g_autoptr(GFile) backup = g_file_new_for_path(action->other_path);
        delete_tree_file(backup, NULL);
    }
    g_free(action->path);
    g_free(action->other_path);
    g_free(action->signature);
    g_free(action);
}

static void
undo_entry_free(UndoEntry *entry)
{
    if (entry == NULL)
        return;
    g_free(entry->label);
    g_clear_pointer(&entry->actions, g_ptr_array_unref);
    g_free(entry);
}

static UndoEntry *
undo_entry_new(const char *label)
{
    UndoEntry *entry = g_new0(UndoEntry, 1);
    entry->label = g_strdup(label != NULL ? label : "File operation");
    entry->actions = g_ptr_array_new_with_free_func((GDestroyNotify)undo_action_free);
    return entry;
}

static void
undo_entry_add(UndoEntry *entry,
               UndoActionType type,
               const char *path,
               const char *other_path,
               const char *signature)
{
    UndoAction *action;

    if (entry == NULL || path == NULL)
        return;
    action = g_new0(UndoAction, 1);
    action->type = type;
    action->path = g_strdup(path);
    action->other_path = g_strdup(other_path);
    action->signature = g_strdup(signature);
    g_ptr_array_add(entry->actions, action);
}

static void
remember_undo_entry(DOpenOperationContext *ctx, UndoEntry *entry)
{
    if (entry == NULL)
        return;
    if (entry->actions->len == 0) {
        undo_entry_free(entry);
        return;
    }
    if (ctx->undo_history == NULL)
        ctx->undo_history = g_queue_new();
    g_queue_push_tail(ctx->undo_history, entry);
    while (g_queue_get_length(ctx->undo_history) > 3) {
        UndoEntry *oldest = g_queue_pop_head(ctx->undo_history);
        undo_entry_free(oldest);
    }
}

static const char *
ensure_undo_backup_root(DOpenOperationContext *ctx, GError **error)
{
    g_autofree char *cache = NULL;
    g_autofree char *template = NULL;

    if (ctx->undo_backup_root != NULL)
        return ctx->undo_backup_root;

    cache = g_build_filename(g_get_user_cache_dir(), "dopen", NULL);
    if (g_mkdir_with_parents(cache, 0700) != 0) {
        g_set_error(error,
                    G_IO_ERROR,
                    g_io_error_from_errno(errno),
                    "Could not create the Directory Open undo cache: %s",
                    g_strerror(errno));
        return NULL;
    }
    template = g_build_filename(cache, "undo-XXXXXX", NULL);
    if (g_mkdtemp(template) == NULL) {
        g_set_error(error,
                    G_IO_ERROR,
                    g_io_error_from_errno(errno),
                    "Could not create an undo workspace: %s",
                    g_strerror(errno));
        return NULL;
    }
    ctx->undo_backup_root = g_steal_pointer(&template);
    return ctx->undo_backup_root;
}

static GFile *
backup_file_for_undo(DOpenOperationContext *ctx,
                     GFile *source,
                     GError **error)
{
    const char *root = ensure_undo_backup_root(ctx, error);
    g_autofree char *uuid = NULL;
    g_autofree char *basename = NULL;
    g_autofree char *name = NULL;
    g_autofree char *path = NULL;
    g_autoptr(GFile) backup = NULL;

    if (root == NULL)
        return NULL;
    uuid = g_uuid_string_random();
    basename = g_file_get_basename(source);
    name = g_strdup_printf("%s-%s",
                           uuid,
                           basename != NULL ? basename : "item");
    path = g_build_filename(root, name, NULL);
    backup = g_file_new_for_path(path);
    if (!copy_tree_to(source, backup, G_FILE_COPY_NONE, error))
        return NULL;
    return g_steal_pointer(&backup);
}

static gboolean
restore_backup_now(GFile *backup, GFile *target, GError **error)
{
    TransferProgress *saved_progress = active_progress;
    gboolean restored;
    /* A cancelled transfer must not cancel its own recovery. */
    active_progress = NULL;
    restored = delete_tree_file(target, error) &&
               copy_tree_to(backup, target, G_FILE_COPY_NONE, error);
    if (restored)
        restored = delete_tree_file(backup, error);
    active_progress = saved_progress;
    return restored;
}

static const char *const compound_extensions[] = {
    ".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tar.lz",
    ".tgz", ".tbz2", ".txz", ".tzst", NULL
};

static void
split_numbered_name(const char *basename,
                    gboolean directory,
                    char **stem_out,
                    char **extension_out,
                    guint *start_out)
{
    g_autofree char *lower = NULL;
    char *stem = NULL;
    char *extension = NULL;
    guint start = 1;

    if (basename == NULL || *basename == '\0')
        basename = "Item";
    lower = g_ascii_strdown(basename, -1);

    if (!directory) {
        for (guint i = 0; compound_extensions[i] != NULL; i++) {
            if (g_str_has_suffix(lower, compound_extensions[i]) &&
                strlen(basename) > strlen(compound_extensions[i])) {
                gsize stem_len = strlen(basename) - strlen(compound_extensions[i]);
                stem = g_strndup(basename, stem_len);
                extension = g_strdup(basename + stem_len);
                break;
            }
        }
        if (stem == NULL) {
            const char *dot = strrchr(basename, '.');
            if (dot != NULL && dot != basename) {
                stem = g_strndup(basename, (gsize)(dot - basename));
                extension = g_strdup(dot);
            }
        }
    }
    if (stem == NULL)
        stem = g_strdup(basename);
    if (extension == NULL)
        extension = g_strdup("");

    {
        char *dash = strrchr(stem, '-');
        if (dash != NULL && dash[1] != '\0') {
            gboolean digits = TRUE;
            for (char *p = dash + 1; *p != '\0'; p++) {
                if (!g_ascii_isdigit(*p)) {
                    digits = FALSE;
                    break;
                }
            }
            if (digits) {
                guint64 value = g_ascii_strtoull(dash + 1, NULL, 10);
                if (value < G_MAXUINT) {
                    start = (guint)value + 1;
                    *dash = '\0';
                }
            }
        }
    }

    *stem_out = g_steal_pointer(&stem);
    *extension_out = g_steal_pointer(&extension);
    *start_out = start;
}

static GFile *
unique_target_for(GFile *desired, gboolean directory)
{
    g_autoptr(GFile) parent = g_file_get_parent(desired);
    g_autofree char *basename = g_file_get_basename(desired);
    g_autofree char *stem = NULL;
    g_autofree char *extension = NULL;
    guint start = 1;

    if (parent == NULL)
        return NULL;
    split_numbered_name(basename,
                        directory,
                        &stem,
                        &extension,
                        &start);
    for (guint number = start; number < 100000; number++) {
        g_autofree char *name = g_strdup_printf("%s-%u%s",
                                                stem,
                                                number,
                                                extension);
        g_autoptr(GFile) candidate = g_file_get_child(parent, name);
        if (!object_or_metadata_exists(candidate))
            return g_steal_pointer(&candidate);
    }
    return NULL;
}

typedef enum {
    CONFLICT_REPLACE,
    CONFLICT_KEEP_BOTH,
    CONFLICT_SKIP,
    CONFLICT_CANCEL
} ConflictChoice;

typedef struct {
    gboolean apply_all;
    ConflictChoice choice;
} ConflictState;

typedef struct {
    GMainLoop *loop;
    gint response;
} DialogWait;

static void
on_waiting_dialog_response(GtkDialog *dialog,
                           int response,
                           gpointer user_data)
{
    DialogWait *wait = user_data;
    (void)dialog;
    wait->response = response;
    g_main_loop_quit(wait->loop);
}

static ConflictChoice
ask_conflict(DOpenOperationContext *ctx,
             GFile *source,
             GFile *target,
             const char *operation,
             ConflictState *state)
{
    enum {
        RESPONSE_SKIP = 1,
        RESPONSE_KEEP_BOTH = 2,
        RESPONSE_REPLACE = 3
    };
    g_autofree char *source_name = g_file_get_basename(source);
    g_autofree char *target_path = g_file_get_parse_name(target);
    g_autofree char *detail = g_strdup_printf(
        "%s already exists.\n\nIncoming item: %s\nDestination: %s\n\n"
        "Keep Both creates an Amiga-friendly name such as name-1.ext.",
        source_name != NULL ? source_name : "An item",
        source_name != NULL ? source_name : "item",
        target_path != NULL ? target_path : "destination");
    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        operation != NULL ? operation : "File conflict",
        ctx->window,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "Cancel",
        GTK_RESPONSE_CANCEL,
        "Skip",
        RESPONSE_SKIP,
        "Keep Both",
        RESPONSE_KEEP_BOTH,
        "Replace",
        RESPONSE_REPLACE,
        NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *label = gtk_label_new(detail);
    GtkWidget *apply = gtk_check_button_new_with_label("Apply this choice to all conflicts");
    DialogWait wait = {0};
    ConflictChoice choice = CONFLICT_CANCEL;

    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), apply);
    gtk_box_append(GTK_BOX(area), box);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), RESPONSE_KEEP_BOTH);

    {
        GtkWidget *replace = gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog),
                                                                RESPONSE_REPLACE);
        GtkWidget *keep = gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog),
                                                             RESPONSE_KEEP_BOTH);
        if (replace != NULL)
            gtk_widget_add_css_class(replace, "destructive-action");
        if (keep != NULL)
            gtk_widget_add_css_class(keep, "suggested-action");
    }

    wait.loop = g_main_loop_new(NULL, FALSE);
    wait.response = GTK_RESPONSE_CANCEL;
    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(on_waiting_dialog_response),
                     &wait);
    gtk_window_present(GTK_WINDOW(dialog));
    g_main_loop_run(wait.loop);

    if (wait.response == RESPONSE_REPLACE)
        choice = CONFLICT_REPLACE;
    else if (wait.response == RESPONSE_KEEP_BOTH)
        choice = CONFLICT_KEEP_BOTH;
    else if (wait.response == RESPONSE_SKIP)
        choice = CONFLICT_SKIP;

    if (choice != CONFLICT_CANCEL &&
        gtk_check_button_get_active(GTK_CHECK_BUTTON(apply))) {
        state->apply_all = TRUE;
        state->choice = choice;
    }

    gtk_window_destroy(GTK_WINDOW(dialog));
    g_main_loop_unref(wait.loop);
    return choice;
}

static ConflictChoice
resolve_conflict(DOpenOperationContext *ctx,
                 GFile *source,
                 GFile *desired,
                 const char *operation,
                 ConflictState *state)
{
    if (!object_or_metadata_exists(desired))
        return CONFLICT_REPLACE; /* Means use the requested free name. */
    if (state != NULL && state->apply_all)
        return state->choice;
    return ask_conflict(ctx, source, desired, operation, state);
}

typedef enum {
    TRANSFER_DONE,
    TRANSFER_SKIPPED,
    TRANSFER_CANCELLED,
    TRANSFER_FAILED
} TransferResult;

/* Follow the actual parent chain, including aliases through symbolic
 * links and case-insensitive filesystems. Fail closed if it is unreadable. */
static gboolean
parent_chain_contains(const char *path, const struct stat *ancestor)
{
    struct stat current, above;
    g_autofree char *parent = g_path_get_dirname(path);
    for (unsigned i = 0; i < 1024; i++) {
        if (stat(parent, &current)) return TRUE;
        if (ancestor->st_dev == current.st_dev &&
            ancestor->st_ino == current.st_ino) return TRUE;
        g_autofree char *up = g_build_filename(parent, "..", NULL);
        if (stat(up, &above)) return TRUE;
        if (above.st_dev == current.st_dev &&
            above.st_ino == current.st_ino) return FALSE;
        g_free(parent);
        parent = g_steal_pointer(&up);
    }
    return TRUE;
}

static gboolean
transfer_overlaps(GFile *source, GFile *target, gboolean directory)
{
    if (g_file_has_prefix(source, target) ||
        (directory && g_file_has_prefix(target, source))) return TRUE;
    g_autofree char *src = g_file_get_path(source);
    g_autofree char *dst = g_file_get_path(target);
    struct stat a, b;
    if (!src || !dst || lstat(src, &a)) return TRUE;
    if (lstat(dst, &b) == 0) {
        if (a.st_dev == b.st_dev && a.st_ino == b.st_ino) return TRUE;
        if (S_ISDIR(b.st_mode) && parent_chain_contains(src, &b))
            return TRUE;
    } else if (errno != ENOENT) return TRUE;
    return directory && parent_chain_contains(dst, &a);
}

/* Detach the recovery workspace from automatic shutdown cleanup. */
static void
retain_transfer_backups(DOpenOperationContext *ctx, GError **error)
{
    if (ctx->undo_backup_root) {
        if (error && *error)
            g_prefix_error(error, "Recovery files retained in %s. ", ctx->undo_backup_root);
        g_clear_pointer(&ctx->undo_backup_root, g_free);
    }
}

static gboolean
query_entry_exists(GFile *file, gboolean *exists, GError **error)
{
    g_autoptr(GError) query_error = NULL;
    g_autoptr(GFileInfo) info = NULL;
    *exists = FALSE;
    if (file == NULL) return TRUE;
    if (!operation_check_file(file,error)) return FALSE;
    info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_TYPE,
                             G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                             NULL, &query_error);
    if (info != NULL) {
        *exists = TRUE;
        return TRUE;
    }
    if (g_error_matches(query_error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
        return TRUE;
    g_propagate_error(error, g_steal_pointer(&query_error));
    return FALSE;
}

static TransferResult
transfer_one_to_target(DOpenOperationContext *ctx,
                       GFile *source,
                       GFile *desired_target,
                       gboolean move,
                       gboolean undo_move_back,
                       const char *operation,
                       ConflictState *conflicts,
                       UndoEntry *undo,
                       GError **error)
{
    g_autoptr(GFile) target = g_object_ref(desired_target);
    g_autoptr(GFile) source_sidecar = uaem_sidecar_for(source);
    g_autoptr(GFile) target_sidecar = NULL;
    g_autoptr(GFile) backup_main = NULL;
    g_autoptr(GFile) backup_sidecar = NULL;
    gboolean source_has_sidecar = FALSE;
    gboolean attempted_sidecar = FALSE;
    gboolean target_had_main;
    gboolean target_had_sidecar;
    gboolean target_conflict;
    ConflictChoice choice;
    g_autofree char *source_path = g_file_get_path(source);
    g_autofree char *target_path = NULL;
    g_autofree char *source_sidecar_path = NULL;
    g_autofree char *target_sidecar_path = NULL;
    g_autofree char *backup_main_path = NULL;
    g_autofree char *backup_sidecar_path = NULL;
    g_autofree char *main_signature = NULL;
    g_autofree char *sidecar_signature = NULL;
    gboolean move_destination_must_be_preserved = FALSE;
    if (!operation_check_file(source,error) || !operation_check_file(target,error)) return TRANSFER_FAILED;
    gboolean source_is_directory =
        g_file_query_file_type(source,G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL)==G_FILE_TYPE_DIRECTORY;
    if (source_path == NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_SUPPORTED,
                            "File operations require local files.");
        return TRANSFER_FAILED;
    }

    if (g_file_equal(source, target)) {
        if (move)
            return TRANSFER_SKIPPED;
        g_clear_object(&target);
        target = unique_target_for(desired_target, source_is_directory);
        if (target == NULL) {
            g_set_error_literal(error,
                                G_IO_ERROR,
                                G_IO_ERROR_EXISTS,
                                "Could not choose a free copy name.");
            return TRANSFER_FAILED;
        }
    }

    if (transfer_overlaps(source, target, source_is_directory)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_WOULD_RECURSE,
                            "Source and destination overlap. Choose another drawer.");
        return TRANSFER_FAILED;
    }

    target_sidecar = uaem_sidecar_for(target);
    if (!query_entry_exists(source_sidecar, &source_has_sidecar, error) ||
        !query_entry_exists(target, &target_had_main, error) ||
        !query_entry_exists(target_sidecar, &target_had_sidecar, error))
        return TRANSFER_FAILED;
    target_conflict = target_had_main || target_had_sidecar;

    choice = target_conflict
        ? resolve_conflict(ctx, source, target, operation, conflicts)
        : CONFLICT_REPLACE;
    if (choice == CONFLICT_CANCEL)
        return TRANSFER_CANCELLED;
    if (choice == CONFLICT_SKIP)
        return TRANSFER_SKIPPED;
    if (choice == CONFLICT_KEEP_BOTH) {
        g_clear_object(&target);
        target = unique_target_for(desired_target, source_is_directory);
        if (target == NULL) {
            g_set_error_literal(error,
                                G_IO_ERROR,
                                G_IO_ERROR_EXISTS,
                                "Could not choose a free numbered name.");
            return TRANSFER_FAILED;
        }
        g_clear_object(&target_sidecar);
        target_sidecar = uaem_sidecar_for(target);
        target_had_main = FALSE;
        target_had_sidecar = FALSE;
    }

    if (!operation_check_file(source,error) || !operation_check_file(target,error)) return TRANSFER_FAILED;

    /* Back up every conflicting object before deleting anything. This keeps a
     * failed sidecar backup from removing the user's main file. */
    if (target_had_main) {
        backup_main = backup_file_for_undo(ctx, target, error);
        if (backup_main == NULL)
            return TRANSFER_FAILED;
    }
    if (target_had_sidecar) {
        backup_sidecar = backup_file_for_undo(ctx, target_sidecar, error);
        if (backup_sidecar == NULL) {
            if (backup_main != NULL)
                delete_tree_file(backup_main, NULL);
            return TRANSFER_FAILED;
        }
    }

    if ((target_had_main && !delete_tree_file(target, error)) ||
        (target_had_sidecar && !delete_tree_file(target_sidecar, error))) {
        retain_transfer_backups(ctx, error);
        return TRANSFER_FAILED;
    }

    if (move) {
        if (!move_tree_to(source,
                          target,
                          &move_destination_must_be_preserved,
                          error)) {
            if (move_destination_must_be_preserved) {
                retain_transfer_backups(ctx, error);
                return TRANSFER_FAILED;
            }
            goto rollback;
        }
    } else if (!copy_tree_to(source, target, G_FILE_COPY_NONE, error)) {
        goto rollback;
    }

    if (source_has_sidecar && target_sidecar != NULL) {
        attempted_sidecar = TRUE;
        gboolean preserve_sidecar = FALSE;
        gboolean sidecar_ok = move
            ? move_tree_to(source_sidecar,target_sidecar,&preserve_sidecar,error)
            : copy_tree_to(source_sidecar,
                           target_sidecar,
                           G_FILE_COPY_NONE,
                           error);
        if (!sidecar_ok) {
            if (move && (preserve_sidecar || g_file_query_exists(target_sidecar, NULL) ||
                         !g_file_query_exists(source_sidecar, NULL))) {
                retain_transfer_backups(ctx, error);
                return TRANSFER_FAILED;
            }
            goto rollback_after_main;
        }
    }

    target_path = g_file_get_path(target);
    target_sidecar_path = target_sidecar != NULL
        ? g_file_get_path(target_sidecar)
        : NULL;
    source_sidecar_path = source_has_sidecar
        ? g_file_get_path(source_sidecar)
        : NULL;
    backup_main_path = backup_main != NULL ? g_file_get_path(backup_main) : NULL;
    backup_sidecar_path = backup_sidecar != NULL
        ? g_file_get_path(backup_sidecar)
        : NULL;

    if (!move || !undo_move_back) {
        main_signature = file_signature(target, NULL);
        if (source_has_sidecar && target_sidecar != NULL)
            sidecar_signature = file_signature(target_sidecar, NULL);
    }

    /* Restore actions are appended first. Undo runs in reverse order. */
    if (backup_main_path != NULL)
        undo_entry_add(undo,
                       UNDO_RESTORE_BACKUP,
                       target_path,
                       backup_main_path,
                       (!move || !undo_move_back) ? main_signature : NULL);
    if (backup_sidecar_path != NULL)
        undo_entry_add(undo,
                       UNDO_RESTORE_BACKUP,
                       target_sidecar_path,
                       backup_sidecar_path,
                       (!move || !undo_move_back) ? sidecar_signature : NULL);

    if (move && undo_move_back) {
        undo_entry_add(undo,
                       UNDO_MOVE_BACK,
                       target_path,
                       source_path,
                       NULL);
        if (source_has_sidecar)
            undo_entry_add(undo,
                           UNDO_MOVE_BACK,
                           target_sidecar_path,
                           source_sidecar_path,
                           NULL);
    } else {
        if (backup_main_path == NULL)
            undo_entry_add(undo,
                           UNDO_DELETE_CREATED,
                           target_path,
                           NULL,
                           main_signature);
        if (source_has_sidecar && backup_sidecar_path == NULL)
            undo_entry_add(undo,
                           UNDO_DELETE_CREATED,
                           target_sidecar_path,
                           NULL,
                           sidecar_signature);
    }

    return TRANSFER_DONE;

rollback_after_main:
    if (move) {
        gboolean preserve = FALSE;
        g_autoptr(GError) rollback_error = NULL;
        TransferProgress *saved_progress = active_progress;
        active_progress = NULL;
        gboolean rolled_back = move_tree_to(target, source, &preserve, &rollback_error);
        active_progress = saved_progress;
        if (!rolled_back) {
            if (error && *error)
                g_prefix_error(error, "Main item retained at the destination. Rollback failed (%s). ",
                               rollback_error ? rollback_error->message : "unknown error");
            retain_transfer_backups(ctx, error);
            return TRANSFER_FAILED;
        }
    }
rollback:
    /* Never remove a conflicting item created by a concurrent writer. */
    if (error && g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_EXISTS)) {
        retain_transfer_backups(ctx, error);
        return TRANSFER_FAILED;
    }
    if (backup_main == NULL)
        delete_tree_file(target, NULL);
    if (attempted_sidecar && target_sidecar != NULL && backup_sidecar == NULL)
        delete_tree_file(target_sidecar, NULL);
    if (backup_main && !restore_backup_now(backup_main, target, NULL))
        retain_transfer_backups(ctx, error);
    if (backup_sidecar && target_sidecar) {
        gboolean restored;
        if (attempted_sidecar)
            restored = restore_backup_now(backup_sidecar, target_sidecar, NULL);
        else {
            /* Another writer may have created a new sidecar during the
             * main transfer. Restore without overwriting it. */
            TransferProgress *saved_progress = active_progress;
            active_progress = NULL;
            restored = copy_tree_to(backup_sidecar, target_sidecar, G_FILE_COPY_NONE, NULL);
            if (restored) restored = delete_tree_file(backup_sidecar, NULL);
            active_progress = saved_progress;
        }
        if (!restored) retain_transfer_backups(ctx, error);
    }
    return TRANSFER_FAILED;
}

static TransferResult
transfer_one(DOpenOperationContext *ctx,
             GFile *source,
             GFile *destination_dir,
             gboolean move,
             gboolean undo_move_back,
             const char *operation,
             ConflictState *conflicts,
             UndoEntry *undo,
             GError **error)
{
    g_autofree char *name = g_file_get_basename(source);
    g_autoptr(GFile) target = name != NULL
        ? g_file_get_child(destination_dir, name)
        : NULL;

    if (target == NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_FILENAME,
                            "The selected item has no usable filename.");
        return TRANSFER_FAILED;
    }
    return transfer_one_to_target(ctx,
                                  source,
                                  target,
                                  move,
                                  undo_move_back,
                                  operation,
                                  conflicts,
                                  undo,
                                  error);
}

/* Snapshot matching leaves before changing anything. Drawers are traversal
 * paths, not matches; a filtered Move never removes a source drawer or
 * unselected descendants. Associated .uaem files travel with their primary. */
static gboolean collect_matching(GFile *file,GRegex *pattern,GPtrArray *out,
                                 guint depth,GError **error)
{
    if (depth>128 || out->len>=1000000) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"Filtered workset exceeds the safety limit.");
        return FALSE;
    }
    if (!operation_check_file(file,error)) return FALSE;
    g_autoptr(GFileInfo) info=g_file_query_info(file,"standard::type,standard::name",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL,error);
    if (!info) return FALSE;
    if (g_file_info_get_file_type(info)!=G_FILE_TYPE_DIRECTORY) {
        g_autofree char *name=g_file_get_basename(file);
        if (dopen_pattern_matches(pattern,name) && !uaem_sidecar_has_primary(file))
            g_ptr_array_add(out,g_object_ref(file));
        return TRUE;
    }
    g_autoptr(GFileEnumerator) it=g_file_enumerate_children(file,"standard::name",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL,error);
    if(!it) return FALSE;
    for (;;) {
        if (!operation_check_file(file,error)) return FALSE;
        if(active_progress && g_cancellable_is_cancelled(active_progress->cancellable)) {
            g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_CANCELLED,"Operation cancelled.");
            return FALSE;
        }
        g_autoptr(GFileInfo) child=g_file_enumerator_next_file(it,NULL,error);
        if(!child) return !*error;
        g_autoptr(GFile) entry=g_file_get_child(file,g_file_info_get_name(child));
        if(!collect_matching(entry,pattern,out,depth+1,error))return FALSE;
    }
}

static GPtrArray *filtered_workset(GPtrArray *files,const char *filter,GError **error)
{
    if (!filter || !*filter) return g_ptr_array_ref(files);
    g_autoptr(GRegex) pattern=dopen_pattern_compile(filter,error);
    if(!pattern)return NULL;
    GPtrArray *work=g_ptr_array_new_with_free_func(g_object_unref);
    for(guint i=0;i<files->len;i++)
        if(!collect_matching(g_ptr_array_index(files,i),pattern,work,0,error)) {
            g_ptr_array_unref(work);return NULL;
        }
    return work;
}

/* Existing directories are merged, never replaced wholesale. Undo only
 * removes directories we created, and only when they are empty. */
static gboolean ensure_filtered_dir(GFile *dir,GFile *boundary,UndoEntry *undo,GError **error)
{
    if (!operation_check_file(dir,error))return FALSE;
    if (g_file_equal(dir,boundary)) {
        GFileType type=g_file_query_file_type(dir,G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL);
        if(type==G_FILE_TYPE_DIRECTORY)return TRUE;
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_NOT_DIRECTORY,"Destination is not a real drawer.");
        return FALSE;
    }
    if(!g_file_has_prefix(dir,boundary)){
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_FILENAME,"Target escapes destination.");
        return FALSE;
    }
    g_autoptr(GFile) parent=g_file_get_parent(dir);
    if(!ensure_filtered_dir(parent,boundary,undo,error))return FALSE;
    gboolean exists=FALSE;
    if(!query_entry_exists(dir,&exists,error))return FALSE;
    if(exists){
        if(g_file_query_file_type(dir,G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL)==G_FILE_TYPE_DIRECTORY)return TRUE;
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_EXISTS,"A filtered target drawer collides with a file or link.");
        return FALSE;
    }
    if(!g_file_make_directory(dir,NULL,error))return FALSE;
    g_autofree char *path=g_file_get_path(dir);
    undo_entry_add(undo,UNDO_REMOVE_EMPTY_DIR,path,NULL,NULL);
    return operation_check_file(dir,error);
}

static gboolean filtered_parent_chain(GFile *leaf,GFile *root,GError **error)
{
    g_autoptr(GFile) parent=g_file_get_parent(leaf);
    while(parent && (g_file_equal(parent,root)||g_file_has_prefix(parent,root))){
        if(!operation_check_file(parent,error))return FALSE;
        if(g_file_query_file_type(parent,G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL)!=G_FILE_TYPE_DIRECTORY){
            g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"A filtered source drawer changed to a link or disappeared.");return FALSE;
        }
        if(g_file_equal(parent,root))return TRUE;
        GFile *next=g_file_get_parent(parent);g_object_unref(parent);parent=next;
    }
    g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_FILENAME,"Filtered source escapes selected drawer.");
    return FALSE;
}

static TransferResult transfer_filtered_target(DOpenOperationContext *ctx,GFile *source,GFile *target,
    gboolean move,const char *operation,ConflictState *conflicts,UndoEntry *undo,
    const char *filter,GError **error)
{
    if(!filter || !*filter)
        return transfer_one_to_target(ctx,source,target,move,move,operation,conflicts,undo,error);
    g_autoptr(GRegex) pattern=dopen_pattern_compile(filter,error);
    if(!pattern)return TRANSFER_FAILED;
    if(!operation_check_file(source,error)||!operation_check_file(target,error))return TRANSFER_FAILED;
    if(g_file_query_file_type(source,G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL)!=G_FILE_TYPE_DIRECTORY){
        g_autofree char *name=g_file_get_basename(source);
        return dopen_pattern_matches(pattern,name)?
            transfer_one_to_target(ctx,source,target,move,move,operation,conflicts,undo,error):TRANSFER_SKIPPED;
    }
    if(transfer_overlaps(source,target,TRUE)){
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_WOULD_RECURSE,"Filtered source and destination drawers overlap.");
        return TRANSFER_FAILED;
    }
    g_autoptr(GPtrArray) work=g_ptr_array_new_with_free_func(g_object_unref);
    if(!collect_matching(source,pattern,work,0,error))return TRANSFER_FAILED;
    g_autoptr(GFile) boundary=g_file_get_parent(target);
    gboolean changed=FALSE;
    for(guint i=0;i<work->len;i++){
        GFile *leaf=g_ptr_array_index(work,i);
        g_autofree char *relative=g_file_get_relative_path(source,leaf);
        if(!relative){g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_FILENAME,"Invalid filtered relative path.");return TRANSFER_FAILED;}
        g_autoptr(GFile) to=g_file_resolve_relative_path(target,relative);
        g_autoptr(GFile) parent=g_file_get_parent(to);
        if(!operation_check_file(leaf,error)||!filtered_parent_chain(leaf,source,error))return TRANSFER_FAILED;
        /* A file that changed into a directory after enumeration must not
         * silently turn into an unfiltered recursive move. */
        if(g_file_query_file_type(leaf,G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL)==G_FILE_TYPE_DIRECTORY){
            g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"Filtered source changed during transfer.");return TRANSFER_FAILED;
        }
        if(!ensure_filtered_dir(parent,boundary,undo,error))return TRANSFER_FAILED;
        TransferResult result=transfer_one_to_target(ctx,leaf,to,move,move,operation,conflicts,undo,error);
        if(result==TRANSFER_FAILED || result==TRANSFER_CANCELLED)return result;
        if(result==TRANSFER_DONE)changed=TRUE;
    }
    return changed?TRANSFER_DONE:TRANSFER_SKIPPED;
}

static TransferResult transfer_filtered(DOpenOperationContext *ctx,GFile *source,GFile *dest,
    gboolean move,const char *operation,ConflictState *conflicts,UndoEntry *undo,
    const char *filter,GError **error)
{
    g_autofree char *name=g_file_get_basename(source);
    if(!name){g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_FILENAME,"Missing source name.");return TRANSFER_FAILED;}
    g_autoptr(GFile) target=g_file_get_child(dest,name);
    return transfer_filtered_target(ctx,source,target,move,operation,conflicts,undo,filter,error);
}

gboolean
dopen_operation_transfer_files(DOpenOperationContext *ctx,
                               DOpenLister *source,
                               DOpenLister *target,
                               GPtrArray *files,
                               GFile *drop_destination,
                               gboolean move)
{
    g_autoptr(GFile) destination = NULL;
    g_autoptr(GError) error = NULL;
    ConflictState conflicts = {0};
    g_autofree char *filter=g_strdup(dopen_lister_get_operation_filter(source));
    UndoEntry *undo = undo_entry_new(move ? "Move" : "Copy");
    guint done = 0;
    gboolean cancelled = FALSE;
    TransferProgress *progress = NULL;

    g_return_val_if_fail(ctx != NULL, FALSE);
    g_return_val_if_fail(source != NULL, FALSE);
    g_return_val_if_fail(target != NULL, FALSE);
    g_return_val_if_fail(files != NULL, FALSE);

    if (source == target || files->len == 0) {
        undo_entry_free(undo);
        return FALSE;
    }
    if (move && dopen_lister_is_read_only(source)) {
        dopen_lister_set_status(source,
                              "Move cannot change this read-only location.");
        undo_entry_free(undo);
        return FALSE;
    }
    if (drop_destination != NULL)
        destination = g_object_ref(drop_destination);
    else
        destination = dopen_lister_get_current_dir(target);
    if (destination == NULL) {
        undo_entry_free(undo);
        return FALSE;
    }

    /* trash:/// is a virtual GIO location, not an ordinary destination
     * directory.  Moving to an open Trash lister must create freedesktop
     * Trash metadata through the same path as the Trash command. */
    if (g_file_has_uri_scheme(destination, "trash")) {
        if(filter && *filter && move) {
            status(ctx,"Clear the operation filter before moving whole items to Trash.");
            undo_entry_free(undo);
            return FALSE;
        }
        undo_entry_free(undo);
        if (!move) {
            dopen_lister_set_status(target,
                                    "Copy into Trash is not supported; use Move or Trash.");
            return FALSE;
        }
        return transfer_files_to_trash(ctx, source, target, files);
    }

    if (dopen_lister_is_read_only(target)) {
        dopen_lister_set_status(target,
                              "Files cannot be dropped into this read-only location.");
        undo_entry_free(undo);
        return FALSE;
    }

    progress = progress_begin(ctx, move ? "Moving files" : "Copying files");

    for (guint i = 0; i < files->len; i++) {
        TransferResult result = transfer_filtered(ctx,
                                             g_ptr_array_index(files, i),
                                             destination,
                                             move,
                                             move ? "Move conflict" : "Copy conflict",
                                             &conflicts,
                                             undo,
                                             filter,
                                             &error);
        if (result == TRANSFER_DONE)
            done++;
        else if (result == TRANSFER_CANCELLED) {
            cancelled = TRUE;
            break;
        } else if (result == TRANSFER_FAILED) {
            break;
        }
    }

    progress_end(progress);
    remember_undo_entry(ctx, undo);
    dopen_lister_refresh(source);
    dopen_lister_refresh(target);

    if (error != NULL) {
        g_autofree char *message = g_strdup_printf(
            "%s stopped after %u item(s): %s",
            move ? "Move" : "Copy",
            done,
            error->message);
        alert(ctx, "Drag and drop failed", message);
        return FALSE;
    }

    {
        g_autofree char *message = g_strdup_printf(
            "%s %s: %u item(s).",
            move ? "Move" : "Copy",
            cancelled ? "cancelled after" : "complete",
            done);
        dopen_lister_set_status(target, message);
    }
    return !cancelled;
}

static void
do_copy_move(DOpenOperationContext *ctx, gboolean move)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GFile) destination = dopen_lister_get_current_dir(other_lister(ctx));
    g_autoptr(GError) error = NULL;
    ConflictState conflicts = {0};
    g_autofree char *filter=g_strdup(dopen_lister_get_operation_filter(ctx->active));
    UndoEntry *undo = undo_entry_new(move ? "Move" : "Copy");
    guint done = 0;
    gboolean cancelled = FALSE;
    TransferProgress *progress = NULL;

    if (move && !ensure_active_writable(ctx, "Move")) {
        undo_entry_free(undo);
        return;
    }
    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more items first.");
        undo_entry_free(undo);
        return;
    }
    if (destination == NULL) {
        status(ctx, "No destination drawer is open.");
        undo_entry_free(undo);
        return;
    }

    if (g_file_has_uri_scheme(destination, "trash")) {
        if(filter && *filter && move) {
            status(ctx,"Clear the operation filter before moving whole items to Trash.");
            undo_entry_free(undo);
            return;
        }
        undo_entry_free(undo);
        if (!move) {
            status(ctx, "Copy into Trash is not supported; use Move or Trash.");
            return;
        }
        transfer_files_to_trash(ctx,
                                ctx->active,
                                other_lister(ctx),
                                selected);
        return;
    }

    if (!ensure_other_writable(ctx, move ? "Move" : "Copy")) {
        undo_entry_free(undo);
        return;
    }

    progress = progress_begin(ctx, move ? "Moving files" : "Copying files");

    for (guint i = 0; i < selected->len; i++) {
        TransferResult result = transfer_filtered(ctx,
                                             g_ptr_array_index(selected, i),
                                             destination,
                                             move,
                                             move ? "Move conflict" : "Copy conflict",
                                             &conflicts,
                                             undo,
                                             filter,
                                             &error);
        if (result == TRANSFER_DONE)
            done++;
        else if (result == TRANSFER_CANCELLED) {
            cancelled = TRUE;
            break;
        } else if (result == TRANSFER_FAILED) {
            break;
        }
    }

    progress_end(progress);
    remember_undo_entry(ctx, undo);
    dopen_lister_refresh(ctx->active);
    dopen_lister_refresh(other_lister(ctx));

    if (error != NULL) {
        g_autofree char *message = g_strdup_printf(
            "%s stopped after %u item(s): %s",
            move ? "Move" : "Copy",
            done,
            error->message);
        alert(ctx, "Operation failed", message);
    } else {
        g_autofree char *message = g_strdup_printf(
            "%s %s: %u item(s).",
            move ? "Move" : "Copy",
            cancelled ? "cancelled after" : "complete",
            done);
        status(ctx, message);
    }
}


typedef struct {
    DOpenOperationContext *ctx;
    const char *kind;
    GtkWidget *entry;
    DOpenLister *lister;
    GFile *directory;
} TextDialogData;

static gboolean
valid_new_item_name(const char *name, GError **error)
{
    if (name == NULL || *name == '\0') {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "Enter a name.");
        return FALSE;
    }
    if (g_str_equal(name, ".") || g_str_equal(name, "..") ||
        strchr(name, G_DIR_SEPARATOR) != NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "The name must be a single file or directory name and cannot contain '/'.");
        return FALSE;
    }
    return TRUE;
}

static gboolean
create_empty_item_direct(GFile *target,
                         gboolean directory,
                         UndoEntry *undo,
                         GError **error)
{
    g_autofree char *path = NULL;
    g_autofree char *signature = NULL;

    if (!operation_check_file(target,error)) return FALSE;
    if (g_file_query_exists(target, NULL)) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_EXISTS,
                            "An item with that name already exists.");
        return FALSE;
    }

    if (directory) {
        if (!g_file_make_directory(target, NULL, error))
            return FALSE;
    } else {
        g_autoptr(GFileOutputStream) stream = g_file_create(target,
                                                            G_FILE_CREATE_NONE,
                                                            NULL,
                                                            error);
        if (stream == NULL)
            return FALSE;
        if (!g_output_stream_close(G_OUTPUT_STREAM(stream), NULL, error)) {
            g_file_delete(target, NULL, NULL);
            return FALSE;
        }
    }

    path = g_file_get_path(target);
    signature = file_signature(target, NULL);
    if (path != NULL)
        undo_entry_add(undo,
                       UNDO_DELETE_CREATED,
                       path,
                       NULL,
                       signature);
    return TRUE;
}

static void
text_dialog_response(GtkDialog *dialog, int response, gpointer user_data)
{
    TextDialogData *data = user_data;
    DOpenOperationContext *ctx = data->ctx;

    if (response == GTK_RESPONSE_OK) {
        const char *name = gtk_editable_get_text(GTK_EDITABLE(data->entry));
        g_autofree char *typed_name=NULL;
        const char *extension=g_str_equal(data->kind,"text")?".txt":g_str_equal(data->kind,"docx")?".docx":g_str_equal(data->kind,"odt")?".odt":NULL;
        g_autofree char *lower=g_ascii_strdown(name,-1);
        if(*name && extension && !g_str_has_suffix(lower,extension)) {
            typed_name=g_strconcat(name,extension,NULL);name=typed_name;
        }
        if(*name && g_str_equal(data->kind,"newarchive") && !strchr(name,'.')) {
            typed_name=g_strconcat(name,".lha",NULL);name=typed_name;
        }
        g_autoptr(GFile) directory = dopen_lister_get_current_dir(data->lister);
        g_autoptr(GFile) target = NULL;
        g_autoptr(GError) error = NULL;
        ConflictState conflicts = {0};
        UndoEntry *undo = NULL;
        TransferResult result = TRANSFER_FAILED;

        if (directory && data->directory && g_file_equal(directory,data->directory) &&
            !dopen_lister_is_read_only(data->lister) && valid_new_item_name(name,&error))
            target = g_file_get_child(directory, name);

        if (target == NULL) {
            alert(ctx, "Operation failed", "Enter a valid name.");
        } else if (g_strcmp0(data->kind, "rename") == 0 ||
                   g_strcmp0(data->kind, "copyas") == 0 ||
                   g_strcmp0(data->kind, "moveas") == 0 ||
                   g_strcmp0(data->kind, "clone") == 0) {
            g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
            gboolean move = g_strcmp0(data->kind, "rename") == 0 || g_strcmp0(data->kind, "moveas") == 0;
            undo = undo_entry_new(data->kind);
            if (g_strcmp0(data->kind, "copyas") == 0 || g_strcmp0(data->kind, "moveas") == 0) {
                g_clear_object(&directory);
                directory = dopen_lister_get_current_dir(other_lister(ctx));
                g_clear_object(&target);
                if (directory != NULL) target = g_file_get_child(directory, name);
            }
            if (target != NULL && selected != NULL && selected->len == 1 && valid_new_item_name(name, &error)) {
                result = transfer_one_to_target(ctx,
                                                g_ptr_array_index(selected, 0),
                                                target,
                                                move,
                                                move,
                                                "Named transfer conflict",
                                                &conflicts,
                                                undo,
                                                &error);
            }
        } else {
            gboolean directory_item = g_strcmp0(data->kind, "drawer") == 0;
            undo = undo_entry_new(directory_item ? "New Dir" : "New File");
            if(valid_new_item_name(name,&error) && (g_str_equal(data->kind,"docx") ||
                g_str_equal(data->kind,"odt") || g_str_equal(data->kind,"newarchive"))) {
                g_autofree char *path=g_file_get_path(target);
                g_autofree char *helper=g_find_program_in_path("dopen-lha-helper");
                if(path && helper && operation_check_file(target,&error)) {
                    char *argv[]={helper,"new",path,(char *)(g_str_equal(data->kind,"newarchive")?"archive":data->kind),NULL};
                    if(run_sync(ctx,NULL,argv,"Could not create item",NULL)) {
                        g_autofree char *signature=file_signature(target,NULL);
                        undo_entry_add(undo,UNDO_DELETE_CREATED,path,NULL,signature);
                        result=TRANSFER_DONE;
                    } else {
                        /* run_sync already presented a useful error. */
                        result=TRANSFER_CANCELLED;
                    }
                } else if(!error) {
                    g_set_error_literal(&error,G_IO_ERROR,G_IO_ERROR_NOT_SUPPORTED,
                                        "A local drawer and Directory Open's archive helper are required.");
                }
            } else if (valid_new_item_name(name, &error) &&
                create_empty_item_direct(target,directory_item,undo,&error)) {
                result=TRANSFER_DONE;
            }
        }

        if (result == TRANSFER_DONE) {
            remember_undo_entry(ctx, undo);
            undo = NULL;
        } else if (result == TRANSFER_SKIPPED || result == TRANSFER_CANCELLED) {
            undo_entry_free(undo);
            undo = NULL;
        } else {
            undo_entry_free(undo);
            undo = NULL;
            g_autofree char *target_name = target != NULL
                ? g_file_get_parse_name(target)
                : NULL;
            g_autofree char *detail = target_name != NULL
                ? g_strdup_printf("Could not create or rename:\n%s\n\n%s",
                                  target_name,
                                  error != NULL
                                      ? error->message
                                      : "Invalid name or selection.")
                : g_strdup(error != NULL
                               ? error->message
                               : "Invalid name or selection.");
            alert(ctx, "Operation failed", detail);
        }
        dopen_lister_refresh(ctx->source);
        dopen_lister_refresh(ctx->destination);
    }

    gtk_window_destroy(GTK_WINDOW(dialog));
    g_clear_object(&data->directory);
    g_free(data);
}

typedef struct {
    DOpenOperationContext *ctx;
    DOpenLister *source_lister,*dest_lister;
    GFile *directory;
    GPtrArray *files;
    GPtrArray *entries;
    GtkWidget *pattern;
    char *filter;
    const char *kind;
} NamedDialog;

static void named_dialog_free(NamedDialog *data)
{
    g_object_unref(data->directory);
    g_ptr_array_unref(data->files);
    g_ptr_array_unref(data->entries);
    g_free(data->filter);
    g_free(data);
}

/* Expand only documented tokens; other text is literal. */
static char *expand_name_pattern(const char *pattern,const char *name,guint index)
{
    const char *dot=strrchr(name,'.');
    g_autofree char *stem=(dot && dot!=name)?g_strndup(name,dot-name):g_strdup(name);
    const char *extension=(dot && dot!=name)?dot:"";
    GString *out=g_string_new(NULL);
    for(const char *p=pattern;*p;) {
        if(g_str_has_prefix(p,"{name}")){g_string_append(out,name);p+=6;}
        else if(g_str_has_prefix(p,"{stem}")){g_string_append(out,stem);p+=6;}
        else if(g_str_has_prefix(p,"{ext}")){g_string_append(out,extension);p+=5;}
        else if(g_str_has_prefix(p,"{n}")){g_string_append_printf(out,"%u",index+1);p+=3;}
        else g_string_append_c(out,*p++);
    }
    return g_string_free(out,FALSE);
}
static void named_pattern_preview(GtkButton *button,gpointer user_data)
{
    (void)button;
    NamedDialog *data=user_data;
    const char *pattern=gtk_editable_get_text(GTK_EDITABLE(data->pattern));
    for(guint i=0;i<data->files->len;i++){
        g_autofree char *name=g_file_get_basename(g_ptr_array_index(data->files,i));
        g_autofree char *expanded=expand_name_pattern(pattern,name,i);
        gtk_editable_set_text(GTK_EDITABLE(g_ptr_array_index(data->entries,i)),expanded);
    }
}
static gboolean named_same_location(GFile *a,GFile *b)
{
    if(!a||!b)return FALSE;
    if(g_file_equal(a,b))return TRUE;
    g_autoptr(GFile) ap=g_file_get_parent(a),bp=g_file_get_parent(b);
    g_autofree char *an=g_file_get_basename(a),*bn=g_file_get_basename(b);
    g_autofree char *af=an?g_utf8_casefold(an,-1):NULL,*bf=bn?g_utf8_casefold(bn,-1):NULL;
    if(ap && bp && g_file_equal(ap,bp) && g_strcmp0(af,bf)==0)return TRUE;
    g_autofree char *patha=g_file_get_path(a),*pathb=g_file_get_path(b);
    struct stat sa,sb;
    return patha && pathb && lstat(patha,&sa)==0 && lstat(pathb,&sb)==0 &&
           sa.st_dev==sb.st_dev && sa.st_ino==sb.st_ino;
}
static void named_dialog_response(GtkDialog *dialog,int response,gpointer user_data)
{
    NamedDialog *data=user_data;
    DOpenOperationContext *ctx=data->ctx;
    if(response!=GTK_RESPONSE_OK){gtk_window_destroy(GTK_WINDOW(dialog));named_dialog_free(data);return;}
    g_auto(GStrv) names=g_new0(char*,data->files->len+1);
    g_autoptr(GHashTable) claimed=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    g_autoptr(GError) error=NULL;
    gboolean move=g_str_equal(data->kind,"rename")||g_str_equal(data->kind,"moveas");
    /* Validate the entire batch before touching anything. Reserve both main
     * and companion names, and never overwrite another selected source. */
    for(guint i=0;i<data->files->len;i++){
        const char *name=gtk_editable_get_text(GTK_EDITABLE(g_ptr_array_index(data->entries,i)));
        if(!valid_new_item_name(name,&error))goto invalid;
        names[i]=g_strdup(name);
        g_autoptr(GFile) target=g_file_get_child(data->directory,name);
        g_autoptr(GFile) side=uaem_sidecar_for(target);
        g_autofree char *key=g_utf8_casefold(name,-1);
        if(g_hash_table_contains(claimed,key)){
            g_set_error_literal(&error,G_IO_ERROR,G_IO_ERROR_EXISTS,"Two items have the same destination name.");goto invalid;
        }
        g_hash_table_add(claimed,g_steal_pointer(&key));
        if(side){
            g_autofree char *sn=g_file_get_basename(side);
            g_autofree char *sk=g_utf8_casefold(sn,-1);
            if(g_hash_table_contains(claimed,sk)){
                g_set_error_literal(&error,G_IO_ERROR,G_IO_ERROR_EXISTS,"A destination name conflicts with a companion file.");goto invalid;
            }
            g_hash_table_add(claimed,g_steal_pointer(&sk));
        }
        for(guint j=0;j<data->files->len;j++){
            GFile *src=g_ptr_array_index(data->files,j);
            g_autoptr(GFile) ss=uaem_sidecar_for(src);
            if(((i!=j || !move) && named_same_location(src,target)) || named_same_location(ss,target) ||
               (side && (named_same_location(src,side) || (i!=j && named_same_location(ss,side))))) {
                g_set_error_literal(&error,G_IO_ERROR,G_IO_ERROR_EXISTS,"A destination overlaps a selected source; rename in separate steps.");goto invalid;
            }
        }
    }
    if(!operation_check_file(data->directory,&error))goto invalid;
    for(guint i=0;i<data->files->len;i++)
        if(!operation_check_file(g_ptr_array_index(data->files,i),&error))goto invalid;
    {
        UndoEntry *undo=undo_entry_new(data->kind);
        ConflictState conflicts={0};
        guint done=0;
        gboolean cancelled=FALSE;
        gtk_widget_set_visible(GTK_WIDGET(dialog),FALSE);
        TransferProgress *progress=progress_begin(ctx,move?"Moving named items":"Copying named items");
        for(guint i=0;i<data->files->len;i++){
            GFile *src=g_ptr_array_index(data->files,i);
            g_autoptr(GFile) target=g_file_get_child(data->directory,names[i]);
            if(g_file_equal(src,target)) {
                if(move)continue;
                g_set_error_literal(&error,G_IO_ERROR,G_IO_ERROR_EXISTS,"Choose a different name for the clone.");break;
            }
            TransferResult result=transfer_filtered_target(ctx,src,target,move,
                "Named transfer conflict",&conflicts,undo,data->filter,&error);
            if(result==TRANSFER_DONE)done++;
            else if(result==TRANSFER_CANCELLED){cancelled=TRUE;break;}
            else if(result==TRANSFER_FAILED)break;
        }
        progress_end(progress);
        remember_undo_entry(ctx,undo);
        dopen_lister_refresh(data->source_lister);
        if(data->dest_lister!=data->source_lister)dopen_lister_refresh(data->dest_lister);
        g_autofree char *message=g_strdup_printf("%u item(s) completed%s%s",done,
            cancelled?"; cancelled":error?"; stopped: ":"",error?error->message:"");
        if(error)alert(ctx,"Named operation stopped",message);
        else dopen_lister_set_status(data->source_lister,message);
    }
    goto close;
invalid:
    alert(ctx,"Check destination names",error?error->message:"Invalid destination.");
    return;
close:
    gtk_window_destroy(GTK_WINDOW(dialog));
    named_dialog_free(data);
}
static void show_named_dialog(DOpenOperationContext *ctx,const char *title,const char *kind)
{
    gboolean opposite=g_str_equal(kind,"copyas")||g_str_equal(kind,"moveas");
    gboolean move=g_str_equal(kind,"rename")||g_str_equal(kind,"moveas");
    if((opposite && !ensure_other_writable(ctx,title)) ||
       ((!opposite || move) && !ensure_active_writable(ctx,title)))return;
    g_autoptr(GPtrArray) files=dopen_lister_get_selected_files(ctx->active);
    if(!files || !files->len){status(ctx,"Select one or more items first.");return;}
    DOpenLister *dest=opposite?other_lister(ctx):ctx->active;
    g_autoptr(GFile) directory=dopen_lister_get_current_dir(dest);
    if(!directory){status(ctx,"No destination drawer is open.");return;}
    NamedDialog *data=g_new0(NamedDialog,1);
    data->ctx=ctx;data->kind=kind;data->source_lister=ctx->active;data->dest_lister=dest;
    data->directory=g_steal_pointer(&directory);data->files=g_steal_pointer(&files);
    data->entries=g_ptr_array_new();
    if(opposite)data->filter=g_strdup(dopen_lister_get_operation_filter(ctx->active));
    GtkWidget *dialog=gtk_dialog_new_with_buttons(title,ctx->window,
        GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,"Cancel",GTK_RESPONSE_CANCEL,"Apply",GTK_RESPONSE_OK,NULL);
    GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(dialog)),*box=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
    gtk_widget_set_margin_start(box,12);gtk_widget_set_margin_end(box,12);
    gtk_widget_set_margin_top(box,12);gtk_widget_set_margin_bottom(box,12);
    g_autofree char *path=g_file_get_parse_name(data->directory);
    g_autofree char *desc=g_strdup_printf("Destination: %s%s%s",path,data->filter?" | Filter: ":"",data->filter?data->filter:"");
    GtkWidget *label=gtk_label_new(desc);
    gtk_label_set_wrap(GTK_LABEL(label),TRUE);gtk_label_set_xalign(GTK_LABEL(label),0);
    gtk_box_append(GTK_BOX(box),label);
    if(data->files->len>1){
        GtkWidget *hint=gtk_label_new("Batch pattern: {name}, {stem}, {ext} (includes dot), {n}. Preview then edit names individually.");
        gtk_label_set_wrap(GTK_LABEL(hint),TRUE);gtk_box_append(GTK_BOX(box),hint);
        GtkWidget *line=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
        data->pattern=gtk_entry_new();gtk_widget_set_hexpand(data->pattern,TRUE);
        gtk_editable_set_text(GTK_EDITABLE(data->pattern),g_str_equal(kind,"clone")?"{stem} copy{ext}":"{name}");
        GtkWidget *preview=gtk_button_new_with_label("Preview names");
        g_signal_connect(preview,"clicked",G_CALLBACK(named_pattern_preview),data);
        gtk_box_append(GTK_BOX(line),data->pattern);gtk_box_append(GTK_BOX(line),preview);gtk_box_append(GTK_BOX(box),line);
    }
    GtkWidget *scroll=gtk_scrolled_window_new(),*grid=gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid),8);gtk_grid_set_row_spacing(GTK_GRID(grid),6);
    for(guint i=0;i<data->files->len;i++){
        g_autofree char *name=g_file_get_basename(g_ptr_array_index(data->files,i));
        GtkWidget *original=gtk_label_new(name);gtk_label_set_ellipsize(GTK_LABEL(original),PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_max_width_chars(GTK_LABEL(original),35);gtk_label_set_xalign(GTK_LABEL(original),0);
        GtkWidget *entry=gtk_entry_new();gtk_widget_set_hexpand(entry,TRUE);
        g_autofree char *initial=g_str_equal(kind,"clone")?expand_name_pattern("{stem} copy{ext}",name,i):g_strdup(name);
        gtk_editable_set_text(GTK_EDITABLE(entry),initial);
        gtk_entry_set_activates_default(GTK_ENTRY(entry),TRUE);
        gtk_grid_attach(GTK_GRID(grid),original,0,i,1,1);gtk_grid_attach(GTK_GRID(grid),entry,1,i,1,1);
        g_ptr_array_add(data->entries,entry);
    }
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),grid);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll),MIN(330,42*(int)data->files->len));
    gtk_widget_set_vexpand(scroll,TRUE);gtk_box_append(GTK_BOX(box),scroll);
    gtk_box_append(GTK_BOX(area),box);gtk_window_set_default_size(GTK_WINDOW(dialog),620,-1);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog),GTK_RESPONSE_OK);
    g_signal_connect(dialog,"response",G_CALLBACK(named_dialog_response),data);
    gtk_window_present(GTK_WINDOW(dialog));
    GtkWidget *first=g_ptr_array_index(data->entries,0);
    gtk_widget_grab_focus(first);gtk_editable_select_region(GTK_EDITABLE(first),0,-1);
}

static void
show_text_dialog(DOpenOperationContext *ctx,
                 const char *title,
                 const char *kind)
{
    GtkWidget *dialog;
    GtkWidget *entry;
    GtkWidget *area;
    TextDialogData *data;

    if(g_str_equal(kind,"rename") || g_str_equal(kind,"copyas") ||
       g_str_equal(kind,"moveas") || g_str_equal(kind,"clone")) {
        show_named_dialog(ctx,title,kind);
        return;
    }
    if(!ensure_active_writable(ctx,title))return;

    dialog = gtk_dialog_new_with_buttons(title,
                                         ctx->window,
                                         GTK_DIALOG_MODAL |
                                             GTK_DIALOG_DESTROY_WITH_PARENT,
                                         "Cancel",
                                         GTK_RESPONSE_CANCEL,
                                         "OK",
                                         GTK_RESPONSE_OK,
                                         NULL);
    entry = gtk_entry_new();
    area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_widget_set_margin_start(entry, 12);
    gtk_widget_set_margin_end(entry, 12);
    gtk_widget_set_margin_top(entry, 12);
    gtk_widget_set_margin_bottom(entry, 12);
    gtk_box_append(GTK_BOX(area), entry);

    if (g_strcmp0(kind, "rename") == 0) {
        g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
        g_autofree char *basename = g_file_get_basename(
            g_ptr_array_index(selected, 0));
        gtk_editable_set_text(GTK_EDITABLE(entry), basename);
        gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
    }

    data = g_new0(TextDialogData, 1);
    data->ctx = ctx;
    data->kind = kind;
    data->entry = entry;
    data->lister=ctx->active;
    data->directory=dopen_lister_get_current_dir(ctx->active);
    const char *suggested=g_str_equal(kind,"text")?"Untitled.txt":g_str_equal(kind,"docx")?"Untitled.docx":
        g_str_equal(kind,"odt")?"Untitled.odt":g_str_equal(kind,"newarchive")?"Archive.lha":NULL;
    if(suggested) {
        gtk_editable_set_text(GTK_EDITABLE(entry),suggested);
        gtk_editable_select_region(GTK_EDITABLE(entry),0,strchr(suggested,'.')-suggested);
    }
    if(g_str_equal(kind,"newarchive"))gtk_entry_set_placeholder_text(GTK_ENTRY(entry),"Name ending .lha, .zip or .tar.gz");
    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(text_dialog_response),
                     data);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_window_present(GTK_WINDOW(dialog));
    gtk_widget_grab_focus(entry);
}

static GFile *
find_trashed_file_for_original_path(const char *original_path, GError **error)
{
    g_autoptr(GFile) trash = g_file_new_for_uri("trash:///");
    g_autoptr(GFileEnumerator) enumerator = NULL;
    g_autoptr(GFile) best = NULL;
    g_autofree char *best_date = NULL;

    enumerator = g_file_enumerate_children(
        trash,
        G_FILE_ATTRIBUTE_STANDARD_NAME ","
        G_FILE_ATTRIBUTE_TRASH_ORIG_PATH ","
        G_FILE_ATTRIBUTE_TRASH_DELETION_DATE,
        G_FILE_QUERY_INFO_NONE,
        NULL,
        error);
    if (enumerator == NULL)
        return NULL;

    while (TRUE) {
        g_autoptr(GFileInfo) info = g_file_enumerator_next_file(
            enumerator, NULL, error);
        const char *trashed_original;
        const char *name;
        const char *date;

        if (info == NULL)
            break;

        trashed_original = g_file_info_get_attribute_byte_string(
            info, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH);
        if (g_strcmp0(trashed_original, original_path) != 0)
            continue;

        name = g_file_info_get_name(info);
        if (name == NULL)
            continue;

        date = g_file_info_get_attribute_string(
            info, G_FILE_ATTRIBUTE_TRASH_DELETION_DATE);
        if (best == NULL || g_strcmp0(date, best_date) > 0) {
            g_clear_object(&best);
            best = g_file_get_child(trash, name);
            g_free(best_date);
            best_date = g_strdup(date);
        }
    }

    if (error != NULL && *error != NULL)
        return NULL;
    return best == NULL ? NULL : g_object_ref(best);
}

static gboolean
remove_stale_mount_trashinfo(GFile *file)
{
    g_autofree char *basename = g_file_get_basename(file);
    g_autofree char *trash_name = g_strdup_printf(".Trash-%lu",
                                                   (unsigned long)getuid());
    g_autoptr(GFile) directory = g_file_get_parent(file);

    if (basename == NULL || directory == NULL)
        return FALSE;

    while (directory != NULL) {
        g_autoptr(GFile) trash = g_file_get_child(directory, trash_name);

        if (g_file_query_file_type(trash,
                                   G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                   NULL) == G_FILE_TYPE_DIRECTORY) {
            g_autoptr(GFile) info_directory = g_file_get_child(trash, "info");
            g_autoptr(GFile) files_directory = g_file_get_child(trash, "files");
            g_autofree char *info_name = g_strconcat(basename,
                                                     ".trashinfo",
                                                     NULL);
            g_autoptr(GFile) info = g_file_get_child(info_directory, info_name);
            g_autoptr(GFile) payload = g_file_get_child(files_directory,
                                                        basename);
            GFileType info_type = g_file_query_file_type(
                info, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL);

            /* A previous interrupted/emptied Trash can leave only its metadata
             * file behind.  GLib then repeatedly chooses the same final name
             * and its atomic rename fails with G_IO_ERROR_EXISTS.  Remove only
             * that provably orphaned regular metadata file; never touch a live
             * Trash payload and never follow a symlink. */
            if (info_type == G_FILE_TYPE_REGULAR &&
                !g_file_query_exists(payload, NULL)) {
                return g_file_delete(info, NULL, NULL);
            }
            return FALSE;
        }

        {
            GFile *parent = g_file_get_parent(directory);
            g_object_unref(directory);
            directory = parent;
        }
    }
    return FALSE;
}

/* Put a local file into the user's central freedesktop Trash.  This is the
 * safe fallback for writable PFS3/FUSE mounts: GIO normally tries to build a
 * per-filesystem .Trash-UID directory on the HDF, and some FUSE filesystems
 * cannot complete its atomic .trashinfo sequence.  The payload is copied or
 * moved first and the HDF source is removed only after that succeeds. */
static gboolean
trash_one_to_home(GFile *file, GError **error)
{
    g_autofree char *original_path = g_file_get_path(file);
    g_autofree char *basename = g_file_get_basename(file);
    g_autofree char *trash_root_path = NULL;
    g_autofree char *files_path = NULL;
    g_autofree char *info_path = NULL;
    g_autofree char *escaped_path = NULL;
    g_autoptr(GDateTime) deletion_time = NULL;
    g_autofree char *date = NULL;
    g_autofree char *contents = NULL;
    g_autoptr(GFile) files_directory = NULL;
    g_autoptr(GFile) info_directory = NULL;
    g_autoptr(GFile) payload = NULL;
    g_autoptr(GFile) metadata = NULL;
    g_autoptr(GFileOutputStream) output = NULL;
    gboolean preserve_payload = FALSE;

    if (original_path == NULL || basename == NULL || *basename == '\0') {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_SUPPORTED,
                            "Only local files can be moved to Linux Trash.");
        return FALSE;
    }

    trash_root_path = g_build_filename(g_get_user_data_dir(), "Trash", NULL);
    files_path = g_build_filename(trash_root_path, "files", NULL);
    info_path = g_build_filename(trash_root_path, "info", NULL);
    if (g_mkdir_with_parents(files_path, 0700) != 0 ||
        g_mkdir_with_parents(info_path, 0700) != 0) {
        int saved_errno = errno;
        g_set_error(error,
                    G_IO_ERROR,
                    g_io_error_from_errno(saved_errno),
                    "Could not create Linux Trash: %s",
                    g_strerror(saved_errno));
        return FALSE;
    }
    /* Tighten permissions if an existing directory was created too broadly. */
    g_chmod(trash_root_path, 0700);
    g_chmod(files_path, 0700);
    g_chmod(info_path, 0700);

    files_directory = g_file_new_for_path(files_path);
    info_directory = g_file_new_for_path(info_path);
    for (guint suffix = 0; suffix < G_MAXUINT; suffix++) {
        g_autofree char *candidate = suffix == 0
            ? g_strdup(basename)
            : g_strdup_printf("%s-%u", basename, suffix);
        g_autofree char *metadata_name = g_strconcat(candidate,
                                                     ".trashinfo",
                                                     NULL);
        g_autoptr(GFile) candidate_payload = g_file_get_child(files_directory,
                                                              candidate);
        g_autoptr(GFile) candidate_metadata = g_file_get_child(info_directory,
                                                               metadata_name);

        if (g_file_query_exists(candidate_payload, NULL) ||
            g_file_query_exists(candidate_metadata, NULL))
            continue;

        payload = g_steal_pointer(&candidate_payload);
        metadata = g_steal_pointer(&candidate_metadata);
        break;
    }
    if (payload == NULL || metadata == NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NO_SPACE,
                            "Could not choose a free name in Linux Trash.");
        return FALSE;
    }

    escaped_path = g_uri_escape_string(original_path,
                                       G_URI_RESERVED_CHARS_ALLOWED_IN_PATH,
                                       TRUE);
    deletion_time = g_date_time_new_now_local();
    date = g_date_time_format(deletion_time, "%Y-%m-%dT%H:%M:%S");
    contents = g_strdup_printf("[Trash Info]\nPath=%s\nDeletionDate=%s\n",
                               escaped_path,
                               date);

    /* Reserve the metadata name without replacing any existing Trash record. */
    output = g_file_create(metadata,
                           G_FILE_CREATE_PRIVATE,
                           NULL,
                           error);
    if (output == NULL)
        return FALSE;
    if (!g_output_stream_write_all(G_OUTPUT_STREAM(output),
                                   contents,
                                   strlen(contents),
                                   NULL,
                                   NULL,
                                   error) ||
        !g_output_stream_close(G_OUTPUT_STREAM(output), NULL, error)) {
        g_file_delete(metadata, NULL, NULL);
        return FALSE;
    }

    if (!move_tree_to(file,
                      payload,
                      &preserve_payload,
                      error)) {
        /* If removal of the original failed after a complete copy, keep the
         * valid Trash copy and its metadata.  Otherwise remove any incomplete
         * destination and its reserved metadata. */
        if (!preserve_payload) {
            delete_tree_file(payload, NULL);
            g_file_delete(metadata, NULL, NULL);
        }
        return FALSE;
    }

    return TRUE;
}

static gboolean
trash_one(GFile *file, GError **error)
{
    g_autoptr(GError) first_error = NULL;

    if(!operation_check_file(file,error))return FALSE;
    if (g_file_trash(file, NULL, &first_error))
        return TRUE;

    if (g_error_matches(first_error, G_IO_ERROR, G_IO_ERROR_EXISTS) &&
        remove_stale_mount_trashinfo(file)) {
        g_clear_error(&first_error);
        if (g_file_trash(file, NULL, &first_error))
            return TRUE;
    }

    /* A failed GIO Trash attempt must not force permanent deletion.  For a
     * local source, fall back to the user's central Linux Trash using the
     * same copy-then-remove safety rule as an HDF-to-Linux move. */
    {
        g_autofree char *local_path = g_file_get_path(file);
        g_autoptr(GError) fallback_error = NULL;

        if (local_path != NULL) {
            if (trash_one_to_home(file, &fallback_error))
                return TRUE;
            if (fallback_error != NULL) {
                g_set_error(error,
                            fallback_error->domain,
                            fallback_error->code,
                            "%s (the normal Trash method also failed: %s)",
                            fallback_error->message,
                            first_error != NULL ? first_error->message : "unknown error");
                return FALSE;
            }
        }
    }

    g_propagate_error(error, g_steal_pointer(&first_error));
    return FALSE;
}

static gboolean
transfer_files_to_trash(DOpenOperationContext *ctx,
                        DOpenLister *source,
                        DOpenLister *target,
                        GPtrArray *files)
{
    g_autoptr(GError) error = NULL;
    UndoEntry *undo = undo_entry_new("Trash");
    TransferProgress *progress = progress_begin(ctx, "Moving files to Trash");
    guint done = 0;

    for (guint i = 0; i < files->len; i++) {
        GFile *file = g_ptr_array_index(files, i);
        g_autoptr(GFile) sidecar = uaem_sidecar_for(file);
        g_autofree char *original_path = g_file_get_path(file);
        g_autofree char *sidecar_path = sidecar != NULL
            ? g_file_get_path(sidecar)
            : NULL;

        progress_set_item(file);
        if (!trash_one(file, &error))
            break;
        if (original_path != NULL)
            undo_entry_add(undo,
                           UNDO_RESTORE_TRASH,
                           original_path,
                           NULL,
                           NULL);

        if (sidecar != NULL && g_file_query_exists(sidecar, NULL)) {
            if (!trash_one(sidecar, &error))
                break;
            if (sidecar_path != NULL)
                undo_entry_add(undo,
                               UNDO_RESTORE_TRASH,
                               sidecar_path,
                               NULL,
                               NULL);
        }
        done++;
    }

    progress_end(progress);
    remember_undo_entry(ctx, undo);
    dopen_lister_refresh(source);
    dopen_lister_refresh(target);

    if (error != NULL) {
        g_autofree char *message = g_strdup_printf(
            "Moved %u item(s) before Trash stopped.\n\n%s\n\n"
            "Directory Open did not fall back to permanent deletion.",
            done,
            error->message);
        alert(ctx, "Could not move everything to Trash", message);
        return FALSE;
    }

    {
        g_autofree char *message = g_strdup_printf(
            "Moved %u Workbench object(s) to Trash.",
            done);
        dopen_lister_set_status(source, message);
    }
    return TRUE;
}

typedef struct {
    DOpenOperationContext *ctx;
    GtkWindow *window;
    GPtrArray *selected;
} CloudDeleteData;

static void
cloud_delete_data_free(CloudDeleteData *data)
{
    if (data == NULL)
        return;
    g_clear_pointer(&data->selected, g_ptr_array_unref);
    g_clear_object(&data->window);
    g_free(data);
}

static void
on_cloud_delete_response(GObject *source_object,
                         GAsyncResult *result,
                         gpointer user_data)
{
    CloudDeleteData *data = user_data;
    g_autoptr(GError) error = NULL;
    guint done = 0;
    int response = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source_object),
                                                   result,
                                                   &error);

    if (error != NULL || response != 1) {
        cloud_delete_data_free(data);
        return;
    }

    for (guint i = 0; i < data->selected->len; i++) {
        GFile *file = g_ptr_array_index(data->selected, i);
        g_autoptr(GFile) sidecar = uaem_sidecar_for(file);

        if (!delete_tree_file(file, &error))
            break;
        if (sidecar != NULL && g_file_query_exists(sidecar, NULL) &&
            !delete_tree_file(sidecar, &error))
            break;
        done++;
    }

    dopen_lister_refresh(data->ctx->source);
    dopen_lister_refresh(data->ctx->destination);
    if (error != NULL) {
        g_autofree char *message = g_strdup_printf(
            "Deleted %u cloud item(s) before the operation stopped.\n\n%s",
            done,
            error->message);
        alert(data->ctx, "Cloud delete failed", message);
    } else {
        g_autofree char *message = g_strdup_printf(
            "Deleted %u cloud item(s). Cloud deletion is not added to Undo.",
            done);
        status(data->ctx, message);
    }
    cloud_delete_data_free(data);
}

static void
confirm_cloud_delete(DOpenOperationContext *ctx, GPtrArray *selected)
{
    GtkAlertDialog *dialog = gtk_alert_dialog_new("Delete the selected cloud items?");
    const char *buttons[] = {"Cancel", "Delete", NULL};
    CloudDeleteData *data = g_new0(CloudDeleteData, 1);

    data->ctx = ctx;
    data->window = g_object_ref(ctx->window);
    data->selected = g_ptr_array_ref(selected);
    gtk_alert_dialog_set_detail(
        dialog,
        "Cloud storage cannot use Directory Open's local Trash or Undo. "
        "The provider may use its own recycle bin, but deletion can be permanent.");
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_choose(dialog,
                            ctx->window,
                            NULL,
                            on_cloud_delete_response,
                            data);
    g_object_unref(dialog);
}

typedef struct {
    DOpenOperationContext *ctx;
    DOpenLister *source;
    GPtrArray *files;
    GtkWidget *skip;
} TrashConfirmation;
static gboolean confirm_local_trash = TRUE;

static void
local_trash_response(GtkDialog *dialog, int response, gpointer user_data)
{
    TrashConfirmation *data = user_data;
    if (response == GTK_RESPONSE_OK) {
        confirm_local_trash = !gtk_check_button_get_active(GTK_CHECK_BUTTON(data->skip));
        if (!dopen_lister_is_read_only(data->source))
            transfer_files_to_trash(data->ctx, data->source,
                data->source == data->ctx->source ? data->ctx->destination : data->ctx->source,
                data->files);
    }
    gtk_window_destroy(GTK_WINDOW(dialog));
    g_ptr_array_unref(data->files);
    g_free(data);
}

static void
do_trash(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);

    if (!ensure_active_writable(ctx, "Trash")) {
        return;
    }
    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more items first.");
        return;
    }
    if (dopen_lister_is_cloud(ctx->active)) {
        confirm_cloud_delete(ctx, selected);
        return;
    }

    if (confirm_local_trash) {
        GtkWidget *dialog = gtk_dialog_new_with_buttons("Move to recoverable Trash?", ctx->window,
            GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
            "Cancel", GTK_RESPONSE_CANCEL, "Move to Trash", GTK_RESPONSE_OK, NULL);
        g_autofree char *detail = g_strdup_printf("Move %u selected item(s) from %s to Trash?", selected->len,
            dopen_lister_get_title(ctx->active));
        GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
        gtk_box_append(GTK_BOX(area), gtk_label_new(detail));
        TrashConfirmation *data = g_new0(TrashConfirmation, 1);
        data->ctx = ctx; data->source = ctx->active; data->files = g_ptr_array_ref(selected);
        data->skip = gtk_check_button_new_with_label("Do not ask again during this session");
        gtk_box_append(GTK_BOX(area), data->skip);
        gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
        g_signal_connect(dialog, "response", G_CALLBACK(local_trash_response), data);
        gtk_window_present(GTK_WINDOW(dialog));
        return;
    }
    transfer_files_to_trash(ctx,
                            ctx->active,
                            other_lister(ctx),
                            selected);
}

static gboolean
signature_still_matches(GFile *file,
                        const char *expected,
                        GError **error)
{
    g_autofree char *actual = NULL;

    if (!g_file_query_exists(file, NULL))
        return TRUE;
    if (expected == NULL) {
        g_autofree char *path = g_file_get_parse_name(file);
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_FAILED,
                    "Cannot safely undo '%s' because its verification signature is unavailable.",
                    path != NULL ? path : "an item");
        return FALSE;
    }
    actual = file_signature(file, error);
    if (actual == NULL)
        return FALSE;
    if (g_strcmp0(actual, expected) != 0) {
        g_autofree char *path = g_file_get_parse_name(file);
        g_set_error(error,
                    G_IO_ERROR,
                    G_IO_ERROR_BUSY,
                    "Cannot safely undo because '%s' has changed since the operation.",
                    path != NULL ? path : "an item");
        return FALSE;
    }
    return TRUE;
}

/* GVFS is not always present (e.g. a minimal elementary session). Only
 * restore a uniquely identified central Trash item; never guess between
 * duplicate deletion records or overwrite an occupied original. */
static gboolean undo_central_trash(GFile *original,const char *path,GError **error)
{
    g_autofree char *files=g_build_filename(g_get_user_data_dir(),"Trash","files",NULL);
    g_autofree char *info=g_build_filename(g_get_user_data_dir(),"Trash","info",NULL);
    g_autoptr(GDir) dir=g_dir_open(info,0,error);
    if(!dir)return FALSE;
    g_autoptr(GFile) candidate=NULL, record=NULL;
    const char *name;
    while((name=g_dir_read_name(dir))){
        if(!g_str_has_suffix(name,".trashinfo") || strlen(name)<=10)continue;
        g_autofree char *metadata=g_build_filename(info,name,NULL);
        struct stat st;
        if(lstat(metadata,&st)!=0 || !S_ISREG(st.st_mode) || st.st_size>65536)continue;
        g_autoptr(GKeyFile) key=g_key_file_new();
        if(!g_key_file_load_from_file(key,metadata,G_KEY_FILE_NONE,NULL))continue;
        g_autofree char *escaped=g_key_file_get_string(key,"Trash Info","Path",NULL);
        g_autofree char *decoded=escaped?g_uri_unescape_string(escaped,NULL):NULL;
        if(g_strcmp0(decoded,path)!=0)continue;
        g_autofree char *base=g_strndup(name,strlen(name)-10);
        g_autofree char *payload=g_build_filename(files,base,NULL);
        if(lstat(payload,&st)!=0)continue;
        if(candidate){g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_EXISTS,
            "Multiple Trash records match. Restore the intended item manually from Linux Trash.");return FALSE;}
        candidate=g_file_new_for_path(payload);record=g_file_new_for_path(metadata);
    }
    if(!candidate){g_set_error(error,G_IO_ERROR,G_IO_ERROR_NOT_FOUND,
        "No unique recoverable item in %s. Open Linux Trash to restore it manually.",files);return FALSE;}
    gboolean preserve=FALSE;
    if(!move_tree_to(candidate,original,&preserve,error))return FALSE;
    if(!g_file_delete(record,NULL,error)){
        if(error && *error)g_prefix_error(error,"Original restored; could not remove Trash metadata: ");
        return FALSE;
    }
    return TRUE;
}

static gboolean
undo_action_execute(UndoAction *action, GError **error)
{
    g_autoptr(GFile) file = g_file_new_for_path(action->path);

    if (!operation_check_file(file,error))return FALSE;
    switch (action->type) {
    case UNDO_RESTORE_TRASH: {
        g_autoptr(GFile) trashed = NULL;
        gboolean preserve_destination = FALSE;
        if (g_file_query_exists(file, NULL)) {
            g_set_error(error,
                        G_IO_ERROR,
                        G_IO_ERROR_EXISTS,
                        "Cannot restore '%s' because its original location is occupied.",
                        action->path);
            return FALSE;
        }
        g_autoptr(GError) lookup_error=NULL;
        trashed = find_trashed_file_for_original_path(action->path, &lookup_error);
        if (!trashed) return undo_central_trash(file,action->path,error);
        return move_tree_to(trashed,
                            file,
                            &preserve_destination,
                            error);
    }
    case UNDO_MOVE_BACK: {
        g_autoptr(GFile) original = g_file_new_for_path(action->other_path);
        gboolean destination_must_be_preserved = FALSE;
        if (!g_file_query_exists(file, NULL)) {
            g_set_error(error,
                        G_IO_ERROR,
                        G_IO_ERROR_NOT_FOUND,
                        "Cannot undo because '%s' no longer exists.",
                        action->path);
            return FALSE;
        }
        if (g_file_query_exists(original, NULL)) {
            g_set_error(error,
                        G_IO_ERROR,
                        G_IO_ERROR_EXISTS,
                        "Cannot undo because '%s' is already occupied.",
                        action->other_path);
            return FALSE;
        }
        return move_tree_to(file,
                            original,
                            &destination_must_be_preserved,
                            error);
    }
    case UNDO_REMOVE_EMPTY_DIR:
        if (!operation_check_file(file,error)) return FALSE;
        if (!g_file_query_exists(file,NULL)) return TRUE;
        /* Non-empty means user data was added or a previous undo failed. */
        return g_file_delete(file,NULL,error);
    case UNDO_DELETE_CREATED:
        if (!g_file_query_exists(file, NULL))
            return TRUE;
        if (!signature_still_matches(file, action->signature, error))
            return FALSE;
        return delete_tree_file(file, error);
    case UNDO_RESTORE_BACKUP: {
        g_autoptr(GFile) backup = g_file_new_for_path(action->other_path);
        if (!g_file_query_exists(backup, NULL)) {
            g_set_error(error,
                        G_IO_ERROR,
                        G_IO_ERROR_NOT_FOUND,
                        "The undo backup for '%s' is missing.",
                        action->path);
            return FALSE;
        }
        if (g_file_query_exists(file, NULL)) {
            if (!signature_still_matches(file, action->signature, error))
                return FALSE;
            if (!delete_tree_file(file, error))
                return FALSE;
        }
        if (!copy_tree_to(backup, file, G_FILE_COPY_NONE, error))
            return FALSE;
        return delete_tree_file(backup, error);
    }
    }
    return FALSE;
}

static void
do_undo(DOpenOperationContext *ctx)
{
    UndoEntry *entry;
    g_autoptr(GError) error = NULL;
    guint completed = 0;
    g_autofree char *label = NULL;

    if (ctx->undo_history == NULL || g_queue_is_empty(ctx->undo_history)) {
        status(ctx, "Nothing to undo.");
        return;
    }

    entry = g_queue_peek_tail(ctx->undo_history);
    label = g_strdup(entry->label);
    for (gint i = (gint)entry->actions->len - 1; i >= 0; i--) {
        UndoAction *action = g_ptr_array_index(entry->actions, (guint)i);
        if (!undo_action_execute(action, &error)) {
            for (guint j = 0; j < entry->actions->len; j++) {
                UndoAction *remaining = g_ptr_array_index(entry->actions, j);
                if (remaining->type == UNDO_RESTORE_BACKUP) {
                    remaining->preserve_backup = TRUE;
                    if (error != NULL)
                        g_prefix_error(&error, "Undo backup retained at %s. ",
                                       remaining->other_path);
                }
            }
            retain_transfer_backups(ctx, &error);
            break;
        }
        g_ptr_array_remove_index(entry->actions, (guint)i);
        completed++;
    }

    if (entry->actions->len == 0) {
        g_queue_pop_tail(ctx->undo_history);
        undo_entry_free(entry);
    }

    dopen_lister_refresh(ctx->source);
    dopen_lister_refresh(ctx->destination);

    if (error != NULL) {
        g_autofree char *message = g_strdup_printf(
            "Undid %u part(s) before stopping.\n\n%s",
            completed,
            error->message);
        alert(ctx, "Could not finish Undo", message);
    } else {
        g_autofree char *message = g_strdup_printf(
            "Undo %s complete.",
            label != NULL ? label : "operation");
        status(ctx, message);
    }
}


static void
do_restore(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GError) error = NULL;
    guint done = 0;

    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more items in Trash first.");
        return;
    }

    for (guint i = 0; i < selected->len; i++) {
        GFile *source = g_ptr_array_index(selected, i);
        g_autoptr(GFileInfo) info = g_file_query_info(
            source,
            G_FILE_ATTRIBUTE_TRASH_ORIG_PATH,
            G_FILE_QUERY_INFO_NONE,
            NULL,
            &error);
        const char *original_path;
        g_autoptr(GFile) target = NULL;
        gboolean preserve_destination = FALSE;

        if (info == NULL)
            break;

        original_path = g_file_info_get_attribute_byte_string(
            info,
            G_FILE_ATTRIBUTE_TRASH_ORIG_PATH);
        if (original_path == NULL || *original_path == '\0') {
            g_set_error_literal(&error,
                                G_IO_ERROR,
                                G_IO_ERROR_NOT_SUPPORTED,
                                "The selected item does not contain its original path.");
            break;
        }

        target = g_file_new_for_path(original_path);
        if (!move_tree_to(source,
                          target,
                          &preserve_destination,
                          &error)) {
            break;
        }
        done++;
    }

    dopen_lister_refresh(ctx->active);
    dopen_lister_refresh(other_lister(ctx));

    if (error != NULL) {
        g_autofree char *message = g_strdup_printf(
            "Restored %u item(s) before Restore stopped.\n\n%s",
            done,
            error->message);
        alert(ctx, "Restore stopped", message);
    } else {
        g_autofree char *message = g_strdup_printf(
            "Restored %u item(s) to their original locations.",
            done);
        status(ctx, message);
    }
}

static void
do_duplicate(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GError) error = NULL;
    UndoEntry *undo = undo_entry_new("Duplicate");
    guint done = 0;

    if (!ensure_active_writable(ctx, "Duplicate")) {
        undo_entry_free(undo);
        return;
    }
    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more items to duplicate.");
        undo_entry_free(undo);
        return;
    }

    for (guint i = 0; i < selected->len; i++) {
        GFile *source = g_ptr_array_index(selected, i);
        gboolean is_directory =
            g_file_query_file_type(source,
                                   G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                   NULL) == G_FILE_TYPE_DIRECTORY;
        g_autoptr(GFile) target = unique_target_for(source, is_directory);
        ConflictState conflicts = {0};
        TransferResult result;

        if (target == NULL) {
            g_set_error_literal(&error,
                                G_IO_ERROR,
                                G_IO_ERROR_EXISTS,
                                "Could not choose a free duplicate name.");
            break;
        }
        result = transfer_one_to_target(ctx,
                                        source,
                                        target,
                                        FALSE,
                                        FALSE,
                                        "Duplicate conflict",
                                        &conflicts,
                                        undo,
                                        &error);
        if (result == TRANSFER_DONE)
            done++;
        else if (result == TRANSFER_FAILED)
            break;
    }

    remember_undo_entry(ctx, undo);
    dopen_lister_refresh(ctx->active);

    if (error != NULL) {
        g_autofree char *message = g_strdup_printf(
            "Duplicated %u item(s) before the operation stopped.\n\n%s",
            done,
            error->message);
        alert(ctx, "Duplicate stopped", message);
    } else {
        g_autofree char *message = g_strdup_printf(
            "Duplicated %u item(s).",
            done);
        status(ctx, message);
    }
}

static void
do_link(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GFile) destination = dopen_lister_get_current_dir(other_lister(ctx));
    g_autoptr(GError) error = NULL;
    ConflictState conflicts = {0};
    UndoEntry *undo = undo_entry_new("Link");
    guint done = 0;
    gboolean cancelled = FALSE;

    if (!ensure_other_writable(ctx, "Link")) {
        undo_entry_free(undo);
        return;
    }
    if (selected == NULL || selected->len == 0 || destination == NULL) {
        status(ctx, "Select items and open a destination drawer.");
        undo_entry_free(undo);
        return;
    }

    for (guint i = 0; i < selected->len; i++) {
        GFile *source = g_ptr_array_index(selected, i);
        g_autofree char *source_path = g_file_get_path(source);
        g_autofree char *name = g_file_get_basename(source);
        g_autoptr(GFile) target = name != NULL
            ? g_file_get_child(destination, name)
            : NULL;
        g_autofree char *temporary_root = NULL;
        g_autoptr(GFile) temporary = NULL;
        TransferResult result;

        if (source_path == NULL || target == NULL) {
            g_set_error_literal(&error,
                                G_IO_ERROR,
                                G_IO_ERROR_NOT_SUPPORTED,
                                "Links require local files with valid names.");
            break;
        }
        temporary_root = g_dir_make_tmp("dopen-link-XXXXXX", &error);
        if (temporary_root == NULL)
            break;
        {
            g_autofree char *temporary_path = g_build_filename(temporary_root,
                                                               "link",
                                                               NULL);
            temporary = g_file_new_for_path(temporary_path);
        }
        if (!g_file_make_symbolic_link(temporary,
                                       source_path,
                                       NULL,
                                       &error)) {
            g_autoptr(GFile) root = g_file_new_for_path(temporary_root);
            delete_tree_file(root, NULL);
            break;
        }

        result = transfer_one_to_target(ctx,
                                        temporary,
                                        target,
                                        TRUE,
                                        FALSE,
                                        "Link conflict",
                                        &conflicts,
                                        undo,
                                        &error);
        {
            g_autoptr(GFile) root = g_file_new_for_path(temporary_root);
            delete_tree_file(root, NULL);
        }
        if (result == TRANSFER_DONE)
            done++;
        else if (result == TRANSFER_CANCELLED) {
            cancelled = TRUE;
            break;
        } else if (result == TRANSFER_FAILED) {
            break;
        }
    }

    remember_undo_entry(ctx, undo);
    dopen_lister_refresh(other_lister(ctx));

    if (error != NULL)
        alert(ctx, "Link failed", error->message);
    else {
        g_autofree char *message = g_strdup_printf(
            "Link %s: %u symbolic link(s).",
            cancelled ? "cancelled after" : "complete",
            done);
        status(ctx, message);
    }
}

typedef struct {
    DOpenOperationContext *ctx;
    GtkWidget *entry;
    char *path;
} AssignDialogData;

static void
assign_dialog_response(GtkDialog *dialog, int response, gpointer user_data)
{
    AssignDialogData *data = user_data;

    if (response == GTK_RESPONSE_OK) {
        const char *name = gtk_editable_get_text(GTK_EDITABLE(data->entry));
        g_autoptr(GError) error = NULL;

        if (!ami_drives_add_assign(data->ctx->drives,
                                   name,
                                   data->path,
                                   &error)) {
            alert(data->ctx,
                  "Could not create assign",
                  error != NULL ? error->message : "Invalid assign.");
        } else {
            g_autofree char *message = g_strdup_printf(
                "%s: now points to %s",
                name,
                data->path);
            status(data->ctx, message);
        }
    }

    gtk_window_destroy(GTK_WINDOW(dialog));
    g_free(data->path);
    g_free(data);
}

static void
do_assign(DOpenOperationContext *ctx)
{
    g_autoptr(GFile) directory = NULL;
    g_autofree char *path = NULL;
    g_autofree char *basename = NULL;
    GtkWidget *dialog;
    GtkWidget *area;
    GtkWidget *label;
    GtkWidget *entry;
    AssignDialogData *data;

    if (!ensure_active_writable(ctx, "Assign"))
        return;

    directory = dopen_lister_get_current_dir(ctx->active);
    path = directory != NULL ? g_file_get_path(directory) : NULL;
    if (path == NULL) {
        status(ctx, "Assign requires a local directory.");
        return;
    }

    basename = g_strcmp0(path, G_DIR_SEPARATOR_S) == 0
        ? g_strdup("Root")
        : g_path_get_basename(path);
    dialog = gtk_dialog_new_with_buttons("Create named location",
                                         ctx->window,
                                         GTK_DIALOG_MODAL |
                                             GTK_DIALOG_DESTROY_WITH_PARENT,
                                         "Cancel",
                                         GTK_RESPONSE_CANCEL,
                                         "Assign",
                                         GTK_RESPONSE_OK,
                                         NULL);
    area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_widget_set_margin_start(area, 14);
    gtk_widget_set_margin_end(area, 14);
    gtk_widget_set_margin_top(area, 12);
    gtk_widget_set_margin_bottom(area, 12);
    gtk_box_set_spacing(GTK_BOX(area), 8);

    label = gtk_label_new("Name this location. You can then type NAME:Path in either lister.");
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_box_append(GTK_BOX(area), label);

    entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(entry), basename != NULL ? basename : "Work");
    gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
    gtk_box_append(GTK_BOX(area), entry);

    label = gtk_label_new(path);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_widget_add_css_class(label, "dim-label");
    gtk_box_append(GTK_BOX(area), label);

    data = g_new0(AssignDialogData, 1);
    data->ctx = ctx;
    data->entry = entry;
    data->path = g_strdup(path);
    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(assign_dialog_response),
                     data);
    gtk_window_present(GTK_WINDOW(dialog));
}

typedef struct {
    DOpenOperationContext *ctx;
    GtkWidget *text_view;
    char *info_path;
    char *helper;
} TooltypesDialogData;

static void
tooltypes_dialog_response(GtkDialog *dialog, int response, gpointer user_data)
{
    TooltypesDialogData *data = user_data;

    if (response == GTK_RESPONSE_OK) {
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(data->text_view));
        GtkTextIter start;
        GtkTextIter end;
        g_autofree char *text = NULL;
        g_autofree char *temp_path = NULL;
        g_autoptr(GError) error = NULL;
        gint descriptor;

        gtk_text_buffer_get_bounds(buffer, &start, &end);
        text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
        descriptor = g_file_open_tmp("dopen-tooltypes-XXXXXX", &temp_path, &error);
        if (descriptor >= 0)
            close(descriptor);

        if (descriptor < 0 ||
            !g_file_set_contents(temp_path, text, -1, &error)) {
            alert(data->ctx,
                  "Could not save ToolTypes",
                  error != NULL ? error->message : "Could not create temporary file.");
        } else {
            char *argv[] = {
                data->helper,
                "apply",
                data->info_path,
                temp_path,
                NULL
            };
            if (run_sync(data->ctx,
                         NULL,
                         argv,
                         "Could not save ToolTypes",
                         NULL)) {
                status(data->ctx,
                       "ToolTypes saved. The previous .info is beside it as .dopen-backup.");
                dopen_lister_refresh(data->ctx->active);
            }
        }
        if (temp_path != NULL)
            g_remove(temp_path);
    }

    gtk_window_destroy(GTK_WINDOW(dialog));
    g_free(data->info_path);
    g_free(data->helper);
    g_free(data);
}

static void
show_tooltypes_for_file(DOpenOperationContext *ctx, GFile *selected_file)
{
    g_autoptr(GFile) info = NULL;
    g_autofree char *info_path = NULL;
    g_autofree char *helper = NULL;
    g_autofree char *contents = NULL;
    GtkWidget *dialog;
    GtkWidget *area;
    GtkWidget *label;
    GtkWidget *scroller;
    GtkWidget *text_view;
    GtkTextBuffer *buffer;
    TooltypesDialogData *data;

    if (!ensure_active_writable(ctx, "ToolTypes"))
        return;
    if (!G_IS_FILE(selected_file)) {
        status(ctx, "Select an Amiga .info file or an object with one.");
        return;
    }

    info = dopen_info_companion_for(selected_file);
    if (info == NULL) {
        status(ctx, "That item has no Amiga .info file.");
        return;
    }

    info_path = g_file_get_path(info);
    helper = dopen_find_icon_helper();
    if (info_path == NULL || helper == NULL) {
        status(ctx, "The ToolTypes helper could not be found.");
        return;
    }

    {
        char *argv[] = { helper, "dump", info_path, NULL };
        if (!run_sync(ctx,
                      NULL,
                      argv,
                      "Could not read ToolTypes",
                      &contents)) {
            return;
        }
    }

    dialog = gtk_dialog_new_with_buttons("Amiga Icon Information",
                                         ctx->window,
                                         GTK_DIALOG_MODAL |
                                             GTK_DIALOG_DESTROY_WITH_PARENT,
                                         "Cancel",
                                         GTK_RESPONSE_CANCEL,
                                         "Save",
                                         GTK_RESPONSE_OK,
                                         NULL);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 690, 540);
    area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_widget_set_margin_start(area, 12);
    gtk_widget_set_margin_end(area, 12);
    gtk_widget_set_margin_top(area, 10);
    gtk_widget_set_margin_bottom(area, 10);
    gtk_box_set_spacing(GTK_BOX(area), 7);

    label = gtk_label_new("DefaultTool, StackSize and ToolTypes are stored in the real Amiga .info file.");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_box_append(GTK_BOX(area), label);

    text_view = gtk_text_view_new();
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(text_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text_view), GTK_WRAP_NONE);
    buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view));
    gtk_text_buffer_set_text(buffer, contents != NULL ? contents : "", -1);

    scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), text_view);
    gtk_widget_set_hexpand(scroller, TRUE);
    gtk_widget_set_vexpand(scroller, TRUE);
    gtk_box_append(GTK_BOX(area), scroller);

    data = g_new0(TooltypesDialogData, 1);
    data->ctx = ctx;
    data->text_view = text_view;
    data->info_path = g_strdup(info_path);
    data->helper = g_strdup(helper);
    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(tooltypes_dialog_response),
                     data);
    gtk_window_present(GTK_WINDOW(dialog));
}

static void
do_tooltypes(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);

    if (selected == NULL || selected->len != 1) {
        status(ctx, "Select exactly one Amiga .info file or associated object.");
        return;
    }

    show_tooltypes_for_file(ctx, g_ptr_array_index(selected, 0));
}

gboolean
dopen_operation_handle_activated_file(DOpenOperationContext *ctx, GFile *file)
{
    g_return_val_if_fail(ctx != NULL, FALSE);
    g_return_val_if_fail(G_IS_FILE(file), FALSE);

    if (!file_name_is_info(file))
        return FALSE;

    show_tooltypes_for_file(ctx, file);
    return TRUE;
}

static const char amiga_protection_letters[] = "hsparwed";

typedef struct {
    DOpenOperationContext *ctx;
    GPtrArray *selected;
    GtkWidget *checks[8];
} ProtectDialogData;

static char *
metadata_timestamp_for(GFile *file)
{
    g_autoptr(GFileInfo) info = NULL;
    g_autoptr(GDateTime) date_time = NULL;
    g_autofree char *base = NULL;
    guint64 seconds;
    guint32 microseconds;
    gint64 now = g_get_real_time();

    info = g_file_query_info(file,
                             G_FILE_ATTRIBUTE_TIME_MODIFIED ","
                             G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
                             G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                             NULL,
                             NULL);
    seconds = info != NULL
        ? g_file_info_get_attribute_uint64(info,
                                           G_FILE_ATTRIBUTE_TIME_MODIFIED)
        : (guint64)(now / G_USEC_PER_SEC);
    microseconds = info != NULL
        ? g_file_info_get_attribute_uint32(info,
                                           G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC)
        : (guint32)(now % G_USEC_PER_SEC);
    date_time = g_date_time_new_from_unix_utc((gint64)seconds);
    if (date_time == NULL)
        return g_strdup("1978-01-01 00:00:00.00");
    base = g_date_time_format(date_time, "%Y-%m-%d %H:%M:%S");
    return g_strdup_printf("%s.%02u", base, microseconds / 10000);
}

/* Native metadata is never replaced by host sidecars on a managed image. */
static gboolean
native_amiga_metadata(GFile *file)
{
    g_autofree char *path = g_file_get_path(file);
    char byte;
    return dopen_pfs3_is_managed_path(file) ||
        (path != NULL && lgetxattr(path, "user.amiga.protection", &byte, 1) >= 0);
}

static void
read_amiga_protection(GFile *file,
                      gboolean flags[8],
                      char **timestamp_out,
                      char **comment_out)
{
    g_autoptr(GFile) sidecar = uaem_sidecar_for(file);
    g_autofree char *path = g_file_get_path(file);
    g_autofree char *sidecar_path = sidecar != NULL
        ? g_file_get_path(sidecar)
        : NULL;
    g_autofree char *contents = NULL;
    gsize length = 0;
    struct stat st;

    if (native_amiga_metadata(file)) {
        unsigned char bits = 0;
        char comment[4097];
        ssize_t length;
        if (path != NULL && lgetxattr(path, "user.amiga.protection", &bits, 1) == 1) {
            for (guint i = 0; i < 8; i++)
                flags[i] = i < 4 ? (bits & (1u << (7 - i))) != 0
                                 : (bits & (1u << (7 - i))) == 0;
        } else {
            memset(flags, 0, sizeof(gboolean) * 8);
        }
        length = path != NULL ? lgetxattr(path, "user.amiga.comment", comment, sizeof(comment) - 1) : -1;
        *comment_out = length >= 0 ? g_strndup(comment, length) : g_strdup("");
        *timestamp_out = metadata_timestamp_for(file);
        return;
    }

    memset(flags, 0, sizeof(gboolean) * 8);
    flags[4] = TRUE;
    flags[5] = TRUE;
    flags[6] = TRUE;
    flags[7] = TRUE;

    if (path != NULL && g_stat(path, &st) == 0 && !S_ISDIR(st.st_mode)) {
        flags[4] = (st.st_mode & S_IRUSR) != 0;
        flags[5] = (st.st_mode & S_IWUSR) != 0;
        flags[6] = (st.st_mode & S_IXUSR) != 0;
    }

    if (sidecar_path != NULL &&
        g_file_get_contents(sidecar_path, &contents, &length, NULL) &&
        length >= 8) {
        for (guint i = 0; i < 8; i++)
            flags[i] = g_ascii_tolower(contents[i]) == amiga_protection_letters[i];

        if (length >= 31 && contents[8] == ' ')
            *timestamp_out = g_strndup(contents + 9, 22);
        if (length > 32 && contents[31] == ' ') {
            g_autofree char *comment = g_strdup(contents + 32);
            g_strchomp(comment);
            *comment_out = g_steal_pointer(&comment);
        }
    }

    if (*timestamp_out == NULL)
        *timestamp_out = metadata_timestamp_for(file);
    if (*comment_out == NULL)
        *comment_out = g_strdup("");
}

static gboolean
directory_uses_binary_fsdb(GFile *file)
{
    g_autoptr(GFile) parent = g_file_get_parent(file);
    g_autoptr(GFile) database = parent != NULL
        ? g_file_get_child(parent, "_UAEFSDB.___")
        : NULL;
    return database != NULL && g_file_query_exists(database, NULL);
}

static gboolean
write_amiga_protection(GFile *file,
                       const gboolean flags[8],
                       GError **error)
{
    g_autoptr(GFile) sidecar = uaem_sidecar_for(file);
    g_autofree char *path = g_file_get_path(file);
    g_autofree char *sidecar_path = sidecar != NULL
        ? g_file_get_path(sidecar)
        : NULL;
    g_autofree char *old_sidecar = NULL;
    g_autofree char *timestamp = NULL;
    g_autofree char *comment = NULL;
    g_autofree char *line = NULL;
    char protection[9];
    gsize old_length = 0;
    gboolean had_sidecar;
    struct stat st;
    mode_t old_mode = 0;
    gboolean change_unix_mode = FALSE;
    GFileType file_type;

    if(!operation_check_file(file,error))return FALSE;
    if (native_amiga_metadata(file)) {
        unsigned char bits = 0;
        for (guint i = 0; i < 8; i++)
            if (i < 4 ? flags[i] : !flags[i]) bits |= 1u << (7 - i);
        if (path != NULL && lsetxattr(path, "user.amiga.protection", &bits, 1, 0) == 0)
            return TRUE;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno),
                    "Could not write native Amiga protection: %s", g_strerror(errno));
        return FALSE;
    }

    if (path == NULL || sidecar_path == NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_SUPPORTED,
                            "Protect requires a local host-directory file.");
        return FALSE;
    }
    if (directory_uses_binary_fsdb(file)) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_SUPPORTED,
                            "This drawer contains _UAEFSDB.___. Its binary metadata takes priority over .uaem files, so Directory Open will not risk writing conflicting protection data.");
        return FALSE;
    }

    had_sidecar = g_file_get_contents(sidecar_path,
                                      &old_sidecar,
                                      &old_length,
                                      NULL);
    read_amiga_protection(file, (gboolean[8]){0}, &timestamp, &comment);
    for (guint i = 0; i < 8; i++)
        protection[i] = flags[i] ? amiga_protection_letters[i] : '-';
    protection[8] = '\0';
    line = comment != NULL && *comment != '\0'
        ? g_strdup_printf("%s %s %s\n", protection, timestamp, comment)
        : g_strdup_printf("%s %s\n", protection, timestamp);

    file_type = g_file_query_file_type(file,
                                       G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                       NULL);
    if (file_type == G_FILE_TYPE_REGULAR && g_stat(path, &st) == 0) {
        old_mode = st.st_mode;
        change_unix_mode = TRUE;
    }

    if (!g_file_set_contents(sidecar_path, line, -1, error))
        return FALSE;

    if (change_unix_mode) {
        mode_t mode = old_mode;
        mode = flags[4] ? (mode | S_IRUSR) : (mode & ~S_IRUSR);
        mode = flags[5] ? (mode | S_IWUSR) : (mode & ~S_IWUSR);
        mode = flags[6] ? (mode | S_IXUSR) : (mode & ~S_IXUSR);
        if (g_chmod(path, mode) != 0) {
            int saved_errno = errno;
            if (had_sidecar)
                g_file_set_contents(sidecar_path,
                                    old_sidecar,
                                    (gssize)old_length,
                                    NULL);
            else
                g_remove(sidecar_path);
            g_set_error(error,
                        G_IO_ERROR,
                        g_io_error_from_errno(saved_errno),
                        "Could not apply Linux read/write/execute permissions: %s",
                        g_strerror(saved_errno));
            return FALSE;
        }
    }
    return TRUE;
}

static gboolean
protect_flags_are_valid(ProtectDialogData *data,
                        gboolean flags[8],
                        char **message_out)
{
    gboolean has_directory = FALSE;

    for (guint i = 0; i < 8; i++)
        flags[i] = gtk_check_button_get_active(
            GTK_CHECK_BUTTON(data->checks[i]));

    if (flags[1] && !flags[4]) {
        *message_out = g_strdup("The Amiga Script bit requires Read.");
        return FALSE;
    }
    if (flags[6] && !flags[4]) {
        *message_out = g_strdup("The Amiga Execute bit requires Read.");
        return FALSE;
    }
    if (flags[2] && (flags[1] || !flags[4] || !flags[6])) {
        *message_out = g_strdup("Pure requires Read and Execute, and cannot be combined with Script.");
        return FALSE;
    }
    if (flags[0] && (flags[1] || !flags[2] || !flags[4] || !flags[6])) {
        *message_out = g_strdup("Held requires Pure, Read and Execute, and cannot be combined with Script.");
        return FALSE;
    }

    for (guint i = 0; i < data->selected->len; i++) {
        GFile *file = g_ptr_array_index(data->selected, i);
        if (g_file_query_file_type(file,
                                   G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                   NULL) == G_FILE_TYPE_DIRECTORY) {
            has_directory = TRUE;
            break;
        }
    }
    if (has_directory && (flags[0] || flags[1] || flags[2])) {
        *message_out = g_strdup("Held, Script and Pure cannot be applied to drawers.");
        return FALSE;
    }
    return TRUE;
}

static void
protect_dialog_response(GtkDialog *dialog,
                        int response,
                        gpointer user_data)
{
    ProtectDialogData *data = user_data;

    if (response == GTK_RESPONSE_OK) {
        gboolean flags[8];
        g_autofree char *validation = NULL;
        g_autoptr(GError) error = NULL;
        guint done = 0;

        if (!protect_flags_are_valid(data, flags, &validation)) {
            alert(data->ctx, "Invalid Amiga protection bits", validation);
            return;
        }

        for (guint i = 0; i < data->selected->len; i++) {
            GFile *file = g_ptr_array_index(data->selected, i);
            g_autofree char *path = g_file_get_path(file);
            if (path == NULL) {
                alert(data->ctx,
                      "Protect requires local files",
                      "One of the selected items is not on a local host-directory volume.");
                return;
            }
            if (directory_uses_binary_fsdb(file)) {
                alert(data->ctx,
                      "Binary UAE metadata detected",
                      "A selected item's drawer contains _UAEFSDB.___. That binary database takes priority over .uaem sidecars, so no protection bits were changed.");
                return;
            }
        }

        for (guint i = 0; i < data->selected->len; i++) {
            if (!write_amiga_protection(g_ptr_array_index(data->selected, i),
                                        flags,
                                        &error))
                break;
            done++;
        }

        dopen_lister_refresh(data->ctx->source);
        dopen_lister_refresh(data->ctx->destination);
        if (error != NULL) {
            g_autofree char *message = g_strdup_printf(
                "Protected %u item(s) before stopping.\n\n%s",
                done,
                error->message);
            alert(data->ctx, "Protect could not finish", message);
            return;
        }
        {
            g_autofree char *message = g_strdup_printf(
                "Updated Amiga protection bits for %u item(s).",
                done);
            status(data->ctx, message);
        }
    }

    gtk_window_destroy(GTK_WINDOW(dialog));
    g_ptr_array_unref(data->selected);
    g_free(data);
}

static void
do_protect(DOpenOperationContext *ctx)
{
    static const char *labels[8] = {
        "H  Held", "S  Script", "P  Pure", "A  Archived",
        "R  Read", "W  Write", "E  Execute", "D  Delete"
    };
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    gboolean flags[8];
    g_autofree char *timestamp = NULL;
    g_autofree char *comment = NULL;
    GtkWidget *dialog;
    GtkWidget *area;
    GtkWidget *box;
    GtkWidget *intro;
    GtkWidget *grid;
    GtkWidget *note;
    ProtectDialogData *data;

    if (!ensure_active_writable(ctx, "Protect"))
        return;
    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more files or drawers to protect.");
        return;
    }

    g_autoptr(GError) filter_error=NULL;
    g_autoptr(GPtrArray) work=filtered_workset(selected,dopen_lister_get_operation_filter(ctx->active),&filter_error);
    if(!work || !work->len){status(ctx,filter_error?filter_error->message:"No items match the operation filter.");return;}
    g_ptr_array_unref(g_steal_pointer(&selected));selected=g_steal_pointer(&work);
    read_amiga_protection(g_ptr_array_index(selected, 0),
                          flags,
                          &timestamp,
                          &comment);
    dialog = gtk_dialog_new_with_buttons(
        "Amiga Protection Bits",
        ctx->window,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "Cancel",
        GTK_RESPONSE_CANCEL,
        "Apply",
        GTK_RESPONSE_OK,
        NULL);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 500, -1);
    area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_box_append(GTK_BOX(area), box);

    intro = gtk_label_new(
        selected->len == 1
            ? "Set the Amiga HSPARWED protection bits for the selected item."
            : "Apply the same Amiga HSPARWED protection bits to all selected items.");
    gtk_label_set_xalign(GTK_LABEL(intro), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(intro), TRUE);
    gtk_box_append(GTK_BOX(box), intro);

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 18);
    gtk_box_append(GTK_BOX(box), grid);

    data = g_new0(ProtectDialogData, 1);
    data->ctx = ctx;
    data->selected = g_steal_pointer(&selected);
    for (guint i = 0; i < 8; i++) {
        data->checks[i] = gtk_check_button_new_with_label(labels[i]);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(data->checks[i]), flags[i]);
        gtk_grid_attach(GTK_GRID(grid),
                        data->checks[i],
                        (int)(i % 2),
                        (int)(i / 2),
                        1,
                        1);
    }

    note = gtk_label_new(
        "H/S/P/A/D are preserved in Amiberry-compatible .uaem metadata. "
        "R/W/E also update the Linux owner's permission bits for regular files. "
        "Amiga Script is not mapped to Linux setuid.");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_widget_add_css_class(note, "dim-label");
    gtk_box_append(GTK_BOX(box), note);

    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(protect_dialog_response),
                     data);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    gtk_window_present(GTK_WINDOW(dialog));
}

static void
launch_default(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GError) error = NULL;

    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select an item first.");
        return;
    }

    if (!dopen_launch_files_default_detached(selected, &error)) {
        alert(ctx,
              "Could not open item",
              error != NULL ? error->message : "No application is available.");
    }
}

static void
launch_editor(DOpenOperationContext *ctx)
{
    static const char *editors[] = {
        "mousepad", "geany", "xed", "gedit", "pluma", "kate", "leafpad"
    };
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autofree char *editor = NULL;
    g_autoptr(GError) error = NULL;

    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more files to edit.");
        return;
    }

    for (guint i = 0; i < G_N_ELEMENTS(editors); i++) {
        editor = g_find_program_in_path(editors[i]);
        if (editor != NULL)
            break;
    }

    if (editor == NULL) {
        launch_default(ctx);
        return;
    }

    g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(argv, g_strdup(editor));
    for (guint i = 0; i < selected->len; i++) {
        char *path = g_file_get_path(g_ptr_array_index(selected, i));
        if (path == NULL) {
            status(ctx, "The chosen editor can only open local files.");
            return;
        }
        g_ptr_array_add(argv, path);
    }
    g_ptr_array_add(argv, NULL);

    if (!g_spawn_async(NULL,
                       (char **)argv->pdata,
                       NULL,
                       G_SPAWN_SEARCH_PATH,
                       NULL,
                       NULL,
                       NULL,
                       &error)) {
        alert(ctx, "Could not open editor", error->message);
    }
}

static void
execute_selected(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GError) error = NULL;

    if (selected == NULL || selected->len != 1) {
        status(ctx, "Select exactly one executable item.");
        return;
    }

    g_autofree char *path = g_file_get_path(g_ptr_array_index(selected, 0));
    char *argv[] = { path, NULL };

    if (path == NULL ||
        !g_spawn_async(NULL,
                       argv,
                       NULL,
                       G_SPAWN_SEARCH_PATH,
                       NULL,
                       NULL,
                       NULL,
                       &error)) {
        alert(ctx,
              "Could not execute item",
              error != NULL ? error->message
                            : "The selected item is not a local executable.");
    }
}

typedef struct {
    DOpenOperationContext *ctx;
    GFile *file;
} OpenWithData;

static void
open_with_response(GtkDialog *dialog, int response, gpointer user_data)
{
    OpenWithData *data = user_data;

    if (response == GTK_RESPONSE_OK) {
        g_autoptr(GAppInfo) application = gtk_app_chooser_get_app_info(
            GTK_APP_CHOOSER(dialog));
        g_autoptr(GError) error = NULL;
        GList *files = NULL;

        if (application != NULL) {
            files = g_list_append(files, data->file);
            if (!g_app_info_launch(application, files, NULL, &error)) {
                alert(data->ctx,
                      "Could not open item",
                      error != NULL ? error->message
                                    : "The application could not be launched.");
            }
            g_list_free(files);
        }
    }

    gtk_window_destroy(GTK_WINDOW(dialog));
    g_object_unref(data->file);
    g_free(data);
}

static void
do_open_with(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    GtkWidget *dialog;
    OpenWithData *data;

    if (selected == NULL || selected->len != 1) {
        status(ctx, "Select exactly one file for Open With.");
        return;
    }

    dialog = gtk_app_chooser_dialog_new(ctx->window,
                                        GTK_DIALOG_MODAL |
                                            GTK_DIALOG_DESTROY_WITH_PARENT,
                                        g_ptr_array_index(selected, 0));
    gtk_app_chooser_dialog_set_heading(GTK_APP_CHOOSER_DIALOG(dialog),
                                       "Open with another application");
    gtk_window_set_default_size(GTK_WINDOW(dialog), 760, 620);
    gtk_window_set_resizable(GTK_WINDOW(dialog), TRUE);

    data = g_new0(OpenWithData, 1);
    data->ctx = ctx;
    data->file = g_object_ref(g_ptr_array_index(selected, 0));
    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(open_with_response),
                     data);
    gtk_window_present(GTK_WINDOW(dialog));
}

static void
do_terminal(DOpenOperationContext *ctx)
{
    static const char *terminals[] = {
        "x-terminal-emulator", "lxterminal", "xfce4-terminal", "gnome-terminal", "konsole"
    };
    g_autoptr(GFile) directory = dopen_lister_get_current_dir(ctx->active);
    g_autofree char *path = directory != NULL ? g_file_get_path(directory) : NULL;
    g_autofree char *terminal = NULL;
    g_autoptr(GError) error = NULL;

    if (path == NULL) {
        status(ctx, "Terminal requires a local drawer.");
        return;
    }

    for (guint i = 0; i < G_N_ELEMENTS(terminals); i++) {
        terminal = g_find_program_in_path(terminals[i]);
        if (terminal != NULL)
            break;
    }

    if (terminal == NULL) {
        status(ctx, "No supported terminal program was found.");
        return;
    }

    char *argv[] = { terminal, NULL };
    if (!g_spawn_async(path,
                       argv,
                       NULL,
                       G_SPAWN_SEARCH_PATH,
                       NULL,
                       NULL,
                       NULL,
                       &error)) {
        alert(ctx, "Could not open terminal", error->message);
    }
}

static const char *
file_type_name(GFileType type)
{
    switch (type) {
        case G_FILE_TYPE_REGULAR: return "File";
        case G_FILE_TYPE_DIRECTORY: return "Drawer";
        case G_FILE_TYPE_SYMBOLIC_LINK: return "Symbolic link";
        case G_FILE_TYPE_SPECIAL: return "Special file";
        case G_FILE_TYPE_SHORTCUT: return "Shortcut";
        case G_FILE_TYPE_MOUNTABLE: return "Mountable location";
        default: return "Unknown";
    }
}

static void
do_info(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);

    if (selected == NULL || selected->len == 0) {
        g_autoptr(GFile) directory = dopen_lister_get_current_dir(ctx->active);
        g_autofree char *location = directory != NULL
            ? g_file_get_parse_name(directory)
            : g_strdup("No drawer");
        g_autofree char *detail = g_strdup_printf(
            "Lister: %s\nDrawer: %s\nSelected items: 0",
            dopen_lister_get_title(ctx->active),
            location);
        alert(ctx, "Directory Open information", detail);
        return;
    }

    if (selected->len != 1) {
        g_autofree char *detail = g_strdup_printf(
            "%u items are selected.",
            selected->len);
        alert(ctx, "Selection information", detail);
        return;
    }

    GFile *file = g_ptr_array_index(selected, 0);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileInfo) info = g_file_query_info(
        file,
        G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME ","
        G_FILE_ATTRIBUTE_STANDARD_TYPE ","
        G_FILE_ATTRIBUTE_STANDARD_SIZE ","
        G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE ","
        G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK ","
        G_FILE_ATTRIBUTE_UNIX_MODE,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        NULL,
        &error);

    if (info == NULL) {
        alert(ctx, "Could not read information", error->message);
        return;
    }

    g_autofree char *location = g_file_get_parse_name(file);
    g_autofree char *size = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY
        ? g_strdup("—")
        : g_format_size_full((guint64)g_file_info_get_size(info),
                             G_FORMAT_SIZE_IEC_UNITS);
    const char *content_type = g_file_info_get_content_type(info);
    guint32 mode = g_file_info_get_attribute_uint32(info,
                                                    G_FILE_ATTRIBUTE_UNIX_MODE);
    g_autofree char *detail = g_strdup_printf(
        "Name: %s\nLocation: %s\nType: %s\nSize: %s\nContent: %s\nPermissions: %04o%s",
        g_file_info_get_display_name(info),
        location,
        file_type_name(g_file_info_get_file_type(info)),
        size,
        content_type != NULL ? content_type : "Unknown",
        mode & 07777,
        g_file_info_get_is_symlink(info) ? "\nSymbolic link: Yes" : "");
    alert(ctx, "Item information", detail);
}

static void
do_checksum(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileInputStream) stream = NULL;
    g_autoptr(GChecksum) checksum = NULL;
    guint8 buffer[65536];
    gssize count;

    if (selected == NULL || selected->len != 1) {
        status(ctx, "Select exactly one file.");
        return;
    }

    stream = g_file_read(g_ptr_array_index(selected, 0), NULL, &error);
    if (stream == NULL) {
        alert(ctx, "Checksum failed", error->message);
        return;
    }

    checksum = g_checksum_new(G_CHECKSUM_SHA256);
    while ((count = g_input_stream_read(G_INPUT_STREAM(stream),
                                         buffer,
                                         sizeof(buffer),
                                         NULL,
                                         &error)) > 0) {
        g_checksum_update(checksum, buffer, (gsize)count);
    }

    if (count < 0) {
        alert(ctx, "Checksum failed", error->message);
        return;
    }

    g_autofree char *name = g_file_get_basename(g_ptr_array_index(selected, 0));
    g_autofree char *detail = g_strdup_printf("%s\n\n%s",
                                              g_checksum_get_string(checksum),
                                              name);
    alert(ctx, "SHA-256 checksum", detail);
}

static gboolean
files_are_identical(GFile *first, GFile *second, GError **error)
{
    g_autoptr(GFileInfo) first_info = g_file_query_info(
        first,
        G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
        G_FILE_QUERY_INFO_NONE,
        NULL,
        error);
    if (first_info == NULL)
        return FALSE;

    g_autoptr(GFileInfo) second_info = g_file_query_info(
        second,
        G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
        G_FILE_QUERY_INFO_NONE,
        NULL,
        error);
    if (second_info == NULL)
        return FALSE;

    if (g_file_info_get_file_type(first_info) != G_FILE_TYPE_REGULAR ||
        g_file_info_get_file_type(second_info) != G_FILE_TYPE_REGULAR) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_SUPPORTED,
                            "Compare currently supports regular files only.");
        return FALSE;
    }

    if (g_file_info_get_size(first_info) != g_file_info_get_size(second_info))
        return FALSE;

    g_autoptr(GFileInputStream) first_stream = g_file_read(first, NULL, error);
    if (first_stream == NULL)
        return FALSE;
    g_autoptr(GFileInputStream) second_stream = g_file_read(second, NULL, error);
    if (second_stream == NULL)
        return FALSE;

    guint8 first_buffer[65536];
    guint8 second_buffer[65536];

    for (;;) {
        gssize first_count = g_input_stream_read(G_INPUT_STREAM(first_stream),
                                                 first_buffer,
                                                 sizeof(first_buffer),
                                                 NULL,
                                                 error);
        if (first_count < 0)
            return FALSE;
        gssize second_count = g_input_stream_read(G_INPUT_STREAM(second_stream),
                                                  second_buffer,
                                                  sizeof(second_buffer),
                                                  NULL,
                                                  error);
        if (second_count < 0)
            return FALSE;

        if (first_count != second_count)
            return FALSE;
        if (first_count == 0)
            return TRUE;
        if (memcmp(first_buffer, second_buffer, (gsize)first_count) != 0)
            return FALSE;
    }
}

static void
do_open_opposite(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GFileInfo) info = NULL;
    g_autoptr(GError) error = NULL;
    g_autofree char *location = NULL;

    if (selected == NULL || selected->len != 1) {
        status(ctx, "Select one directory to open in the opposite lister.");
        return;
    }

    GFile *file = g_ptr_array_index(selected, 0);
    info = g_file_query_info(file,
                             G_FILE_ATTRIBUTE_STANDARD_TYPE,
                             G_FILE_QUERY_INFO_NONE,
                             NULL,
                             &error);
    if (info == NULL || g_file_info_get_file_type(info) != G_FILE_TYPE_DIRECTORY) {
        status(ctx, "Open Opposite works on one selected directory.");
        return;
    }

    location = g_file_get_path(file);
    if (location == NULL)
        location = g_file_get_uri(file);
    if (location != NULL)
        dopen_lister_open_path(other_lister(ctx), location);
}

static void
do_compare(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GFile) destination = dopen_lister_get_current_dir(other_lister(ctx));
    g_autoptr(GError) error = NULL;

    if (selected == NULL || selected->len != 1 || destination == NULL) {
        status(ctx,
               "Select one file to compare with the same name in the other lister.");
        return;
    }

    GFile *source = g_ptr_array_index(selected, 0);
    g_autofree char *name = g_file_get_basename(source);
    g_autoptr(GFile) target = g_file_get_child(destination, name);

    if (!g_file_query_exists(target, NULL)) {
        status(ctx, "Matching destination file was not found.");
        return;
    }

    gboolean identical = files_are_identical(source, target, &error);
    if (error != NULL)
        alert(ctx, "Compare failed", error->message);
    else
        alert(ctx,
              "Compare result",
              identical ? "The files are identical."
                        : "The files are different.");
}

static char *
path_with_trailing_separator(const char *path)
{
    if (path == NULL)
        return NULL;
    if (g_str_has_suffix(path, G_DIR_SEPARATOR_S))
        return g_strdup(path);
    return g_strconcat(path, G_DIR_SEPARATOR_S, NULL);
}

static void
do_sync_preview(DOpenOperationContext *ctx)
{
    g_autoptr(GFile) source_dir = dopen_lister_get_current_dir(ctx->active);
    g_autoptr(GFile) destination_dir = dopen_lister_get_current_dir(other_lister(ctx));
    g_autofree char *source_path = source_dir != NULL ? g_file_get_path(source_dir) : NULL;
    g_autofree char *destination_path = destination_dir != NULL ? g_file_get_path(destination_dir) : NULL;
    g_autofree char *source_arg = NULL;
    g_autofree char *destination_arg = NULL;
    g_autofree char *rsync = g_find_program_in_path("rsync");
    g_autofree char *output = NULL;
    g_autofree char *heading = NULL;
    g_autofree char *display = NULL;

    if (dopen_lister_is_cloud(ctx->active) ||
        dopen_lister_is_cloud(other_lister(ctx)) ||
        dopen_lister_is_archive_view(ctx->active) ||
        dopen_lister_is_archive_view(other_lister(ctx))) {
        status(ctx, "Sync Preview currently supports normal local directories only.");
        return;
    }
    if (source_path == NULL || destination_path == NULL) {
        status(ctx, "Open a local directory in each lister.");
        return;
    }
    if (g_strcmp0(source_path, destination_path) == 0) {
        status(ctx, "Both listers show the same directory.");
        return;
    }
    if (rsync == NULL) {
        status(ctx, "Sync Preview requires rsync: sudo apt install rsync");
        return;
    }

    source_arg = path_with_trailing_separator(source_path);
    destination_arg = path_with_trailing_separator(destination_path);
    {
        char *argv[] = {
            rsync,
            "-ain",
            "--delete",
            "--itemize-changes",
            "--out-format=%i %n%L",
            source_arg,
            destination_arg,
            NULL
        };
        if (!run_sync(ctx,
                      NULL,
                      argv,
                      "Directory comparison failed",
                      &output))
            return;
    }

    heading = g_strdup_printf("Sync Preview — %s to %s",
                              dopen_lister_get_title(ctx->active),
                              dopen_lister_get_title(other_lister(ctx)));
    display = g_strdup_printf(
        "PREVIEW ONLY — no files have been changed.\n"
        "A future Sync action would mirror:\n%s\n\nto:\n%s\n\n"
        "Items marked *deleting exist only in the destination.\n\n%s",
        source_path,
        destination_path,
        output != NULL && *output != '\0'
            ? output
            : "The directories already match for this one-way mirror.");
    show_output_dialog(ctx, heading, display);
    status(ctx, "Sync preview complete; no files were changed.");
}

static void
do_print(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autofree char *lp = g_find_program_in_path("lp");

    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more files to print.");
        return;
    }
    if (lp == NULL) {
        status(ctx, "The lp print command is not installed.");
        return;
    }

    for (guint i = 0; i < selected->len; i++) {
        g_autofree char *path = g_file_get_path(g_ptr_array_index(selected, i));
        g_autoptr(GError) error = NULL;
        char *argv[] = { lp, path, NULL };

        if (path == NULL) {
            status(ctx, "Printing requires local files.");
            return;
        }
        if (!g_spawn_async(NULL,
                           argv,
                           NULL,
                           G_SPAWN_SEARCH_PATH,
                           NULL,
                           NULL,
                           NULL,
                           &error)) {
            alert(ctx, "Printing failed", error->message);
            return;
        }
    }

    status(ctx, "Files sent to the default printer.");
}

static char *
find_archive_tool(void)
{
    char *tool = g_find_program_in_path("7zz");
    if (tool == NULL)
        tool = g_find_program_in_path("7z");
    return tool;
}

static gboolean
is_zip_name(const char *path)
{
    g_autofree char *lower = g_ascii_strdown(path, -1);
    return g_str_has_suffix(lower, ".zip") ||
           g_str_has_suffix(lower, ".jar") ||
           g_str_has_suffix(lower, ".cbz");
}


static gboolean
file_is_supported_archive(GFile *file)
{
    return file != NULL && dopen_is_archive_file(file);
}

static gboolean
archive_command_with_password(DOpenOperationContext *ctx,
                              GFile *archive_file,
                              const char *action,
                              const char *destination,
                              const char *password,
                              char **output)
{
    g_autofree char *archive_path = g_file_get_path(archive_file);
    g_autofree char *seven_zip = find_archive_tool();
    g_autofree char *bsdtar = NULL;
    g_autofree char *unzip = NULL;
    g_autofree char *tar = NULL;

    g_autoptr(GError) mount_error=NULL;
    if(!operation_check_file(archive_file,&mount_error)){alert(ctx,"Archive unavailable",mount_error->message);return FALSE;}
    if (archive_path == NULL) {
        status(ctx, "Archive operations require local files.");
        return FALSE;
    }

    /* Python tarfile handles both compression and TAR, with bounded, no-link extraction. */
    if (dopen_safe_tar_name(archive_path)) {
        g_autofree char *python = g_find_program_in_path("python3");
        if (!python || (password && *password)) {
            alert(ctx, "TAR support unavailable", "Compound TAR archives require Python 3 and cannot use archive passwords.");
            return FALSE;
        }

        char *argv[] = {python, "-c", (char *)dopen_tar_script, archive_path, (char *)(destination ? destination : ""), (char *)action, NULL};
        return run_sync(ctx, NULL, argv, "TAR operation failed", output);
    }

    if (dopen_is_lha_file(archive_file)) {
        if (g_strcmp0(action, "extract") == 0) {
            g_autoptr(GError) error = NULL;
            if (!dopen_extract_lha_to(archive_file,
                                     destination,
                                     output,
                                     &error)) {
                alert(ctx,
                      "LHA extraction failed",
                      error != NULL ? error->message : "Unknown LHA error.");
                return FALSE;
            }
            return TRUE;
        }

        g_autofree char *helper=g_find_program_in_path("dopen-lha-helper");
        if(!helper) {alert(ctx,"LHA operation","Directory Open's LHA helper is missing.");return FALSE;}
        char *argv[]={helper,(char *)action,archive_path,NULL};
        return run_sync(ctx,NULL,argv,"LHA operation failed",output);
    }

    if (seven_zip != NULL) {
        g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
        const char *subcommand = g_strcmp0(action, "extract") == 0
            ? "x"
            : (g_strcmp0(action, "test") == 0 ? "t" : "l");

        g_ptr_array_add(argv, g_strdup(seven_zip));
        g_ptr_array_add(argv, g_strdup(subcommand));
        if (g_strcmp0(action, "extract") == 0) {
            g_ptr_array_add(argv, g_strdup("-y"));
            g_ptr_array_add(argv, g_strdup_printf("-o%s", destination));
        }
        if (password != NULL && *password != '\0')
            g_ptr_array_add(argv, g_strdup_printf("-p%s", password));
        g_ptr_array_add(argv, g_strdup(archive_path));
        g_ptr_array_add(argv, NULL);
        return run_sync(ctx,
                        NULL,
                        (char **)argv->pdata,
                        g_strcmp0(action, "extract") == 0
                            ? "Archive extraction failed"
                            : (g_strcmp0(action, "test") == 0
                                   ? "Archive test failed"
                                   : "Could not list archive"),
                        output);
    }

    if (password != NULL && *password != '\0') {
        alert(ctx,
              "Password support unavailable",
              "Install 7zip to open or extract password-protected archives.");
        return FALSE;
    }

    bsdtar = g_find_program_in_path("bsdtar");
    if (bsdtar != NULL) {
        if (g_strcmp0(action, "extract") == 0) {
            char *argv[] = {
                bsdtar, "-xf", archive_path, "-C", (char *)destination, NULL
            };
            return run_sync(ctx,
                            NULL,
                            argv,
                            "Archive extraction failed",
                            output);
        }
        char *argv[] = { bsdtar, "-tf", archive_path, NULL };
        return run_sync(ctx,
                        NULL,
                        argv,
                        g_strcmp0(action, "test") == 0
                            ? "Archive test failed"
                            : "Could not list archive",
                        output);
    }

    if (dopen_is_lha_file(archive_file)) {
        alert(ctx,
              "LHA tool missing",
              "Install lhasa to browse, extract, list and test LHA archives, "
              "or install jlha-utils if you also want to create them.");
        return FALSE;
    }

    if (is_zip_name(archive_path)) {
        unzip = g_find_program_in_path("unzip");
        if (unzip == NULL) {
            alert(ctx,
                  "Archive tool missing",
                  "Install 7zip or unzip to handle ZIP archives.");
            return FALSE;
        }

        if (g_strcmp0(action, "extract") == 0) {
            char *argv[] = {
                unzip, "-o", archive_path, "-d", (char *)destination, NULL
            };
            return run_sync(ctx,
                            NULL,
                            argv,
                            "Archive extraction failed",
                            output);
        }
        if (g_strcmp0(action, "test") == 0) {
            char *argv[] = { unzip, "-t", archive_path, NULL };
            return run_sync(ctx,
                            NULL,
                            argv,
                            "Archive test failed",
                            output);
        }
        char *argv[] = { unzip, "-l", archive_path, NULL };
        return run_sync(ctx,
                        NULL,
                        argv,
                        "Could not list archive",
                        output);
    }

    tar = g_find_program_in_path("tar");
    if (tar == NULL) {
        alert(ctx,
              "Archive tool missing",
              dopen_is_lha_file(archive_file)
                  ? "Install lhasa, 7zip or libarchive-tools for LHA archives."
                  : "Install 7zip, libarchive-tools or tar for this archive.");
        return FALSE;
    }

    if (g_strcmp0(action, "extract") == 0) {
        char *argv[] = {
            tar, "-xf", archive_path, "-C", (char *)destination, NULL
        };
        return run_sync(ctx,
                        NULL,
                        argv,
                        "Archive extraction failed",
                        output);
    }

    char *argv[] = { tar, "-tf", archive_path, NULL };
    return run_sync(ctx,
                    NULL,
                    argv,
                    g_strcmp0(action, "test") == 0
                        ? "Archive test failed"
                        : "Could not list archive",
                    output);
}

static gboolean
archive_command(DOpenOperationContext *ctx,
                GFile *archive_file,
                const char *action,
                const char *destination,
                char **output)
{
    return archive_command_with_password(ctx,
                                         archive_file,
                                         action,
                                         destination,
                                         NULL,
                                         output);
}

static gboolean extraction_containing_folder_default = TRUE;

typedef enum {
    ARCHIVE_DESTINATION_OPPOSITE,
    ARCHIVE_DESTINATION_CURRENT,
    ARCHIVE_DESTINATION_CUSTOM
} ArchiveDestinationMode;

typedef struct {
    DOpenOperationContext *ctx;
    GPtrArray *selected;
    GtkWidget *dialog;
    GtkWidget *destination_dropdown;
    GtkWidget *destination_entry;
    GtkWidget *choose_button;
    GtkWidget *containing_folder_check;
    GtkWidget *password_entry;
} ExtractDialogData;

static char *
archive_folder_name(GFile *archive_file)
{
    g_autofree char *basename = g_file_get_basename(archive_file);
    static const char *suffixes[] = {
        ".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tar.lz",
        ".tgz", ".tbz2", ".txz", ".tzst",
        ".lha", ".lzh", ".zip", ".7z", ".rar", ".tar",
        ".gz", ".bz2", ".xz", ".zst", ".jar", ".cbz", NULL
    };

    if (basename == NULL || *basename == '\0')
        return g_strdup("archive");

    g_autofree char *lower = g_ascii_strdown(basename, -1);
    for (guint i = 0; suffixes[i] != NULL; i++) {
        if (g_str_has_suffix(lower, suffixes[i])) {
            gsize length = strlen(basename) - strlen(suffixes[i]);
            if (length > 0)
                return g_strndup(basename, length);
        }
    }

    return g_strdup(basename);
}

static char *
unique_extraction_directory(const char *parent, const char *base)
{
    g_autoptr(GFile) parent_file = g_file_new_for_path(parent);
    g_autoptr(GFile) desired = g_file_get_child(parent_file, base);
    g_autoptr(GFile) unique = NULL;

    if (!object_or_metadata_exists(desired))
        return g_file_get_path(desired);
    unique = unique_target_for(desired, TRUE);
    return unique != NULL ? g_file_get_path(unique) : NULL;
}

static char *
lister_local_path(DOpenLister *lister)
{
    g_autoptr(GFile) directory = dopen_lister_get_current_dir(lister);
    return directory != NULL ? g_file_get_path(directory) : NULL;
}

static ArchiveDestinationMode
extract_destination_mode(ExtractDialogData *data)
{
    guint selected = gtk_drop_down_get_selected(
        GTK_DROP_DOWN(data->destination_dropdown));
    return selected <= ARCHIVE_DESTINATION_CUSTOM
        ? (ArchiveDestinationMode)selected
        : ARCHIVE_DESTINATION_OPPOSITE;
}

static void
update_extract_destination(ExtractDialogData *data)
{
    ArchiveDestinationMode mode = extract_destination_mode(data);
    g_autofree char *path = NULL;
    gboolean custom = mode == ARCHIVE_DESTINATION_CUSTOM;

    if (mode == ARCHIVE_DESTINATION_OPPOSITE)
        path = lister_local_path(other_lister(data->ctx));
    else if (mode == ARCHIVE_DESTINATION_CURRENT)
        path = lister_local_path(data->ctx->active);

    if (!custom)
        gtk_editable_set_text(GTK_EDITABLE(data->destination_entry),
                              path != NULL ? path : "");
    gtk_editable_set_editable(GTK_EDITABLE(data->destination_entry), custom);
    gtk_widget_set_sensitive(data->choose_button, custom);
}

static void
on_extract_destination_changed(GObject *object,
                               GParamSpec *pspec,
                               gpointer user_data)
{
    (void)object;
    (void)pspec;
    update_extract_destination(user_data);
}

static void
on_extract_folder_chosen(GObject *source,
                         GAsyncResult *result,
                         gpointer user_data)
{
    GtkWidget *dialog = user_data;
    ExtractDialogData *data = g_object_get_data(G_OBJECT(dialog),
                                                "dopen-extract-data");
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) folder = gtk_file_dialog_select_folder_finish(
        GTK_FILE_DIALOG(source), result, &error);

    if (data != NULL && folder != NULL) {
        g_autofree char *path = g_file_get_path(folder);
        if (path != NULL)
            gtk_editable_set_text(GTK_EDITABLE(data->destination_entry), path);
    }
    g_object_unref(dialog);
}

static void
on_choose_extract_folder(GtkButton *button, gpointer user_data)
{
    ExtractDialogData *data = user_data;
    GtkFileDialog *chooser = gtk_file_dialog_new();
    (void)button;

    gtk_file_dialog_set_title(chooser, "Choose extraction folder");
    g_object_ref(data->dialog);
    gtk_file_dialog_select_folder(chooser,
                                  GTK_WINDOW(data->dialog),
                                  NULL,
                                  on_extract_folder_chosen,
                                  data->dialog);
    g_object_unref(chooser);
}

static gboolean
validate_destination_directory(DOpenOperationContext *ctx,
                               const char *path,
                               GFile **directory_out)
{
    g_autoptr(GFile) directory = NULL;
    g_autoptr(GFileInfo) info = NULL;
    g_autoptr(GError) error = NULL;

    if (path == NULL || *path == '\0') {
        alert(ctx, "Invalid destination", "Choose an extraction folder.");
        return FALSE;
    }

    directory = g_file_new_for_commandline_arg(path);
    info = g_file_query_info(directory,
                             G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                             G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE,
                             G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                             NULL,
                             &error);
    if (info == NULL) {
        alert(ctx,
              "Cannot use destination",
              error != NULL ? error->message : "The folder cannot be opened.");
        return FALSE;
    }
    if (g_file_info_get_file_type(info) != G_FILE_TYPE_DIRECTORY) {
        alert(ctx, "Invalid destination", "The selected destination is not a directory.");
        return FALSE;
    }
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE) &&
        !g_file_info_get_attribute_boolean(info,
                                           G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE)) {
        alert(ctx, "Read-only destination", "The selected destination is not writable.");
        return FALSE;
    }

    *directory_out = g_steal_pointer(&directory);
    return TRUE;
}

static void
perform_archive_extraction(ExtractDialogData *data,
                           gboolean ensure_containing_folder)
{
    DOpenOperationContext *ctx = data->ctx;
    ArchiveDestinationMode mode = extract_destination_mode(data);
    const char *destination_text = gtk_editable_get_text(
        GTK_EDITABLE(data->destination_entry));
    const char *password = gtk_editable_get_text(
        GTK_EDITABLE(data->password_entry));
    g_autoptr(GFile) destination_file = NULL;
    g_autofree char *parent_destination = NULL;
    ConflictState conflicts = {0};
    UndoEntry *undo = undo_entry_new("Extract");
    g_autoptr(GError) error = NULL;
    guint done = 0;
    gboolean cancelled = FALSE;

    if ((mode == ARCHIVE_DESTINATION_OPPOSITE &&
         dopen_lister_is_read_only(other_lister(ctx))) ||
        (mode == ARCHIVE_DESTINATION_CURRENT &&
         dopen_lister_is_read_only(ctx->active))) {
        alert(ctx,
              "Read-only destination",
              "Choose a writable lister or another destination folder.");
        undo_entry_free(undo);
        return;
    }
    if (!validate_destination_directory(ctx,
                                        destination_text,
                                        &destination_file)) {
        undo_entry_free(undo);
        return;
    }
    parent_destination = g_file_get_path(destination_file);
    if (parent_destination == NULL) {
        alert(ctx,
              "Unsupported destination",
              "Archive extraction currently requires a local destination folder.");
        undo_entry_free(undo);
        return;
    }

    for (guint i = 0; i < data->selected->len; i++) {
        GFile *archive_file = g_ptr_array_index(data->selected, i);
        g_autofree char *output = NULL;

        if (ensure_containing_folder) {
            g_autofree char *folder_name = archive_folder_name(archive_file);
            g_autofree char *destination = unique_extraction_directory(
                parent_destination, folder_name);
            g_autoptr(GFile) destination_object = NULL;
            g_autofree char *signature = NULL;

            if (destination == NULL) {
                g_set_error_literal(&error,
                                    G_IO_ERROR,
                                    G_IO_ERROR_EXISTS,
                                    "Directory Open could not find an unused extraction folder name.");
                break;
            }
            destination_object = g_file_new_for_path(destination);
            if (!g_file_make_directory(destination_object, NULL, &error))
                break;
            if (!archive_command_with_password(ctx,
                                               archive_file,
                                               "extract",
                                               destination,
                                               password,
                                               &output)) {
                delete_tree_file(destination_object, NULL);
                remember_undo_entry(ctx, undo);
                dopen_lister_refresh(ctx->source);
                dopen_lister_refresh(ctx->destination);
                return;
            }
            signature = file_signature(destination_object, NULL);
            undo_entry_add(undo,
                           UNDO_DELETE_CREATED,
                           destination,
                           NULL,
                           signature);
            done++;
            continue;
        }

        {
            g_autofree char *template = g_build_filename(
                parent_destination, ".dopen-extract-XXXXXX", NULL);
            g_autofree char *temporary_path = NULL;
            g_autoptr(GFile) temporary_root = NULL;
            g_autoptr(GFileEnumerator) enumerator = NULL;
            gboolean archive_failed = FALSE;

            if (g_mkdtemp(template) == NULL) {
                g_set_error(&error,
                            G_IO_ERROR,
                            g_io_error_from_errno(errno),
                            "Could not create a temporary extraction directory: %s",
                            g_strerror(errno));
                break;
            }
            temporary_path = g_steal_pointer(&template);
            temporary_root = g_file_new_for_path(temporary_path);

            if (!archive_command_with_password(ctx,
                                               archive_file,
                                               "extract",
                                               temporary_path,
                                               password,
                                               &output)) {
                delete_tree_file(temporary_root, NULL);
                remember_undo_entry(ctx, undo);
                dopen_lister_refresh(ctx->source);
                dopen_lister_refresh(ctx->destination);
                return;
            }

            enumerator = g_file_enumerate_children(
                temporary_root,
                G_FILE_ATTRIBUTE_STANDARD_NAME,
                G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                NULL,
                &error);
            if (enumerator == NULL) {
                delete_tree_file(temporary_root, NULL);
                break;
            }

            /* Snapshot primary entries before moving anything. A move also
             * moves its .uaem companion, so testing companion membership
             * after a move can misclassify a stale enumerator row as a
             * separate file and incorrectly report a failed extraction. */
            g_autoptr(GPtrArray) primary=g_ptr_array_new_with_free_func(g_object_unref);
            for (;;) {
                g_autoptr(GFileInfo) info=g_file_enumerator_next_file(enumerator,NULL,&error);
                if(!info)break;
                g_autoptr(GFile) child=g_file_get_child(temporary_root,g_file_info_get_name(info));
                if(!uaem_sidecar_has_primary(child))
                    g_ptr_array_add(primary,g_steal_pointer(&child));
            }
            g_file_enumerator_close(enumerator,NULL,NULL);
            for(guint item=0;!error && item<primary->len;item++) {
                GFile *child=g_ptr_array_index(primary,item);
                TransferResult result;
                result = transfer_one(ctx,
                                      child,
                                      destination_file,
                                      TRUE,
                                      FALSE,
                                      "Extraction conflict",
                                      &conflicts,
                                      undo,
                                      &error);
                if (result == TRANSFER_CANCELLED) {
                    cancelled = TRUE;
                    archive_failed = TRUE;
                    break;
                }
                if (result == TRANSFER_FAILED) {
                    archive_failed = TRUE;
                    break;
                }
            }

            delete_tree_file(temporary_root, NULL);
            if (error != NULL || cancelled || archive_failed)
                break;
            done++;
        }
    }

    remember_undo_entry(ctx, undo);
    dopen_lister_refresh(ctx->source);
    dopen_lister_refresh(ctx->destination);

    if (error != NULL) {
        g_autofree char *message = g_strdup_printf(
            "Extracted %u archive(s) before stopping.\n\n%s",
            done,
            error->message);
        alert(ctx, "Archive extraction stopped", message);
    } else {
        const char *destination_name = mode == ARCHIVE_DESTINATION_OPPOSITE
            ? "the opposite lister"
            : (mode == ARCHIVE_DESTINATION_CURRENT
                   ? "the current lister"
                   : "the chosen folder");
        g_autofree char *message = g_strdup_printf(
            "Extraction %s: %u archive(s) to %s%s.",
            cancelled ? "cancelled after" : "complete",
            done,
            destination_name,
            ensure_containing_folder ? " using containing folders" : "");
        status(ctx, message);
    }
}

static void
extract_dialog_response(GtkDialog *dialog,
                        int response,
                        gpointer user_data)
{
    ExtractDialogData *data = user_data;

    if (response == GTK_RESPONSE_OK) {
        gboolean ensure = gtk_check_button_get_active(
            GTK_CHECK_BUTTON(data->containing_folder_check));
        extraction_containing_folder_default = ensure;
        perform_archive_extraction(data, ensure);
    }

    gtk_window_destroy(GTK_WINDOW(dialog));
}

static void
extract_dialog_data_free(gpointer user_data)
{
    ExtractDialogData *data = user_data;
    if (data == NULL)
        return;
    g_clear_pointer(&data->selected, g_ptr_array_unref);
    g_free(data);
}

static void
show_extract_dialog(DOpenOperationContext *ctx,
                    GPtrArray *selected,
                    ArchiveDestinationMode initial_mode, int containing_preset)
{
    static const char *destinations[] = {
        "Opposite lister",
        "Current lister",
        "Choose folder…",
        NULL
    };
    GtkWidget *dialog;
    GtkWidget *area;
    GtkWidget *box;
    GtkWidget *heading;
    GtkWidget *destination_label;
    GtkWidget *destination_row;
    GtkWidget *destination_dropdown;
    GtkWidget *destination_entry;
    GtkWidget *choose_button;
    GtkWidget *check;
    GtkWidget *advanced;
    GtkWidget *advanced_box;
    GtkWidget *password_label;
    GtkWidget *password_entry;
    GtkWidget *warning;
    ExtractDialogData *data;

    dialog = gtk_dialog_new_with_buttons(
        "Extract Archive",
        ctx->window,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "Cancel",
        GTK_RESPONSE_CANCEL,
        "Extract",
        GTK_RESPONSE_OK,
        NULL);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 580, -1);

    area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_box_append(GTK_BOX(area), box);

    heading = gtk_label_new(
        selected->len == 1
            ? "Choose where and how the archive should be extracted."
            : "Choose where and how the selected archives should be extracted.");
    gtk_label_set_xalign(GTK_LABEL(heading), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(heading), TRUE);
    gtk_box_append(GTK_BOX(box), heading);

    destination_label = gtk_label_new("Destination");
    gtk_label_set_xalign(GTK_LABEL(destination_label), 0.0f);
    gtk_widget_add_css_class(destination_label, "heading");
    gtk_box_append(GTK_BOX(box), destination_label);

    destination_dropdown = gtk_drop_down_new_from_strings(destinations);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(destination_dropdown), initial_mode);
    gtk_box_append(GTK_BOX(box), destination_dropdown);

    destination_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    destination_entry = gtk_entry_new();
    gtk_widget_set_hexpand(destination_entry, TRUE);
    choose_button = gtk_button_new_with_label("Browse…");
    gtk_box_append(GTK_BOX(destination_row), destination_entry);
    gtk_box_append(GTK_BOX(destination_row), choose_button);
    gtk_box_append(GTK_BOX(box), destination_row);

    check = gtk_check_button_new_with_label(
        "Create a folder named after each archive");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(check),
                                containing_preset<0 ? extraction_containing_folder_default : containing_preset);
    gtk_box_append(GTK_BOX(box), check);

    advanced = gtk_expander_new("Advanced options");
    advanced_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    password_label = gtk_label_new("Password (leave blank when not required)");
    gtk_label_set_xalign(GTK_LABEL(password_label), 0.0f);
    password_entry = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(password_entry), TRUE);
    gtk_box_append(GTK_BOX(advanced_box), password_label);
    gtk_box_append(GTK_BOX(advanced_box), password_entry);
    gtk_expander_set_child(GTK_EXPANDER(advanced), advanced_box);
    gtk_box_append(GTK_BOX(box), advanced);

    warning = gtk_label_new(
        "Containing folders are recommended. When disabled, matching names use "
        "the normal Replace / Keep Both / Skip conflict dialogue and are never "
        "silently overwritten.");
    gtk_label_set_xalign(GTK_LABEL(warning), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(warning), TRUE);
    gtk_widget_add_css_class(warning, "dim-label");
    gtk_box_append(GTK_BOX(box), warning);

    data = g_new0(ExtractDialogData, 1);
    data->ctx = ctx;
    data->selected = g_ptr_array_ref(selected);
    data->dialog = dialog;
    data->destination_dropdown = destination_dropdown;
    data->destination_entry = destination_entry;
    data->choose_button = choose_button;
    data->containing_folder_check = check;
    data->password_entry = password_entry;
    g_object_set_data_full(G_OBJECT(dialog),
                           "dopen-extract-data",
                           data,
                           extract_dialog_data_free);

    g_signal_connect(destination_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_extract_destination_changed),
                     data);
    g_signal_connect(choose_button,
                     "clicked",
                     G_CALLBACK(on_choose_extract_folder),
                     data);
    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(extract_dialog_response),
                     data);
    update_extract_destination(data);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    gtk_window_present(GTK_WINDOW(dialog));
}

static void
do_archive_read_files(DOpenOperationContext *ctx,
                      GPtrArray *archives,
                      const char *action,
                      gboolean extract_here)
{
    guint done = 0;

    if (archives == NULL || archives->len == 0) {
        status(ctx, "Select one or more archive files first.");
        return;
    }

    if (g_strcmp0(action, "extract") == 0) {
        show_extract_dialog(ctx, archives,
                            extract_here
                                ? ARCHIVE_DESTINATION_CURRENT
                                : ARCHIVE_DESTINATION_OPPOSITE,-1);
        return;
    }

    for (guint i = 0; i < archives->len; i++) {
        g_autofree char *output = NULL;

        if (!archive_command(ctx,
                             g_ptr_array_index(archives, i),
                             action,
                             NULL,
                             &output)) {
            return;
        }
        done++;

        if (g_strcmp0(action, "list") == 0) {
            g_autofree char *name = g_file_get_basename(
                g_ptr_array_index(archives, i));
            g_autofree char *shortened = truncate_output(output);
            g_autofree char *heading = g_strdup_printf("Archive contents — %s",
                                                        name);
            show_output_dialog(ctx, heading, shortened);
        }
    }

    if (g_strcmp0(action, "test") == 0) {
        g_autofree char *message = g_strdup_printf(
            "%u archive(s) tested successfully.",
            done);
        status(ctx, message);
    } else {
        status(ctx, "Archive contents listed.");
    }
}

static void
do_archive_read(DOpenOperationContext *ctx,
                const char *action,
                gboolean extract_here)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    do_archive_read_files(ctx, selected, action, extract_here);
}

static char *
unique_archive_path(const char *directory,
                    const char *base,
                    const char *extension)
{
    g_autofree char *plain_name = g_strdup_printf("%s%s", base, extension);
    g_autofree char *plain_path = g_build_filename(directory, plain_name, NULL);

    {
        g_autofree char *first_volume = g_strdup_printf("%s.001", plain_path);
        if (!g_file_test(plain_path, G_FILE_TEST_EXISTS) &&
            !g_file_test(first_volume, G_FILE_TEST_EXISTS))
            return g_strdup(plain_path);
    }

    for (guint number = 1; number < 10000; number++) {
        g_autofree char *name = g_strdup_printf("%s-%u%s",
                                                base,
                                                number,
                                                extension);
        g_autofree char *path = g_build_filename(directory, name, NULL);

        g_autofree char *first_volume = g_strdup_printf("%s.001", path);
        if (!g_file_test(path, G_FILE_TEST_EXISTS) &&
            !g_file_test(first_volume, G_FILE_TEST_EXISTS))
            return g_strdup(path);
    }

    return NULL;
}

static char *
archive_base_name(GPtrArray *selected)
{
    if (selected->len == 1) {
        g_autofree char *basename = g_file_get_basename(
            g_ptr_array_index(selected, 0));
        char *dot;

        if (basename == NULL || *basename == '\0')
            return g_strdup("archive");

        dot = strrchr(basename, '.');
        if (dot != NULL && dot != basename)
            *dot = '\0';
        return g_strdup(basename);
    }

    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree char *stamp = g_date_time_format(now, "%Y%m%d-%H%M%S");
    return g_strdup_printf("dopen-%s", stamp);
}

static void
append_archive_members(GPtrArray *argv, GPtrArray *selected)
{
    for (guint i = 0; i < selected->len; i++) {
        GFile *file = g_ptr_array_index(selected, i);
        g_autofree char *basename = g_file_get_basename(file);

        if (basename != NULL)
            g_ptr_array_add(argv, g_strdup_printf("./%s", basename));
    }
}

typedef enum {
    ARCHIVE_FORMAT_LHA,
    ARCHIVE_FORMAT_ZIP,
    ARCHIVE_FORMAT_7Z,
    ARCHIVE_FORMAT_TAR_GZ
} ArchiveCreateFormat;

typedef enum {
    ARCHIVE_COMPRESSION_STORE,
    ARCHIVE_COMPRESSION_FAST,
    ARCHIVE_COMPRESSION_NORMAL,
    ARCHIVE_COMPRESSION_MAXIMUM
} ArchiveCompression;

typedef struct {
    DOpenOperationContext *ctx;
    GPtrArray *selected;
    GtkWidget *dialog;
    GtkWidget *name_entry;
    GtkWidget *format_dropdown;
    GtkWidget *compression_dropdown;
    GtkWidget *destination_dropdown;
    GtkWidget *destination_entry;
    GtkWidget *choose_button;
    GtkWidget *advanced;
    GtkWidget *password_entry;
    GtkWidget *encrypt_names_check;
    GtkWidget *split_entry;
    GtkWidget *split_unit_dropdown;
    GtkWidget *test_check;
} CreateArchiveDialogData;

static guint last_archive_format = ARCHIVE_FORMAT_LHA;
static guint last_archive_compression = ARCHIVE_COMPRESSION_NORMAL;
static guint last_archive_destination = ARCHIVE_DESTINATION_CURRENT;

static const char *
archive_format_extension(ArchiveCreateFormat format)
{
    switch (format) {
    case ARCHIVE_FORMAT_LHA: return ".lha";
    case ARCHIVE_FORMAT_ZIP: return ".zip";
    case ARCHIVE_FORMAT_7Z: return ".7z";
    case ARCHIVE_FORMAT_TAR_GZ: return ".tar.gz";
    default: return ".archive";
    }
}

static char *
archive_name_without_known_extension(const char *name)
{
    static const char *suffixes[] = {
        ".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst",
        ".lha", ".lzh", ".zip", ".7z", ".rar", ".tar",
        ".tgz", ".tbz2", ".txz", ".tzst", NULL
    };
    g_autofree char *lower = NULL;

    if (name == NULL || *name == '\0')
        return g_strdup("archive");
    lower = g_ascii_strdown(name, -1);
    for (guint i = 0; suffixes[i] != NULL; i++) {
        if (g_str_has_suffix(lower, suffixes[i]) &&
            strlen(name) > strlen(suffixes[i]))
            return g_strndup(name, strlen(name) - strlen(suffixes[i]));
    }
    return g_strdup(name);
}

static ArchiveDestinationMode
create_destination_mode(CreateArchiveDialogData *data)
{
    guint selected = gtk_drop_down_get_selected(
        GTK_DROP_DOWN(data->destination_dropdown));
    return selected <= ARCHIVE_DESTINATION_CUSTOM
        ? (ArchiveDestinationMode)selected
        : ARCHIVE_DESTINATION_CURRENT;
}

static void
update_create_destination(CreateArchiveDialogData *data)
{
    ArchiveDestinationMode mode = create_destination_mode(data);
    g_autofree char *path = NULL;
    gboolean custom = mode == ARCHIVE_DESTINATION_CUSTOM;

    if (mode == ARCHIVE_DESTINATION_OPPOSITE)
        path = lister_local_path(other_lister(data->ctx));
    else if (mode == ARCHIVE_DESTINATION_CURRENT)
        path = lister_local_path(data->ctx->active);

    if (!custom)
        gtk_editable_set_text(GTK_EDITABLE(data->destination_entry),
                              path != NULL ? path : "");
    gtk_editable_set_editable(GTK_EDITABLE(data->destination_entry), custom);
    gtk_widget_set_sensitive(data->choose_button, custom);
}

static void
on_create_destination_changed(GObject *object,
                              GParamSpec *pspec,
                              gpointer user_data)
{
    (void)object;
    (void)pspec;
    update_create_destination(user_data);
}

static void
on_create_folder_chosen(GObject *source,
                        GAsyncResult *result,
                        gpointer user_data)
{
    GtkWidget *dialog = user_data;
    CreateArchiveDialogData *data = g_object_get_data(
        G_OBJECT(dialog), "dopen-create-archive-data");
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) folder = gtk_file_dialog_select_folder_finish(
        GTK_FILE_DIALOG(source), result, &error);

    if (data != NULL && folder != NULL) {
        g_autofree char *path = g_file_get_path(folder);
        if (path != NULL)
            gtk_editable_set_text(GTK_EDITABLE(data->destination_entry), path);
    }
    g_object_unref(dialog);
}

static void
on_choose_create_folder(GtkButton *button, gpointer user_data)
{
    CreateArchiveDialogData *data = user_data;
    GtkFileDialog *chooser = gtk_file_dialog_new();
    (void)button;

    gtk_file_dialog_set_title(chooser, "Choose archive destination");
    g_object_ref(data->dialog);
    gtk_file_dialog_select_folder(chooser,
                                  GTK_WINDOW(data->dialog),
                                  NULL,
                                  on_create_folder_chosen,
                                  data->dialog);
    g_object_unref(chooser);
}

static ArchiveCreateFormat
selected_archive_format(CreateArchiveDialogData *data)
{
    guint selected = gtk_drop_down_get_selected(
        GTK_DROP_DOWN(data->format_dropdown));
    return selected <= ARCHIVE_FORMAT_TAR_GZ
        ? (ArchiveCreateFormat)selected
        : ARCHIVE_FORMAT_LHA;
}

static void
update_create_format_options(CreateArchiveDialogData *data)
{
    ArchiveCreateFormat format = selected_archive_format(data);
    gboolean seven_zip_format = format == ARCHIVE_FORMAT_7Z;
    gboolean modern_format = format == ARCHIVE_FORMAT_ZIP || seven_zip_format;

    gtk_widget_set_sensitive(data->compression_dropdown,TRUE);
    gtk_widget_set_tooltip_text(data->compression_dropdown,format==ARCHIVE_FORMAT_LHA?
        "Store uses no compression; the other levels use standard LHA compression.":NULL);
    gtk_widget_set_sensitive(data->password_entry, modern_format);
    gtk_widget_set_sensitive(data->encrypt_names_check, seven_zip_format);
    gtk_widget_set_sensitive(data->split_entry, modern_format);
    gtk_widget_set_sensitive(data->split_unit_dropdown, modern_format);

    if (!modern_format) {
        gtk_editable_set_text(GTK_EDITABLE(data->password_entry), "");
        gtk_editable_set_text(GTK_EDITABLE(data->split_entry), "");
    }
    if (!seven_zip_format)
        gtk_check_button_set_active(GTK_CHECK_BUTTON(data->encrypt_names_check),
                                    FALSE);
}

static void
on_create_format_changed(GObject *object,
                         GParamSpec *pspec,
                         gpointer user_data)
{
    (void)object;
    (void)pspec;
    update_create_format_options(user_data);
}

static int
compression_numeric_level(ArchiveCompression compression)
{
    switch (compression) {
    case ARCHIVE_COMPRESSION_STORE: return 0;
    case ARCHIVE_COMPRESSION_FAST: return 1;
    case ARCHIVE_COMPRESSION_NORMAL: return 5;
    case ARCHIVE_COMPRESSION_MAXIMUM: return 9;
    default: return 5;
    }
}

static void
remove_archive_outputs(const char *archive_path)
{
    if (archive_path == NULL)
        return;
    g_remove(archive_path);
    for (guint i = 1; i < 100000; i++) {
        g_autofree char *part = g_strdup_printf("%s.%03u", archive_path, i);
        if (!g_file_test(part, G_FILE_TEST_EXISTS))
            break;
        g_remove(part);
    }
}

static gboolean
append_split_option(GPtrArray *argv,
                    const char *text,
                    guint unit,
                    GError **error)
{
    char *end = NULL;
    guint64 value;
    const char units[] = {'k', 'm', 'g'};

    if (text == NULL || *text == '\0')
        return TRUE;
    errno = 0;
    value = g_ascii_strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value == 0 ||
        unit >= G_N_ELEMENTS(units)) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_INVALID_ARGUMENT,
                            "Enter a valid split size, or leave it blank.");
        return FALSE;
    }
    g_ptr_array_add(argv,
                    g_strdup_printf("-v%" G_GUINT64_FORMAT "%c",
                                    value,
                                    units[unit]));
    return TRUE;
}

static gboolean
create_archive_from_dialog(CreateArchiveDialogData *data)
{
    DOpenOperationContext *ctx = data->ctx;
    ArchiveCreateFormat format = selected_archive_format(data);
    ArchiveCompression compression = (ArchiveCompression)gtk_drop_down_get_selected(
        GTK_DROP_DOWN(data->compression_dropdown));
    ArchiveDestinationMode destination_mode = create_destination_mode(data);
    const char *entered_name = gtk_editable_get_text(GTK_EDITABLE(data->name_entry));
    const char *destination_text = gtk_editable_get_text(
        GTK_EDITABLE(data->destination_entry));
    const char *password = gtk_editable_get_text(GTK_EDITABLE(data->password_entry));
    const char *split_text = gtk_editable_get_text(GTK_EDITABLE(data->split_entry));
    guint split_unit = gtk_drop_down_get_selected(
        GTK_DROP_DOWN(data->split_unit_dropdown));
    gboolean encrypt_names = gtk_check_button_get_active(
        GTK_CHECK_BUTTON(data->encrypt_names_check));
    gboolean test_after = gtk_check_button_get_active(
        GTK_CHECK_BUTTON(data->test_check));
    g_autoptr(GFile) destination_directory = NULL;
    g_autoptr(GFile) source_directory = dopen_lister_get_current_dir(ctx->active);
    g_autofree char *source_path = source_directory != NULL
        ? g_file_get_path(source_directory)
        : NULL;
    g_autofree char *destination_path = NULL;
    g_autofree char *base = archive_name_without_known_extension(entered_name);
    g_autofree char *archive_path = NULL;
    g_autofree char *tool = NULL;
    g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
    g_autoptr(GError) error = NULL;
    gboolean success = FALSE;

    if (!valid_new_item_name(base, &error)) {
        alert(ctx, "Invalid archive name", error->message);
        return FALSE;
    }
    if ((destination_mode == ARCHIVE_DESTINATION_OPPOSITE &&
         dopen_lister_is_read_only(other_lister(ctx))) ||
        (destination_mode == ARCHIVE_DESTINATION_CURRENT &&
         dopen_lister_is_read_only(ctx->active))) {
        alert(ctx,
              "Read-only destination",
              "Choose a writable lister or another destination folder.");
        return FALSE;
    }
    if (!validate_destination_directory(ctx,
                                        destination_text,
                                        &destination_directory))
        return FALSE;
    destination_path = g_file_get_path(destination_directory);
    if (source_path == NULL || destination_path == NULL) {
        alert(ctx,
              "Local files required",
              "Archive creation currently requires local source and destination folders.");
        return FALSE;
    }

    archive_path = unique_archive_path(destination_path,
                                       base,
                                       archive_format_extension(format));
    if (archive_path == NULL) {
        alert(ctx, "Archive creation failed", "Could not choose a free archive name.");
        return FALSE;
    }

    switch (format) {
    case ARCHIVE_FORMAT_LHA:
        tool=g_find_program_in_path("dopen-lha-helper");
        if(!tool) {alert(ctx,"LHA creator missing","Directory Open's LHA helper is missing.");return FALSE;}
        g_ptr_array_add(argv,g_strdup(tool));
        g_ptr_array_add(argv,g_strdup("create"));
        g_ptr_array_add(argv,g_strdup(archive_path));
        g_ptr_array_add(argv,g_strdup(compression==ARCHIVE_COMPRESSION_STORE?"store":"compress"));
        break;

    case ARCHIVE_FORMAT_ZIP:
    case ARCHIVE_FORMAT_7Z:
        tool = find_archive_tool();
        if (tool == NULL && format == ARCHIVE_FORMAT_ZIP &&
            (password == NULL || *password == '\0') &&
            (split_text == NULL || *split_text == '\0')) {
            tool = g_find_program_in_path("zip");
            if (tool != NULL) {
                g_ptr_array_add(argv, g_strdup(tool));
                g_ptr_array_add(argv,
                                g_strdup_printf("-%d",
                                                compression_numeric_level(compression)));
                g_ptr_array_add(argv, g_strdup("-r"));
                g_ptr_array_add(argv, g_strdup(archive_path));
                break;
            }
        }
        if (tool == NULL) {
            alert(ctx,
                  "7-Zip creator missing",
                  "Install 7zip to create 7Z archives or ZIP archives with password and split-volume options.");
            return FALSE;
        }
        g_ptr_array_add(argv, g_strdup(tool));
        g_ptr_array_add(argv, g_strdup("a"));
        g_ptr_array_add(argv,
                        g_strdup(format == ARCHIVE_FORMAT_ZIP ? "-tzip" : "-t7z"));
        g_ptr_array_add(argv,
                        g_strdup_printf("-mx=%d",
                                        compression_numeric_level(compression)));
        if (password != NULL && *password != '\0')
            g_ptr_array_add(argv, g_strdup_printf("-p%s", password));
        if (format == ARCHIVE_FORMAT_7Z && encrypt_names)
            g_ptr_array_add(argv, g_strdup("-mhe=on"));
        if (!append_split_option(argv, split_text, split_unit, &error)) {
            alert(ctx, "Invalid split size", error->message);
            return FALSE;
        }
        g_ptr_array_add(argv, g_strdup(archive_path));
        break;

    case ARCHIVE_FORMAT_TAR_GZ:
        tool = g_find_program_in_path("tar");
        if (tool == NULL) {
            alert(ctx,
                  "TAR tool missing",
                  "The tar command is required to create TAR.GZ archives.");
            return FALSE;
        }
        g_ptr_array_add(argv, g_strdup(tool));
        g_ptr_array_add(argv,
                        g_strdup_printf("--use-compress-program=gzip -%d",
                                        MAX(1, compression_numeric_level(compression))));
        g_ptr_array_add(argv, g_strdup("-cf"));
        g_ptr_array_add(argv, g_strdup(archive_path));
        g_ptr_array_add(argv, g_strdup("--"));
        break;
    }

    append_archive_members(argv, data->selected);
    g_ptr_array_add(argv, NULL);
    success = run_sync(ctx,
                       source_path,
                       (char **)argv->pdata,
                       "Archive creation failed",
                       NULL);
    if (!success) {
        if(format!=ARCHIVE_FORMAT_LHA)remove_archive_outputs(archive_path);
        return FALSE;
    }

    if (test_after) {
        g_autofree char *first_volume = g_strdup_printf("%s.001", archive_path);
        const char *test_path = g_file_test(first_volume, G_FILE_TEST_EXISTS)
            ? first_volume
            : archive_path;
        g_autoptr(GFile) test_file = g_file_new_for_path(test_path);
        if (!archive_command_with_password(ctx,
                                           test_file,
                                           "test",
                                           NULL,
                                           password,
                                           NULL)) {
            alert(ctx,
                  "Archive created but test failed",
                  "The archive was left in place so it can be inspected.");
            return FALSE;
        }
    }

    last_archive_format = format;
    last_archive_compression = compression;
    last_archive_destination = destination_mode;
    dopen_lister_refresh(ctx->source);
    dopen_lister_refresh(ctx->destination);
    {
        g_autofree char *archive_name = g_path_get_basename(archive_path);
        g_autofree char *message = g_strdup_printf(
            "Created %s%s.",
            archive_name,
            split_text != NULL && *split_text != '\0'
                ? " as split volumes"
                : "");
        status(ctx, message);
    }
    return TRUE;
}

static void
create_archive_dialog_response(GtkDialog *dialog,
                               int response,
                               gpointer user_data)
{
    CreateArchiveDialogData *data = user_data;

    if (response == GTK_RESPONSE_OK && !create_archive_from_dialog(data))
        return;
    gtk_window_destroy(GTK_WINDOW(dialog));
}

static void
create_archive_dialog_data_free(gpointer user_data)
{
    CreateArchiveDialogData *data = user_data;
    if (data == NULL)
        return;
    g_clear_pointer(&data->selected, g_ptr_array_unref);
    g_free(data);
}

static void
show_create_archive_dialog(DOpenOperationContext *ctx)
{
    static const char *formats[] = {"LHA", "ZIP", "7Z", "TAR.GZ", NULL};
    static const char *levels[] = {"Store", "Fast", "Normal", "Maximum", NULL};
    static const char *destinations[] = {
        "Opposite lister", "Current lister", "Choose folder…", NULL
    };
    static const char *units[] = {"KB", "MB", "GB", NULL};
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autofree char *suggested = NULL;
    GtkWidget *dialog;
    GtkWidget *area;
    GtkWidget *box;
    GtkWidget *grid;
    GtkWidget *name_label;
    GtkWidget *name_entry;
    GtkWidget *format_label;
    GtkWidget *format_dropdown;
    GtkWidget *compression_label;
    GtkWidget *compression_dropdown;
    GtkWidget *destination_label;
    GtkWidget *destination_dropdown;
    GtkWidget *destination_row;
    GtkWidget *destination_entry;
    GtkWidget *choose_button;
    GtkWidget *advanced;
    GtkWidget *advanced_grid;
    GtkWidget *password_label;
    GtkWidget *password_entry;
    GtkWidget *encrypt_names;
    GtkWidget *split_label;
    GtkWidget *split_row;
    GtkWidget *split_entry;
    GtkWidget *split_unit;
    GtkWidget *test_check;
    GtkWidget *note;
    CreateArchiveDialogData *data;

    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more files or directories to archive.");
        return;
    }
    if (dopen_lister_is_read_only(ctx->active)) {
        status(ctx, "Archive creation cannot use a read-only location as its source.");
        return;
    }

    suggested = archive_base_name(selected);
    dialog = gtk_dialog_new_with_buttons(
        "Create Archive",
        ctx->window,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "Cancel",
        GTK_RESPONSE_CANCEL,
        "Create",
        GTK_RESPONSE_OK,
        NULL);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 600, -1);
    area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_box_append(GTK_BOX(area), box);

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    name_label = gtk_label_new("Archive name");
    gtk_label_set_xalign(GTK_LABEL(name_label), 0.0f);
    name_entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(name_entry), suggested);
    gtk_widget_set_hexpand(name_entry, TRUE);
    format_label = gtk_label_new("Format");
    gtk_label_set_xalign(GTK_LABEL(format_label), 0.0f);
    format_dropdown = gtk_drop_down_new_from_strings(formats);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(format_dropdown), last_archive_format);
    compression_label = gtk_label_new("Compression");
    gtk_label_set_xalign(GTK_LABEL(compression_label), 0.0f);
    compression_dropdown = gtk_drop_down_new_from_strings(levels);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(compression_dropdown),
                               last_archive_compression);
    destination_label = gtk_label_new("Destination");
    gtk_label_set_xalign(GTK_LABEL(destination_label), 0.0f);
    destination_dropdown = gtk_drop_down_new_from_strings(destinations);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(destination_dropdown),
                               last_archive_destination);

    gtk_grid_attach(GTK_GRID(grid), name_label, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), name_entry, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), format_label, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), format_dropdown, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), compression_label, 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), compression_dropdown, 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), destination_label, 0, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), destination_dropdown, 1, 3, 1, 1);
    gtk_box_append(GTK_BOX(box), grid);

    destination_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    destination_entry = gtk_entry_new();
    gtk_widget_set_hexpand(destination_entry, TRUE);
    choose_button = gtk_button_new_with_label("Browse…");
    gtk_box_append(GTK_BOX(destination_row), destination_entry);
    gtk_box_append(GTK_BOX(destination_row), choose_button);
    gtk_box_append(GTK_BOX(box), destination_row);

    advanced = gtk_expander_new("Advanced options");
    advanced_grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(advanced_grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(advanced_grid), 10);
    password_label = gtk_label_new("Password");
    gtk_label_set_xalign(GTK_LABEL(password_label), 0.0f);
    password_entry = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(password_entry), TRUE);
    encrypt_names = gtk_check_button_new_with_label("Encrypt filenames (7Z only)");
    split_label = gtk_label_new("Split into volumes");
    gtk_label_set_xalign(GTK_LABEL(split_label), 0.0f);
    split_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    split_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(split_entry), "Leave blank for one file");
    gtk_widget_set_hexpand(split_entry, TRUE);
    split_unit = gtk_drop_down_new_from_strings(units);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(split_unit), 1);
    gtk_box_append(GTK_BOX(split_row), split_entry);
    gtk_box_append(GTK_BOX(split_row), split_unit);
    test_check = gtk_check_button_new_with_label("Test archive after creation");

    gtk_grid_attach(GTK_GRID(advanced_grid), password_label, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(advanced_grid), password_entry, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(advanced_grid), encrypt_names, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(advanced_grid), split_label, 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(advanced_grid), split_row, 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(advanced_grid), test_check, 1, 3, 1, 1);
    gtk_expander_set_child(GTK_EXPANDER(advanced), advanced_grid);
    gtk_box_append(GTK_BOX(box), advanced);

    note = gtk_label_new(
        "The selected format controls which advanced options are available. "
        "Passwords are never remembered.");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_widget_add_css_class(note, "dim-label");
    gtk_box_append(GTK_BOX(box), note);

    data = g_new0(CreateArchiveDialogData, 1);
    data->ctx = ctx;
    data->selected = g_ptr_array_ref(selected);
    data->dialog = dialog;
    data->name_entry = name_entry;
    data->format_dropdown = format_dropdown;
    data->compression_dropdown = compression_dropdown;
    data->destination_dropdown = destination_dropdown;
    data->destination_entry = destination_entry;
    data->choose_button = choose_button;
    data->advanced = advanced;
    data->password_entry = password_entry;
    data->encrypt_names_check = encrypt_names;
    data->split_entry = split_entry;
    data->split_unit_dropdown = split_unit;
    data->test_check = test_check;
    g_object_set_data_full(G_OBJECT(dialog),
                           "dopen-create-archive-data",
                           data,
                           create_archive_dialog_data_free);

    g_signal_connect(format_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_create_format_changed),
                     data);
    g_signal_connect(destination_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_create_destination_changed),
                     data);
    g_signal_connect(choose_button,
                     "clicked",
                     G_CALLBACK(on_choose_create_folder),
                     data);
    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(create_archive_dialog_response),
                     data);
    update_create_destination(data);
    update_create_format_options(data);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    gtk_entry_set_activates_default(GTK_ENTRY(name_entry), TRUE);
    gtk_window_present(GTK_WINDOW(dialog));
    gtk_widget_grab_focus(name_entry);
}

static void
do_archive_make_lha(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GFile) source_directory = dopen_lister_get_current_dir(ctx->active);
    g_autoptr(GFile) destination_directory = dopen_lister_get_current_dir(
        ctx->active);
    g_autofree char *source_path = source_directory != NULL
        ? g_file_get_path(source_directory)
        : NULL;
    g_autofree char *destination_path = destination_directory != NULL
        ? g_file_get_path(destination_directory)
        : NULL;
    g_autofree char *base = NULL;
    g_autofree char *archive_path = NULL;
    g_autofree char *jlha = NULL;
    g_autoptr(GPtrArray) argv = NULL;

    if (!ensure_active_writable(ctx, "Make LHA"))
        return;
    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more items to archive.");
        return;
    }
    if (source_path == NULL || destination_path == NULL) {
        status(ctx, "LHA creation requires a local drawer.");
        return;
    }

    base = archive_base_name(selected);
    archive_path = unique_archive_path(destination_path, base, ".lha");
    if (archive_path == NULL) {
        status(ctx, "Could not choose a free LHA archive name.");
        return;
    }

    jlha=g_find_program_in_path("dopen-lha-helper");
    if(!jlha) {alert(ctx,"LHA creator missing","Directory Open's LHA helper is missing.");return;}
    argv=g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(argv,g_strdup(jlha));
    g_ptr_array_add(argv,g_strdup("create"));
    g_ptr_array_add(argv,g_strdup(archive_path));
    g_ptr_array_add(argv,g_strdup("compress"));
    append_archive_members(argv, selected);
    g_ptr_array_add(argv, NULL);

    if (!run_sync(ctx,
                  source_path,
                  (char **)argv->pdata,
                  "LHA creation failed",
                  NULL)) {
        return;
    }

    dopen_lister_refresh(ctx->active);
    {
        g_autofree char *archive_name = g_path_get_basename(archive_path);
        g_autofree char *message = g_strdup_printf(
            "Created %s in this drawer.",
            archive_name);
        status(ctx, message);
    }
}

static void
do_archive_make(DOpenOperationContext *ctx, gboolean zip_archive)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GFile) source_directory = dopen_lister_get_current_dir(ctx->active);
    g_autoptr(GFile) destination_directory = dopen_lister_get_current_dir(
        ctx->active);
    g_autofree char *source_path = source_directory != NULL
        ? g_file_get_path(source_directory)
        : NULL;
    g_autofree char *destination_path = destination_directory != NULL
        ? g_file_get_path(destination_directory)
        : NULL;
    g_autofree char *base = NULL;
    g_autofree char *archive_path = NULL;
    g_autofree char *tool = NULL;
    g_autoptr(GPtrArray) argv = NULL;

    if (!ensure_active_writable(ctx, zip_archive ? "Make ZIP" : "Make TAR.GZ"))
        return;
    if (selected == NULL || selected->len == 0) {
        status(ctx, "Select one or more items to compress.");
        return;
    }
    if (source_path == NULL || destination_path == NULL) {
        status(ctx, "Compression requires a local drawer.");
        return;
    }

    base = archive_base_name(selected);
    archive_path = unique_archive_path(destination_path,
                                       base,
                                       zip_archive ? ".zip" : ".tar.gz");
    if (archive_path == NULL) {
        status(ctx, "Could not choose a free archive name.");
        return;
    }

    tool = g_find_program_in_path(zip_archive ? "zip" : "tar");
    if (tool == NULL) {
        alert(ctx,
              "Archive tool missing",
              zip_archive
                  ? "Install the zip package to create ZIP archives."
                  : "The tar command is required to create TAR.GZ archives.");
        return;
    }

    argv = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(argv, g_strdup(tool));
    if (zip_archive) {
        g_ptr_array_add(argv, g_strdup("-r"));
        g_ptr_array_add(argv, g_strdup(archive_path));
    } else {
        g_ptr_array_add(argv, g_strdup("-czf"));
        g_ptr_array_add(argv, g_strdup(archive_path));
        g_ptr_array_add(argv, g_strdup("--"));
    }

    append_archive_members(argv, selected);
    g_ptr_array_add(argv, NULL);

    if (!run_sync(ctx,
                  source_path,
                  (char **)argv->pdata,
                  "Compression failed",
                  NULL)) {
        return;
    }

    dopen_lister_refresh(ctx->active);
    g_autofree char *archive_name = g_path_get_basename(archive_path);
    g_autofree char *message = g_strdup_printf("Created %s in this drawer.",
                                                archive_name);
    status(ctx, message);
}


enum {
    ARCHIVE_ACTION_CREATE = 1001,
    ARCHIVE_ACTION_EXTRACT,
    ARCHIVE_ACTION_TEST,
    ARCHIVE_ACTION_INFORMATION
};

typedef struct {
    DOpenOperationContext *ctx;
    GPtrArray *archives;
} ArchiveActionsData;

static gboolean
selection_is_all_archives(GPtrArray *selected)
{
    if (selected == NULL || selected->len == 0)
        return FALSE;
    for (guint i = 0; i < selected->len; i++) {
        if (!file_is_supported_archive(g_ptr_array_index(selected, i)))
            return FALSE;
    }
    return TRUE;
}

static void
archive_actions_data_free(ArchiveActionsData *data)
{
    if (data == NULL)
        return;
    g_clear_pointer(&data->archives, g_ptr_array_unref);
    g_free(data);
}

static void
archive_actions_response(GtkDialog *dialog,
                         int response,
                         gpointer user_data)
{
    ArchiveActionsData *data = user_data;
    DOpenOperationContext *ctx = data->ctx;

    gtk_window_destroy(GTK_WINDOW(dialog));
    switch (response) {
    case ARCHIVE_ACTION_CREATE:
        show_create_archive_dialog(ctx);
        break;
    case ARCHIVE_ACTION_EXTRACT:
        do_archive_read_files(ctx, data->archives, "extract", FALSE);
        break;
    case ARCHIVE_ACTION_TEST:
        do_archive_read_files(ctx, data->archives, "test", FALSE);
        break;
    case ARCHIVE_ACTION_INFORMATION:
        do_archive_read_files(ctx, data->archives, "list", FALSE);
        break;
    default:
        break;
    }
    archive_actions_data_free(data);
}

static void
do_archive_actions(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GFile) open_archive = dopen_lister_get_archive_file(ctx->active);
    gboolean browsing_archive = open_archive != NULL;
    gboolean have_selection = selected != NULL && selected->len > 0;
    gboolean all_archives = browsing_archive || selection_is_all_archives(selected);
    GtkWidget *dialog = gtk_dialog_new();
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *heading;
    GtkWidget *summary;
    GtkWidget *create_button;
    GtkWidget *extract_button;
    GtkWidget *test_button;
    GtkWidget *information_button;
    ArchiveActionsData *data = g_new0(ArchiveActionsData, 1);
    g_autofree char *summary_text = NULL;

    data->ctx = ctx;
    data->archives = g_ptr_array_new_with_free_func(g_object_unref);
    if (browsing_archive) {
        g_ptr_array_add(data->archives, g_object_ref(open_archive));
    } else if (all_archives) {
        for (guint i = 0; i < selected->len; i++)
            g_ptr_array_add(data->archives,
                            g_object_ref(g_ptr_array_index(selected, i)));
    }

    gtk_window_set_title(GTK_WINDOW(dialog), "Archive Actions");
    gtk_window_set_transient_for(GTK_WINDOW(dialog), ctx->window);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 460, -1);

    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    heading = gtk_label_new("What would you like to do?");
    gtk_label_set_xalign(GTK_LABEL(heading), 0.0f);
    gtk_widget_add_css_class(heading, "heading");
    gtk_box_append(GTK_BOX(box), heading);

    if (browsing_archive) {
        g_autofree char *name = g_file_get_basename(open_archive);
        summary_text = g_strdup_printf(
            "Browsing %s — actions apply to the original archive.",
            name != NULL ? name : "archive");
    } else if (have_selection) {
        summary_text = g_strdup_printf("%u selected item%s%s",
                                       selected->len,
                                       selected->len == 1 ? "" : "s",
                                       all_archives
                                           ? " — archive actions available"
                                           : "");
    } else {
        summary_text = g_strdup(
            "Nothing is selected. Select files to create an archive or select archives to extract, test or inspect.");
    }
    summary = gtk_label_new(summary_text);
    gtk_label_set_xalign(GTK_LABEL(summary), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(summary), TRUE);
    gtk_widget_add_css_class(summary, "dim-label");
    gtk_box_append(GTK_BOX(box), summary);
    gtk_box_append(GTK_BOX(area), box);

    gtk_dialog_add_button(GTK_DIALOG(dialog), "Cancel", GTK_RESPONSE_CANCEL);
    information_button = gtk_dialog_add_button(GTK_DIALOG(dialog),
                                                "Archive Information",
                                                ARCHIVE_ACTION_INFORMATION);
    test_button = gtk_dialog_add_button(GTK_DIALOG(dialog),
                                        "Test Archive",
                                        ARCHIVE_ACTION_TEST);
    extract_button = gtk_dialog_add_button(GTK_DIALOG(dialog),
                                           "Extract Archive…",
                                           ARCHIVE_ACTION_EXTRACT);
    create_button = gtk_dialog_add_button(GTK_DIALOG(dialog),
                                          "Create Archive…",
                                          ARCHIVE_ACTION_CREATE);

    gtk_widget_set_sensitive(create_button,
                             !browsing_archive && have_selection &&
                             !dopen_lister_is_read_only(ctx->active));
    gtk_widget_set_sensitive(extract_button, all_archives);
    gtk_widget_set_sensitive(test_button, all_archives);
    gtk_widget_set_sensitive(information_button, all_archives);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog),
                                    all_archives
                                        ? ARCHIVE_ACTION_EXTRACT
                                        : ARCHIVE_ACTION_CREATE);
    g_signal_connect(dialog,
                     "response",
                     G_CALLBACK(archive_actions_response),
                     data);
    gtk_window_present(GTK_WINDOW(dialog));
}

typedef struct {
    DOpenOperationContext *ctx;
    GtkWidget *entry;
    GtkWidget *recursive;
    gboolean content;
    GFile *root;
    GPtrArray *selected;
    char *filter;
    gboolean show_hidden;
} SearchDialogData;

typedef struct {
    DOpenOperationContext *ctx;
    DOpenLister *target;
    GtkWidget *window;
} SearchResultsData;

static void
search_result_row_activated(GtkListBox *box,
                            GtkListBoxRow *row,
                            gpointer user_data)
{
    SearchResultsData *data = user_data;
    GFile *file = g_object_get_data(G_OBJECT(row), "dopen-search-file");
    g_autoptr(GFile) parent = NULL;
    g_autofree char *path = NULL;

    (void)box;
    if (file == NULL)
        return;

    parent = g_file_get_parent(file);
    if (parent == NULL)
        return;
    path = g_file_get_path(parent);
    if (path != NULL)
        dopen_lister_open_path(data->target, path);
}

static gboolean
content_matches(GFile *file, const char *needle)
{
    if(!operation_check_file(file,NULL))return FALSE;
    g_autoptr(GFileInputStream) input = g_file_read(file, NULL, NULL);
    if (!input) return FALSE;
    /* Stream with overlap, including binary files; never load whole files. */
    gsize n = strlen(needle), retained = 0;
    if (!n || n > 65536) return FALSE;
    g_autofree char *buffer = g_malloc(65536 + n);
    for (;;) {
        gssize got = g_input_stream_read(G_INPUT_STREAM(input), buffer + retained, 65536, NULL, NULL);
        if (got <= 0) return FALSE;
        gsize length = retained + got;
        for (gsize i = 0; i + n <= length; i++) {
            gsize j = 0;
            while (j < n && g_ascii_tolower(buffer[i+j]) == g_ascii_tolower(needle[j])) j++;
            if (j == n) return TRUE;
        }
        retained = MIN(n - 1, length);
        memmove(buffer, buffer + length - retained, retained);
        pump_events();
    }
}

static void
search_directory_recursive(GFile *directory,
                           const char *needle_folded,
                           GRegex *name_pattern,GRegex *filter,
                           gboolean recursive,
                           gboolean content,
                           gboolean show_hidden,
                           GPtrArray *matches,
                           guint limit,
                           GError **error)
{
    g_autoptr(GFileEnumerator) enumerator = NULL;

    if (!operation_check_file(directory,error))return;
    if (matches->len >= limit)
        return;

    enumerator = g_file_enumerate_children(
        directory,
        G_FILE_ATTRIBUTE_STANDARD_NAME ","
        G_FILE_ATTRIBUTE_STANDARD_TYPE ","
        "standard::is-hidden",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        NULL,
        error);
    if (enumerator == NULL)
        return;

    for (;;) {
        g_autoptr(GFileInfo) info = g_file_enumerator_next_file(enumerator,
                                                                NULL,
                                                                error);
        g_autoptr(GFile) child = NULL;
        const char *name;
        GFileType type;

        if (info == NULL)
            break;
        name = g_file_info_get_name(info);
        if (name == NULL)
            continue;
        if (!show_hidden &&
            (g_file_info_get_is_hidden(info) || name[0] == '.'))
            continue;

        type = g_file_info_get_file_type(info);
        child = g_file_get_child(directory, name);

        if (dopen_pattern_matches(filter,name) &&
            (content ? (type == G_FILE_TYPE_REGULAR && content_matches(child, needle_folded))
                     : dopen_pattern_matches(name_pattern,name)))
            g_ptr_array_add(matches, g_object_ref(child));
        if (matches->len >= limit)
            break;

        if (recursive && type == G_FILE_TYPE_DIRECTORY)
            search_directory_recursive(child, needle_folded,name_pattern,filter,TRUE, content, show_hidden,
                                       matches, limit, error);
        if (error != NULL && *error != NULL)
            break;
    }
}

static void
show_search_results(DOpenOperationContext *ctx,
                    GFile *root,
                    const char *query,
                    GPtrArray *matches,
                    gboolean limited)
{
    GtkWidget *window = gtk_window_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *summary;
    GtkWidget *scroller = gtk_scrolled_window_new();
    GtkWidget *list = gtk_list_box_new();
    SearchResultsData *data = g_new0(SearchResultsData, 1);
    g_autofree char *root_name = g_file_get_parse_name(root);
    g_autofree char *summary_text = g_strdup_printf(
        "%u result%s for “%s” in %s%s",
        matches->len,
        matches->len == 1 ? "" : "s",
        query,
        root_name != NULL ? root_name : "the active drawer",
        limited ? " (first 5000 shown)" : "");

    data->ctx = ctx;
    data->target = ctx->active;
    data->window = window;
    gtk_window_set_title(GTK_WINDOW(window), "Directory Open Search Results");
    gtk_window_set_transient_for(GTK_WINDOW(window), ctx->window);
    gtk_window_set_default_size(GTK_WINDOW(window), 760, 560);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(window), TRUE);
    gtk_widget_add_css_class(window, "dopen-window");

    gtk_widget_set_margin_start(box, 10);
    gtk_widget_set_margin_end(box, 10);
    gtk_widget_set_margin_top(box, 10);
    gtk_widget_set_margin_bottom(box, 10);
    summary = gtk_label_new(summary_text);
    gtk_label_set_xalign(GTK_LABEL(summary), 0.0f);
    gtk_box_append(GTK_BOX(box), summary);

    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_SINGLE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), list);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroller, TRUE);
    gtk_box_append(GTK_BOX(box), scroller);

    for (guint i = 0; i < matches->len; i++) {
        GFile *file = g_ptr_array_index(matches, i);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *row_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *icon;
        GtkWidget *label;
        g_autofree char *relative = g_file_get_relative_path(root, file);
        GFileType type = g_file_query_file_type(file,
                                                G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                                NULL);

        icon = gtk_image_new_from_icon_name(type == G_FILE_TYPE_DIRECTORY
                                                ? "folder-symbolic"
                                                : "text-x-generic-symbolic");
        label = gtk_label_new(relative != NULL ? relative : "");
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_widget_set_margin_start(row_box, 6);
        gtk_widget_set_margin_end(row_box, 6);
        gtk_widget_set_margin_top(row_box, 4);
        gtk_widget_set_margin_bottom(row_box, 4);
        gtk_box_append(GTK_BOX(row_box), icon);
        gtk_box_append(GTK_BOX(row_box), label);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), row_box);
        g_object_set_data_full(G_OBJECT(row), "dopen-search-file",
                               g_object_ref(file), g_object_unref);
        gtk_list_box_append(GTK_LIST_BOX(list), row);
    }

    g_signal_connect(list, "row-activated",
                     G_CALLBACK(search_result_row_activated), data);
    g_object_set_data_full(G_OBJECT(window), "dopen-search-data", data, g_free);
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_present(GTK_WINDOW(window));
}

static void
search_dialog_response(GtkDialog *dialog, int response, gpointer user_data)
{
    SearchDialogData *data = user_data;
    DOpenOperationContext *ctx = data->ctx;

    if (response == GTK_RESPONSE_OK) {
        const char *query = gtk_editable_get_text(GTK_EDITABLE(data->entry));
        gboolean recursive = gtk_check_button_get_active(
            GTK_CHECK_BUTTON(data->recursive));
        GFile *root = data->root;
        g_autoptr(GPtrArray) matches = g_ptr_array_new_with_free_func(g_object_unref);
        g_autoptr(GError) error = NULL;
        g_autofree char *needle = NULL;

        if (root == NULL || query == NULL || *query == '\0') {
            status(ctx, "Enter part of a file or drawer name to search for.");
        } else {
            needle = g_utf8_casefold(query, -1);
            g_autoptr(GRegex) pattern=data->content?NULL:dopen_pattern_compile(query,&error);
            g_autoptr(GRegex) filter=error?NULL:dopen_pattern_compile(data->filter,&error);
            if(!error && !data->selected->len)
                search_directory_recursive(root,needle,pattern,filter,recursive,data->content,data->show_hidden,matches,5000,&error);
            for(guint i=0;!error && i<data->selected->len && matches->len<5000;i++){
                GFile *file=g_ptr_array_index(data->selected,i);
                if(!operation_check_file(file,&error))break;
                g_autofree char *name=g_file_get_basename(file);
                GFileType type=g_file_query_file_type(file,G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL);
                if(dopen_pattern_matches(filter,name) &&
                    (data->content?(type==G_FILE_TYPE_REGULAR && content_matches(file,needle)):dopen_pattern_matches(pattern,name)))
                    g_ptr_array_add(matches,g_object_ref(file));
                if(type==G_FILE_TYPE_DIRECTORY && recursive)
                    search_directory_recursive(file,needle,pattern,filter,TRUE,data->content,data->show_hidden,matches,5000,&error);
            }
            if (error != NULL) {
                alert(ctx, "Search stopped", error->message);
            } else {
                show_search_results(ctx, root, query, matches,
                                    matches->len >= 5000);
                g_autofree char *message = g_strdup_printf(
                    "Search found %u matching item%s.",
                    matches->len, matches->len == 1 ? "" : "s");
                status(ctx, message);
            }
        }
    }

    gtk_window_destroy(GTK_WINDOW(dialog));
    g_clear_object(&data->root);
    g_ptr_array_unref(data->selected);
    g_free(data->filter);
    g_free(data);
}

static void
do_search(DOpenOperationContext *ctx, gboolean content)
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        content ? "Search file contents" : "Hunt files and drawers",
        ctx->window,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "Cancel", GTK_RESPONSE_CANCEL,
        "Search", GTK_RESPONSE_OK,
        NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *label = gtk_label_new(content ? "File contents contain (ASCII case insensitive):" : "Name pattern (#?, *, ?, (a|b)):");
    GtkWidget *entry = gtk_entry_new();
    GtkWidget *recursive = gtk_check_button_new_with_label("Search subdrawers");
    SearchDialogData *data = g_new0(SearchDialogData, 1);

    gtk_window_set_default_size(GTK_WINDOW(dialog), 520, -1);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(recursive), TRUE);
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), entry);
    gtk_box_append(GTK_BOX(box), recursive);
    gtk_box_append(GTK_BOX(area), box);

    data->ctx = ctx;
    data->entry = entry;
    data->recursive = recursive;
    data->content = content;
    data->root=dopen_lister_get_current_dir(ctx->active);
    data->selected=dopen_lister_get_selected_files(ctx->active);
    data->filter=g_strdup(dopen_lister_get_operation_filter(ctx->active));
    data->show_hidden=dopen_lister_get_show_hidden(ctx->active);
    g_autofree char *scope=g_strdup_printf("%s%s%s",data->selected->len?"Search selected items":"Search current drawer",data->filter?" | Operation filter: ":"",data->filter?data->filter:"");
    gtk_box_append(GTK_BOX(box),gtk_label_new(scope));
    g_signal_connect(dialog, "response",
                     G_CALLBACK(search_dialog_response), data);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_window_present(GTK_WINDOW(dialog));
    gtk_widget_grab_focus(entry);
}

/* Compatibility commands deliberately reuse guarded transfer and metadata paths. */
typedef struct {
    DOpenOperationContext *ctx;
    GtkWidget *entry;
    char *kind;
    GPtrArray *files;
} CompatRequest;

/* Size calculation never follows symlinks. It reports apparent content bytes,
 * not allocation or filesystem metadata overhead. */
static gboolean compat_tree_size(GFile *file,guint depth,guint64 *size,GError **error)
{
    if(depth>128){g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"Directory nesting exceeds the safety limit");return FALSE;}
    if(!operation_check_file(file,error))return FALSE;
    g_autoptr(GFileInfo) info=g_file_query_info(file,"standard::type,standard::size",G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL,error);
    if(!info)return FALSE;
    GFileType type=g_file_info_get_file_type(info);
    if(type!=G_FILE_TYPE_DIRECTORY) {
        guint64 n=(guint64)MAX((goffset)0,g_file_info_get_size(info));
        if(G_MAXUINT64-*size<n){g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"Size sum overflow");return FALSE;}
        *size+=n;return TRUE;
    }
    g_autoptr(GFileEnumerator) it=g_file_enumerate_children(file,"standard::name",G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL,error);
    if(!it)return FALSE;
    while(TRUE){
        g_autoptr(GFileInfo) child=g_file_enumerator_next_file(it,NULL,error);
        if(!child)return !*error;
        g_autoptr(GFile) entry=g_file_get_child(file,g_file_info_get_name(child));
        if(!compat_tree_size(entry,depth+1,size,error))return FALSE;
    }
}
static void compat_sizes(DOpenOperationContext *ctx,gboolean check_fit)
{
    g_autoptr(GPtrArray) files=dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GError) error=NULL;
    if(!files || !files->len){status(ctx,"Select one or more files or drawers.");return;}
    const char *filter=dopen_lister_get_operation_filter(ctx->active);
    guint64 total=0;
    for(guint i=0;i<files->len;i++){
        GFile *file=g_ptr_array_index(files,i);guint64 size=0;
        gboolean ok=TRUE;
        if(filter && *filter){
            g_autoptr(GRegex) regex=dopen_pattern_compile(filter,&error);
            g_autoptr(GPtrArray) work=g_ptr_array_new_with_free_func(g_object_unref);
            ok=regex && collect_matching(file,regex,work,0,&error);
            for(guint j=0;ok && j<work->len;j++){
                GFile *leaf=g_ptr_array_index(work,j);
                ok=compat_tree_size(leaf,0,&size,&error);
                g_autoptr(GFile) side=uaem_sidecar_for(leaf);
                if(ok && side && g_file_query_exists(side,NULL))ok=compat_tree_size(side,0,&size,&error);
            }
        }else ok=compat_tree_size(file,0,&size,&error);
        if(!ok||G_MAXUINT64-total<size){
            alert(ctx,"Size calculation stopped",error?error->message:"Size sum overflow");return;
        }
        total+=size;
        if(!check_fit && g_file_query_file_type(file,G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,NULL)==G_FILE_TYPE_DIRECTORY)
            dopen_lister_set_directory_size(ctx->active,file,(goffset)MIN(size,G_MAXINT64));
    }
    g_autofree char *used=g_format_size_full(total,G_FORMAT_SIZE_IEC_UNITS);
    if(!check_fit){g_autofree char *message=g_strdup_printf("Selected content: %s",used);status(ctx,message);return;}
    DOpenLister *other=ctx->active==ctx->source?ctx->destination:ctx->source;
    if(dopen_lister_is_read_only(other)){alert(ctx,"Check Fit","Destination is read-only.");return;}
    g_autoptr(GFile) dest=dopen_lister_get_current_dir(other);
    if(!operation_check_file(dest,&error)){alert(ctx,"Check Fit",error->message);return;}
    g_autoptr(GFileInfo) fs=g_file_query_filesystem_info(dest,G_FILE_ATTRIBUTE_FILESYSTEM_FREE,NULL,&error);
    if(!fs || !g_file_info_has_attribute(fs,G_FILE_ATTRIBUTE_FILESYSTEM_FREE)){alert(ctx,"Check Fit","Destination free space is unavailable.");return;}
    guint64 free_bytes=g_file_info_get_attribute_uint64(fs,G_FILE_ATTRIBUTE_FILESYSTEM_FREE);
    g_autofree char *available=g_format_size_full(free_bytes,G_FORMAT_SIZE_IEC_UNITS);
    g_autofree char *message=g_strdup_printf("%s selected content; %s free. %s (Excludes allocation overhead and metadata.)",used,available,total<=free_bytes?"Content may fit":"Not enough free space");
    alert(ctx,"Check Fit",message);
}

static void
compat_request_response(GtkDialog *dialog, int response, gpointer user_data)
{
    CompatRequest *data = user_data;
    DOpenOperationContext *ctx = data->ctx;
    g_autoptr(GError) error = NULL;
    guint done = 0;
    if (response == GTK_RESPONSE_OK) {
        const char *text = gtk_editable_get_text(GTK_EDITABLE(data->entry));
        if(g_str_equal(data->kind,"select") || g_str_equal(data->kind,"filter") || g_str_equal(data->kind,"displayfilter")) {
            g_autoptr(GRegex) compiled=dopen_pattern_compile(text,&error);
            if(error){alert(ctx,"Invalid pattern",error->message);return;}
            if(g_str_equal(data->kind,"filter"))dopen_lister_set_operation_filter(ctx->active,text);
            else dopen_lister_select_pattern(ctx->active,text,g_str_equal(data->kind,"displayfilter"));
            goto finished;
        }
        for (guint i = 0; i < data->files->len; i++) {
            GFile *file = g_ptr_array_index(data->files, i);
            if(!operation_check_file(file,&error))break;
            g_autofree char *path = g_file_get_path(file);
            if (path == NULL) {
                g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "This command requires a local file.");
                break;
            }
            if (g_str_equal(data->kind, "comment")) {
                if (strchr(text, '\n') || strchr(text, '\r') || strlen(text) > 255) {
                    g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Comments must be one line, at most 255 bytes.");
                    break;
                }
                if (native_amiga_metadata(file)) {
                    if (lsetxattr(path, "user.amiga.comment", text, strlen(text), 0) != 0)
                        g_set_error(&error, G_IO_ERROR, g_io_error_from_errno(errno), "Native comment update failed: %s", g_strerror(errno));
                } else if (directory_uses_binary_fsdb(file)) {
                    g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Binary _UAEFSDB metadata cannot be safely changed with a .uaem sidecar.");
                } else {
                    gboolean flags[8];
                    g_autofree char *stamp = NULL, *old = NULL;
                    g_autoptr(GFile) sidecar = uaem_sidecar_for(file);
                    g_autofree char *sidepath = sidecar ? g_file_get_path(sidecar) : NULL;
                    char protection[9];
                    read_amiga_protection(file, flags, &stamp, &old);
                    for (guint j = 0; j < 8; j++) protection[j] = flags[j] ? amiga_protection_letters[j] : '-';
                    protection[8] = 0;
                    g_autofree char *line = g_strdup_printf("%s %s %s\n", protection, stamp, text);
                    if (sidepath == NULL || !g_file_set_contents(sidepath, line, -1, &error)) {
                        if (!error) g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "No local sidecar path.");
                    }
                }
            } else if (g_str_equal(data->kind,"addicon")) {
                g_autofree char *helper=dopen_find_icon_helper();
                if(!helper || !g_path_is_absolute(text) || !g_file_test(text,G_FILE_TEST_IS_REGULAR)){
                    g_set_error_literal(&error,G_IO_ERROR,G_IO_ERROR_INVALID_ARGUMENT,"Choose an existing absolute .info template path.");
                } else {
                    g_autofree char *name=g_file_get_basename(file);
                    if(file_name_is_info(file)) {g_set_error_literal(&error,G_IO_ERROR,G_IO_ERROR_INVALID_ARGUMENT,"Select an object, not its .info file.");}
                    else {
                        char *argv[]={helper,"dump",(char*)text,NULL};
                        gint rc=0;g_autofree char *out=NULL,*err=NULL;
                        if(g_spawn_sync(NULL,argv,NULL,G_SPAWN_SEARCH_PATH,NULL,NULL,&out,&err,&rc,&error) && g_spawn_check_wait_status(rc,&error)) {
                            g_autoptr(GFile) parent=g_file_get_parent(file);
                            g_autofree char *icon_name=g_strconcat(name,".info",NULL);
                            g_autoptr(GFile) target=g_file_get_child(parent,icon_name);
                            g_autoptr(GFile) source=g_file_new_for_path(text);
                            if(operation_check_file(target,&error))g_file_copy(source,target,G_FILE_COPY_NONE,NULL,NULL,NULL,&error);
                        }
                    }
                }
            } else if (g_str_equal(data->kind, "datestamp")) {
                g_autoptr(GDateTime) now = g_date_time_new_now_local();
                g_autoptr(GTimeZone) zone = g_time_zone_new_local();
                g_autoptr(GDateTime) when = *text ? g_date_time_new_from_iso8601(text, zone) : g_date_time_ref(now);
                if (!when) {
                    g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Use an ISO date and time, for example 2025-01-31T12:30:00.");
                } else {
                    struct timespec times[2] = {{.tv_nsec = UTIME_OMIT}, {.tv_sec = g_date_time_to_unix(when), .tv_nsec = g_date_time_get_microsecond(when) * 1000}};
                    if (utimensat(AT_FDCWD, path, times, AT_SYMLINK_NOFOLLOW) != 0)
                        g_set_error(&error, G_IO_ERROR, g_io_error_from_errno(errno), "DateStamp failed (filesystem timestamp support is required): %s", g_strerror(errno));
                }
            } else {
                gint argc = 0;
                g_auto(GStrv) args = NULL;
                g_autoptr(GPtrArray) argv = g_ptr_array_new();
                if (*text && !g_shell_parse_argv(text, &argc, &args, &error)) break;
                if (g_str_equal(data->kind, "execute")) g_ptr_array_add(argv, "/bin/sh");
                g_ptr_array_add(argv, path);
                for (gint j = 0; j < argc; j++) g_ptr_array_add(argv, args[j]);
                g_ptr_array_add(argv, NULL);
                g_autoptr(GFile) parent = g_file_get_parent(file);
                g_autofree char *cwd = parent ? g_file_get_path(parent) : NULL;
                g_spawn_async(cwd, (char **)argv->pdata, NULL, 0, NULL, NULL, NULL, &error);
            }
            if (error) break;
            done++;
        }
        if (error) alert(ctx, "Command stopped", error->message);
        else {
            g_autofree char *message = g_strdup_printf("%s: %u item(s) completed.", data->kind, done);
            status(ctx, message);
        }
        dopen_lister_refresh(ctx->active);
    }
finished:
    gtk_window_destroy(GTK_WINDOW(dialog));
    g_ptr_array_unref(data->files);
    g_free(data->kind);
    g_free(data);
}

static void
compat_request(DOpenOperationContext *ctx, const char *kind)
{
    g_autoptr(GPtrArray) files = dopen_lister_get_selected_files(ctx->active);
    gboolean metadata = g_str_equal(kind, "comment") || g_str_equal(kind, "datestamp") || g_str_equal(kind,"addicon");
    gboolean pattern=g_str_equal(kind,"select") || g_str_equal(kind,"filter") || g_str_equal(kind,"displayfilter");
    if (!pattern && (!files || files->len == 0 || (!metadata && files->len != 1))) {
        status(ctx, metadata ? "Select one or more items." : "Select exactly one local executable or script.");
        return;
    }
    if (metadata && !ensure_active_writable(ctx, kind)) return;
    if (g_str_equal(kind,"comment") || g_str_equal(kind,"datestamp")){
        g_autoptr(GError) err=NULL;
        g_autoptr(GPtrArray) work=filtered_workset(files,dopen_lister_get_operation_filter(ctx->active),&err);
        if(!work || !work->len){status(ctx,err?err->message:"No items match the operation filter.");return;}
        g_ptr_array_unref(g_steal_pointer(&files));files=g_steal_pointer(&work);
    }
    GtkWidget *dialog = gtk_dialog_new_with_buttons(kind, ctx->window,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "Cancel", GTK_RESPONSE_CANCEL,
        "Apply", GTK_RESPONSE_OK, NULL);
    GtkWidget *entry = gtk_entry_new();
    GtkWidget *label = gtk_label_new(pattern ? (g_str_equal(kind,"filter") ?
        "Operation filter: matching files in selected drawers (Copy/Move, Hunt/Search, Protect, DateStamp, Comment, Sizes). Blank clears. #?, *, ?, (a|b)." :
        g_str_equal(kind,"displayfilter") ? "Display filter only (drawers remain visible). Blank clears. #?, *, ?, (a|b)." :
        "Select files by pattern: #?, *, ?, (a|b).") : g_str_equal(kind, "comment") ? "Amiga comment (blank clears):" :
        g_str_equal(kind,"addicon") ? "Absolute path to a compatible Workbench .info template (existing icons are never replaced):" :
        g_str_equal(kind, "datestamp") ? "ISO date/time (blank uses now):" :
        g_str_equal(kind, "execute") ? "Shell script arguments (quoted arguments supported):" : "Executable arguments (quoted arguments supported):");
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_box_append(GTK_BOX(area), label);
    gtk_label_set_wrap(GTK_LABEL(label),TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog),520,-1);
    gtk_box_append(GTK_BOX(area), entry);
    if(g_str_equal(kind,"filter")){
        const char *old=dopen_lister_get_operation_filter(ctx->active);
        gtk_editable_set_text(GTK_EDITABLE(entry),old?old:"");
    }
    CompatRequest *data = g_new0(CompatRequest, 1);
    data->ctx = ctx; data->entry = entry; data->kind = g_strdup(kind); data->files = g_steal_pointer(&files);
    g_signal_connect(dialog, "response", G_CALLBACK(compat_request_response), data);
    gtk_window_present(GTK_WINDOW(dialog));
}

static void
compat_read(DOpenOperationContext *ctx, gboolean hex)
{
    g_autoptr(GPtrArray) files = dopen_lister_get_selected_files(ctx->active);
    g_autoptr(GError) error = NULL;
    if (!files || files->len != 1) { status(ctx, "Select exactly one file to read."); return; }
    GFile *file = g_ptr_array_index(files, 0);
    g_autoptr(GFileInputStream) stream = g_file_read(file, NULL, &error);
    if (!stream) { alert(ctx, "Read failed", error->message); return; }
    /* A bounded reader prevents a large/binary file from exhausting the UI. */
    g_autofree char *bytes = g_malloc(1024 * 1024 + 1);
    gsize length = 0;
    if (!g_input_stream_read_all(G_INPUT_STREAM(stream), bytes, 1024 * 1024, &length, NULL, &error)) {
        alert(ctx, "Read failed", error->message); return;
    }
    bytes[length] = 0;
    GString *text = g_string_new(NULL);
    if (hex) {
        for (gsize i = 0; i < length; i += 16) {
            g_string_append_printf(text, "%08" G_GSIZE_MODIFIER "x  ", i);
            for (gsize j = 0; j < 16; j++) {
                if (i + j < length) g_string_append_printf(text, "%02x ", (guchar)bytes[i+j]);
                else g_string_append(text, "   ");
            }
            g_string_append(text, " ");
            for (gsize j = i; j < MIN(i+16, length); j++) g_string_append_c(text, g_ascii_isprint(bytes[j]) ? bytes[j] : '.');
            g_string_append_c(text, '\n');
        }
    } else {
        g_autofree char *valid = g_utf8_make_valid(bytes, length);
        g_string_append(text, valid);
    }
    if (length == 1024 * 1024) g_string_append(text, "\n[Display limited to first 1 MiB]\n");
    GtkWidget *window = gtk_window_new(), *scroll = gtk_scrolled_window_new(), *view = gtk_text_view_new();
    g_autofree char *title = g_file_get_basename(file);
    gtk_window_set_title(GTK_WINDOW(window), title);
    gtk_window_set_transient_for(GTK_WINDOW(window), ctx->window);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 800, 600);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), text->str, text->len);
    g_string_free(text, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
    gtk_window_set_child(GTK_WINDOW(window), scroll);
    gtk_window_present(GTK_WINDOW(window));
}

static void
do_refresh(DOpenOperationContext *ctx)
{
    dopen_lister_refresh(ctx->source);
    dopen_lister_refresh(ctx->destination);
    status(ctx, "Listers refreshed.");
}

static void clipboard_copy(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) files=dopen_lister_get_selected_files(ctx->active);
    if(!files || !files->len)return;
    if(dopen_lister_is_archive_view(ctx->active)) {
        status(ctx,"Copy archive contents directly to the other lister.");return;
    }
    GdkFileList *list=gdk_file_list_new_from_array((GFile **)files->pdata,files->len);
    GdkClipboard *clipboard=gtk_widget_get_clipboard(GTK_WIDGET(ctx->window));
    GValue value=G_VALUE_INIT;
    g_value_init(&value,GDK_TYPE_FILE_LIST);
    g_value_take_boxed(&value,list);
    gdk_clipboard_set_value(clipboard,&value);
    g_value_unset(&value);
    status(ctx,"Files copied to clipboard.");
}

typedef struct {DOpenOperationContext *ctx; DOpenLister *lister; GFile *directory; GtkWindow *window;} PasteData;
static void clipboard_paste_done(GObject *object,GAsyncResult *result,gpointer opaque)
{
    PasteData *data=opaque;
    DOpenOperationContext *ctx=data->ctx;
    g_autoptr(GError) error=NULL;
    const GValue *value=gdk_clipboard_read_value_finish(GDK_CLIPBOARD(object),result,&error);
    if(!gtk_widget_get_visible(GTK_WIDGET(data->window))) {
        g_object_unref(data->directory);g_object_unref(data->window);g_free(data);
        return;
    }
    g_autoptr(GFile) current=dopen_lister_get_current_dir(data->lister);
    if(!value || !current || !g_file_equal(current,data->directory) || dopen_lister_is_read_only(data->lister)) {
        status(ctx,error?"Clipboard does not contain available files.":"Paste cancelled: destination changed or is read-only.");
    } else {
        GdkFileList *list=g_value_get_boxed(value);
        ConflictState conflicts={0};
        UndoEntry *undo=undo_entry_new("Paste");
        guint done=0;
        for(GSList *p=gdk_file_list_get_files(list);p;p=p->next) {
            TransferResult outcome=transfer_one(ctx,G_FILE(p->data),current,FALSE,FALSE,
                                                   "Paste conflict",&conflicts,undo,&error);
            if(outcome==TRANSFER_DONE)done++;
            else if(outcome!=TRANSFER_SKIPPED)break;
        }
        remember_undo_entry(ctx,undo);
        dopen_lister_refresh(ctx->source);
        dopen_lister_refresh(ctx->destination);
        if(error)alert(ctx,"Paste stopped",error->message);
        else {g_autofree char *message=g_strdup_printf("Pasted %u item(s).",done);status(ctx,message);}
    }
    g_object_unref(data->directory);
    g_object_unref(data->window);
    g_free(data);
}

static void clipboard_paste(DOpenOperationContext *ctx)
{
    if(!ensure_active_writable(ctx,"Paste"))return;
    GFile *directory=dopen_lister_get_current_dir(ctx->active);
    if(!directory)return;
    PasteData *data=g_new0(PasteData,1);
    data->ctx=ctx;data->lister=ctx->active;data->directory=directory;
    data->window=g_object_ref(ctx->window);
    gdk_clipboard_read_value_async(gtk_widget_get_clipboard(GTK_WIDGET(ctx->window)),
                                    GDK_TYPE_FILE_LIST,G_PRIORITY_DEFAULT,NULL,
                                    clipboard_paste_done,data);
}

typedef struct { DOpenOperationContext *ctx; GFile *archive; GtkWindow *window; } AddLhaData;
static void add_lha_response(GtkNativeDialog *dialog,int response,gpointer opaque)
{
    AddLhaData *data=opaque;
    DOpenOperationContext *ctx=data->ctx;
    if(response==GTK_RESPONSE_ACCEPT && gtk_widget_get_visible(GTK_WIDGET(data->window))) {
        g_autoptr(GError) error=NULL;
        g_autofree char *path=g_file_get_path(data->archive);
        g_autofree char *helper=g_find_program_in_path("dopen-lha-helper");
        g_autoptr(GListModel) files=gtk_file_chooser_get_files(GTK_FILE_CHOOSER(dialog));
        g_autoptr(GPtrArray) argv=g_ptr_array_new_with_free_func(g_free);
        gboolean valid=path && helper && operation_check_file(data->archive,&error);
        g_ptr_array_add(argv,g_strdup(helper));
        g_ptr_array_add(argv,g_strdup("add"));
        g_ptr_array_add(argv,g_strdup(path));
        g_ptr_array_add(argv,g_strdup("compress"));
        for(guint i=0;valid && i<g_list_model_get_n_items(files);i++) {
            g_autoptr(GFile) file=g_list_model_get_item(files,i);
            char *member=g_file_get_path(file);
            if(!member || !operation_check_file(file,&error)){g_free(member);valid=FALSE;break;}
            g_ptr_array_add(argv,member);
        }
        g_ptr_array_add(argv,NULL);
        if(valid && g_list_model_get_n_items(files) && run_sync(ctx,NULL,(char **)argv->pdata,"Could not add to LHA",NULL)) {
            dopen_lister_refresh(ctx->source);dopen_lister_refresh(ctx->destination);
            status(ctx,"Archive updated and verified.");
        } else if(!valid) alert(ctx,"Could not add to LHA",error?error->message:"Local files and the LHA helper are required.");
    }
    gtk_native_dialog_destroy(dialog);
    g_object_unref(dialog);
    g_object_unref(data->archive);g_object_unref(data->window);g_free(data);
}

static void add_lha(DOpenOperationContext *ctx)
{
    g_autoptr(GPtrArray) selected=dopen_lister_get_selected_files(ctx->active);
    if(!ensure_active_writable(ctx,"Add to LHA") || !selected || selected->len!=1 ||
       !dopen_is_lha_file(g_ptr_array_index(selected,0)))return;
    GtkFileChooserNative *chooser=gtk_file_chooser_native_new("Add files to LHA archive",ctx->window,
        GTK_FILE_CHOOSER_ACTION_OPEN,"Add files","Cancel");
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(chooser),TRUE);
    g_autoptr(GFile) other=dopen_lister_get_current_dir(other_lister(ctx));
    if(other)gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(chooser),other,NULL);
    gtk_native_dialog_set_modal(GTK_NATIVE_DIALOG(chooser),TRUE);
    AddLhaData *data=g_new0(AddLhaData,1);
    data->ctx=ctx;data->archive=g_object_ref(g_ptr_array_index(selected,0));
    data->window=g_object_ref(ctx->window);
    g_signal_connect(chooser,"response",G_CALLBACK(add_lha_response),data);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(chooser));
}

void
dopen_operation_run(const char *command, DOpenOperationContext *ctx)
{
    if (command == NULL || ctx == NULL || ctx->active == NULL)
        return;
    g_autoptr(GFile) active_dir=dopen_lister_get_current_dir(ctx->active);
    g_autoptr(GError) mount_error=NULL;
    if(active_dir && operation_is_cloud(active_dir) && !operation_check_file(active_dir,&mount_error)){
        dopen_lister_refresh(ctx->active);
        status(ctx,mount_error->message);
        return;
    }

    if (g_str_equal(command, "copy"))
        do_copy_move(ctx, FALSE);
    else if (g_str_equal(command, "move"))
        do_copy_move(ctx, TRUE);
    else if (g_str_equal(command,"checkfit") || g_str_equal(command,"getsizes"))
        compat_sizes(ctx,g_str_equal(command,"checkfit"));
    else if (g_str_equal(command,"select") || g_str_equal(command,"filter") || g_str_equal(command,"displayfilter"))
        compat_request(ctx,command);
    else if (g_str_equal(command, "copyas") || g_str_equal(command, "moveas") || g_str_equal(command, "clone"))
        show_text_dialog(ctx, "Destination name", command);
    else if (g_str_equal(command, "duplicate"))
        do_duplicate(ctx);
    else if (g_str_equal(command, "link"))
        do_link(ctx);
    else if (g_str_equal(command, "assign"))
        do_assign(ctx);
    else if (g_str_equal(command, "openopposite"))
        do_open_opposite(ctx);
    else if (g_str_equal(command, "rename"))
        show_text_dialog(ctx, "Rename selected items", "rename");
    else if (g_str_equal(command, "delete"))
        do_trash(ctx);
    else if (g_str_equal(command, "undo"))
        do_undo(ctx);
    else if (g_str_equal(command, "restore"))
        do_restore(ctx);
    else if (g_str_equal(command, "mkdir"))
        show_text_dialog(ctx, "New directory", "drawer");
    else if (g_str_equal(command, "newfile"))
        show_text_dialog(ctx, "New empty file", "file");
    else if (g_str_equal(command,"newtext"))
        show_text_dialog(ctx,"New text document","text");
    else if (g_str_equal(command,"newdocx"))
        show_text_dialog(ctx,"New Word document","docx");
    else if (g_str_equal(command,"newodt"))
        show_text_dialog(ctx,"New OpenDocument text","odt");
    else if (g_str_equal(command,"newarchive"))
        show_text_dialog(ctx,"New empty archive (.lha, .zip, .tar.gz)","newarchive");
    else if (g_str_equal(command,"clipboardcopy"))
        clipboard_copy(ctx);
    else if (g_str_equal(command,"clipboardpaste"))
        clipboard_paste(ctx);
    else if (g_str_equal(command,"createarchive"))
        show_create_archive_dialog(ctx);
    else if (g_str_equal(command,"addlha"))
        add_lha(ctx);
    else if (g_str_equal(command,"contextextracthere") || g_str_equal(command,"contextextract") || g_str_equal(command,"extractdrawer")) {
        g_autoptr(GPtrArray) selected=dopen_lister_get_selected_files(ctx->active);
        if(selected && selected->len)show_extract_dialog(ctx,selected,
            g_str_equal(command,"contextextract")?ARCHIVE_DESTINATION_OPPOSITE:ARCHIVE_DESTINATION_CURRENT,
            g_str_equal(command,"extractdrawer"));
    }
    else if (g_str_equal(command, "open"))
        launch_default(ctx);
    else if (g_str_equal(command, "openwith"))
        do_open_with(ctx);
    else if (g_str_equal(command, "edit"))
        launch_editor(ctx);
    else if (g_str_equal(command, "run") || g_str_equal(command, "execute") ||
             g_str_equal(command, "comment") || g_str_equal(command, "datestamp") || g_str_equal(command,"addicon"))
        compat_request(ctx, command);
    else if (g_str_equal(command, "runlegacy"))
        execute_selected(ctx);
    else if (g_str_equal(command, "read") || g_str_equal(command, "ansiread") || g_str_equal(command, "hexread"))
        compat_read(ctx, g_str_equal(command, "hexread"));
    else if (g_str_equal(command,"loopplay")) {
        g_autoptr(GPtrArray) files=dopen_lister_get_selected_files(ctx->active);
        g_autofree char *player=g_find_program_in_path("ffplay");
        if(!player || !files || files->len!=1){status(ctx,"Loop Play requires ffplay (FFmpeg) and one selected media file.");return;}
        GFile *file=g_ptr_array_index(files,0);
        g_autofree char *path=g_file_get_path(file);g_autoptr(GError) error=NULL;
        if(!path || !operation_check_file(file,&error)){status(ctx,"Media file unavailable.");return;}
        char *argv[]={player,"-loop","0",path,NULL};
        if(!g_spawn_async(NULL,argv,NULL,0,NULL,NULL,NULL,&error))alert(ctx,"Loop Play",error->message);
    } else if (g_str_equal(command, "show") || g_str_equal(command, "play")) {
        launch_default(ctx);
    }
    else if (g_str_equal(command, "terminal"))
        do_terminal(ctx);
    else if (g_str_equal(command, "info"))
        do_info(ctx);
    else if (g_str_equal(command, "protect"))
        do_protect(ctx);
    else if (g_str_equal(command, "tooltypes") || g_str_equal(command, "iconinfo"))
        do_tooltypes(ctx);
    else if (g_str_equal(command, "selectall"))
        dopen_lister_select_all(ctx->active);
    else if (g_str_equal(command, "selectnone"))
        dopen_lister_select_none(ctx->active);
    else if (g_str_equal(command, "invert"))
        dopen_lister_invert_selection(ctx->active);
    else if (g_str_equal(command, "checksum"))
        do_checksum(ctx);
    else if (g_str_equal(command, "compare"))
        do_compare(ctx);
    else if (g_str_equal(command, "syncpreview"))
        do_sync_preview(ctx);
    else if (g_str_equal(command, "print"))
        do_print(ctx);
    else if (g_str_equal(command, "archive"))
        do_archive_actions(ctx);
    else if (g_str_equal(command, "image")) {
        if (ctx->image_actions_func != NULL)
            ctx->image_actions_func(ctx->active, ctx->image_actions_data);
        else
            status(ctx, "PFS3 image support is unavailable.");
    }
    else if (g_str_equal(command, "extract"))
        do_archive_read(ctx, "extract", FALSE);
    else if (g_str_equal(command, "extracthere"))
        do_archive_read(ctx, "extract", TRUE);
    else if (g_str_equal(command, "testarc"))
        do_archive_read(ctx, "test", FALSE);
    else if (g_str_equal(command, "listarc"))
        do_archive_read(ctx, "list", FALSE);
    else if (g_str_equal(command, "makelha"))
        do_archive_make_lha(ctx);
    else if (g_str_equal(command, "makezip"))
        do_archive_make(ctx, TRUE);
    else if (g_str_equal(command, "maketgz"))
        do_archive_make(ctx, FALSE);
    else if (g_str_equal(command, "search") || g_str_equal(command, "hunt"))
        do_search(ctx, g_str_equal(command, "search"));
    else if (g_str_equal(command, "refresh"))
        do_refresh(ctx);
    else
        status(ctx, "This command is planned but not implemented yet.");
}

void
dopen_operation_context_clear(DOpenOperationContext *ctx)
{
    if (ctx == NULL)
        return;

    if (ctx->undo_history != NULL) {
        while (!g_queue_is_empty(ctx->undo_history))
            undo_entry_free(g_queue_pop_head(ctx->undo_history));
        g_queue_free(ctx->undo_history);
        ctx->undo_history = NULL;
    }

    if (ctx->undo_backup_root != NULL) {
        g_autoptr(GFile) root = g_file_new_for_path(ctx->undo_backup_root);
        delete_tree_file(root, NULL);
        g_clear_pointer(&ctx->undo_backup_root, g_free);
    }
}
