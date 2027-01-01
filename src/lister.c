/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L

#include "lister.h"

#include "amiga_bridge.h"
#include "cloud.h"
#include "pfs3_mount.h"

#include <gio/gio.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>


typedef struct {
    GFile *file;
    char *display_name;
    char *type_text;
    char *preview_path;
    GFileType type;
    goffset size;
    GIcon *icon;
    gboolean is_archive;
    gboolean is_pfs3_image;
    gboolean is_image_preview;
    guint64 modified_time;
} EntryData;

typedef enum {
    DOPEN_SORT_NAME_ASC,
    DOPEN_SORT_NAME_DESC,
    DOPEN_SORT_DATE_NEWEST,
    DOPEN_SORT_DATE_OLDEST,
    DOPEN_SORT_SIZE_LARGEST,
    DOPEN_SORT_SIZE_SMALLEST,
    DOPEN_SORT_TYPE_ASC
} DOpenSortMode;

struct _DOpenLister {
    GtkWidget *root;
    GtkWidget *path_entry;
    GtkWidget *back_button;
    GtkWidget *list_box;
    GtkWidget *scroller;
    GtkWidget *status_label;
    GFile *current_dir;

    /* A double-clicked archive is extracted into a private read-only view. */
    GFile *archive_file;
    GFile *archive_parent;
    GFile *archive_root;
    char *archive_temp_path;

    DOpenListerActiveFunc active_func;
    gpointer active_data;
    DOpenListerFileActivateFunc file_activate_func;
    gpointer file_activate_data;
    DOpenListerOppositeOpenFunc opposite_open_func;
    gpointer opposite_open_data;
    DOpenListerDropFilesFunc drop_files_func;
    gpointer drop_files_data;
    char *title;
    gboolean show_hidden;
    GFileMonitor *monitor;
    guint refresh_source_id;
    gboolean loading;
    GPtrArray *back_history; /* GFile refs */
    gboolean navigating_history;
    DOpenSortMode sort_mode;
    GtkWidget *sort_button;
    guint directory_count;
    guint file_count;
    guint64 free_bytes;
    gboolean have_free_space;
    char *summary_text;
    guint status_restore_id;

    /* Archive views are always read-only.  Other locations, including a
     * read-only PFS3 FUSE mount, are detected when the directory is loaded. */
    gboolean location_read_only;

    /* Buffered type-ahead filename navigation for this lister. */
    GString *typeahead_buffer;
    guint typeahead_reset_id;
    gboolean active;
};

static DOpenLister *drag_origin = NULL;

static void dopen_lister_load(DOpenLister *self);
static void mark_active(DOpenLister *self);

#define TYPEAHEAD_RESET_MS 1200

static gboolean
clear_typeahead_buffer(gpointer user_data)
{
    DOpenLister *self = user_data;

    self->typeahead_reset_id = 0;
    if (self->typeahead_buffer != NULL)
        g_string_truncate(self->typeahead_buffer, 0);
    return G_SOURCE_REMOVE;
}

static void
schedule_typeahead_reset(DOpenLister *self)
{
    if (self->typeahead_reset_id != 0)
        g_source_remove(self->typeahead_reset_id);
    self->typeahead_reset_id = g_timeout_add(TYPEAHEAD_RESET_MS,
                                             clear_typeahead_buffer,
                                             self);
}

static gboolean
filename_has_prefix(const char *filename, const char *typed)
{
    g_autofree char *folded_filename = NULL;
    g_autofree char *folded_typed = NULL;

    if (filename == NULL || typed == NULL || *typed == '\0')
        return FALSE;

    folded_filename = g_utf8_casefold(filename, -1);
    folded_typed = g_utf8_casefold(typed, -1);
    return g_str_has_prefix(folded_filename, folded_typed);
}

static void
scroll_row_to_top(DOpenLister *self, GtkWidget *row)
{
    graphene_rect_t bounds;
    GtkAdjustment *adjustment;
    double maximum;

    if (self->scroller == NULL || row == NULL ||
        !gtk_widget_compute_bounds(row, self->list_box, &bounds))
        return;

    adjustment = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(self->scroller));
    maximum = MAX(gtk_adjustment_get_lower(adjustment),
                  gtk_adjustment_get_upper(adjustment) -
                  gtk_adjustment_get_page_size(adjustment));
    gtk_adjustment_set_value(adjustment,
                             CLAMP((double)bounds.origin.y,
                                   gtk_adjustment_get_lower(adjustment),
                                   maximum));
}

static void
select_typeahead_match(DOpenLister *self)
{
    GtkWidget *row;

    for (row = gtk_widget_get_first_child(self->list_box);
         row != NULL;
         row = gtk_widget_get_next_sibling(row)) {
        const char *filename = g_object_get_data(G_OBJECT(row),
                                                 "dopen-display-name");
        if (!filename_has_prefix(filename, self->typeahead_buffer->str))
            continue;

        gtk_list_box_unselect_all(GTK_LIST_BOX(self->list_box));
        gtk_list_box_select_row(GTK_LIST_BOX(self->list_box),
                                GTK_LIST_BOX_ROW(row));
        gtk_widget_grab_focus(row);
        scroll_row_to_top(self, row);
        return;
    }
}

static gboolean
on_typeahead_key_pressed(GtkEventControllerKey *controller,
                         guint keyval,
                         guint keycode,
                         GdkModifierType state,
                         gpointer user_data)
{
    DOpenLister *self = user_data;
    GtkRoot *root;
    GtkWidget *focus;
    gunichar character;
    char utf8[7] = { 0 };

    (void)controller;
    (void)keycode;

    if (!self->active || self->loading)
        return FALSE;

    root = gtk_widget_get_root(self->root);
    focus = root != NULL ? gtk_root_get_focus(root) : NULL;
    if (focus != NULL && GTK_IS_EDITABLE(focus))
        return FALSE;

    if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) != 0)
        return FALSE;

    if (keyval == GDK_KEY_Escape) {
        if (self->typeahead_buffer->len == 0)
            return FALSE;
        g_string_truncate(self->typeahead_buffer, 0);
        if (self->typeahead_reset_id != 0) {
            g_source_remove(self->typeahead_reset_id);
            self->typeahead_reset_id = 0;
        }
        return TRUE;
    }

    if (keyval == GDK_KEY_BackSpace) {
        char *previous;

        if (self->typeahead_buffer->len == 0)
            return FALSE;
        previous = g_utf8_find_prev_char(self->typeahead_buffer->str,
                                         self->typeahead_buffer->str +
                                         self->typeahead_buffer->len);
        if (previous != NULL)
            g_string_truncate(self->typeahead_buffer,
                              (gsize)(previous - self->typeahead_buffer->str));
        if (self->typeahead_buffer->len > 0)
            select_typeahead_match(self);
        schedule_typeahead_reset(self);
        return TRUE;
    }

    character = gdk_keyval_to_unicode(keyval);
    if (character == 0 || !g_unichar_isprint(character))
        return FALSE;

    utf8[g_unichar_to_utf8(character, utf8)] = '\0';
    g_string_append(self->typeahead_buffer, utf8);
    select_typeahead_match(self);
    schedule_typeahead_reset(self);
    return TRUE;
}

static void
update_back_button(DOpenLister *self)
{
    if (self->back_button != NULL)
        gtk_widget_set_sensitive(self->back_button,
                                 self->back_history != NULL &&
                                 self->back_history->len > 0);
}

static void
push_current_to_back_history(DOpenLister *self)
{
    if (self->navigating_history ||
        self->current_dir == NULL ||
        self->archive_root != NULL)
        return;

    if (self->back_history == NULL)
        self->back_history = g_ptr_array_new_with_free_func(g_object_unref);

    if (self->back_history->len > 0) {
        GFile *last = g_ptr_array_index(self->back_history,
                                        self->back_history->len - 1);
        if (g_file_equal(last, self->current_dir))
            return;
    }

    g_ptr_array_add(self->back_history, g_object_ref(self->current_dir));
    update_back_button(self);
}


static gboolean
name_is_uaem_sidecar(const char *name)
{
    g_autofree char *lower = name != NULL ? g_ascii_strdown(name, -1) : NULL;
    return lower != NULL && g_str_has_suffix(lower, ".uaem");
}

static gboolean
content_type_is_image(const char *content_type)
{
    g_autofree char *mime_type = NULL;

    if (content_type == NULL)
        return FALSE;

    mime_type = g_content_type_get_mime_type(content_type);
    return mime_type != NULL && g_str_has_prefix(mime_type, "image/");
}

static gboolean
run_scheduled_refresh(gpointer user_data)
{
    DOpenLister *self = user_data;

    self->refresh_source_id = 0;
    dopen_lister_load(self);
    return G_SOURCE_REMOVE;
}

static void
schedule_refresh(DOpenLister *self)
{
    if (self->status_restore_id != 0) {
        g_source_remove(self->status_restore_id);
        self->status_restore_id = 0;
    }
    if (self->refresh_source_id != 0)
        g_source_remove(self->refresh_source_id);
    self->refresh_source_id = g_timeout_add(180,
                                            run_scheduled_refresh,
                                            self);
}

static void
on_directory_changed(GFileMonitor *monitor,
                     GFile *file,
                     GFile *other_file,
                     GFileMonitorEvent event_type,
                     gpointer user_data)
{
    DOpenLister *self = user_data;

    (void)monitor;
    (void)file;
    (void)other_file;
    (void)event_type;
    schedule_refresh(self);
}

static void
update_directory_monitor(DOpenLister *self)
{
    g_autoptr(GError) error = NULL;

    if (self->monitor != NULL) {
        g_file_monitor_cancel(self->monitor);
        g_clear_object(&self->monitor);
    }
    if (self->refresh_source_id != 0) {
        g_source_remove(self->refresh_source_id);
        self->refresh_source_id = 0;
    }
    if (self->current_dir == NULL)
        return;

    self->monitor = g_file_monitor_directory(self->current_dir,
                                             G_FILE_MONITOR_WATCH_MOVES,
                                             NULL,
                                             &error);
    if (self->monitor != NULL) {
        g_signal_connect(self->monitor,
                         "changed",
                         G_CALLBACK(on_directory_changed),
                         self);
    }
}

static void
remove_tree_path(const char *path)
{
    g_autoptr(GDir) directory = NULL;
    const char *name;
    struct stat file_status;

    if (path == NULL)
        return;

    /* g_file_test(..., G_FILE_TEST_IS_DIR) follows symlinks.  Archive
     * extraction is untrusted input, so never recurse through a link that may
     * point outside DOpen's private temporary directory. */
    if (g_lstat(path, &file_status) != 0)
        return;

    if (!S_ISDIR(file_status.st_mode)) {
        (void)g_remove(path);
        return;
    }

    directory = g_dir_open(path, 0, NULL);
    if (directory != NULL) {
        while ((name = g_dir_read_name(directory)) != NULL) {
            g_autofree char *child = g_build_filename(path, name, NULL);
            remove_tree_path(child);
        }
    }
    g_rmdir(path);
}

static void
update_location_read_only(DOpenLister *self)
{
    g_autoptr(GFileInfo) info = NULL;

    self->location_read_only = self->archive_root != NULL;
    if (self->location_read_only || self->current_dir == NULL)
        return;

    info = g_file_query_info(self->current_dir,
                             G_FILE_ATTRIBUTE_FILESYSTEM_READONLY "," \
                             G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE,
                             G_FILE_QUERY_INFO_NONE,
                             NULL,
                             NULL);
    if (info == NULL)
        return;

    if ((g_file_info_has_attribute(info,
                                   G_FILE_ATTRIBUTE_FILESYSTEM_READONLY) &&
         g_file_info_get_attribute_boolean(info,
                                           G_FILE_ATTRIBUTE_FILESYSTEM_READONLY)) ||
        (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE) &&
         !g_file_info_get_attribute_boolean(info,
                                            G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE)))
        self->location_read_only = TRUE;
}

static void
clear_archive_view(DOpenLister *self)
{
    g_clear_object(&self->archive_file);
    g_clear_object(&self->archive_parent);
    g_clear_object(&self->archive_root);
    if (self->archive_temp_path != NULL)
        remove_tree_path(self->archive_temp_path);
    g_clear_pointer(&self->archive_temp_path, g_free);
}

static void
entry_data_free(EntryData *entry)
{
    if (entry == NULL)
        return;

    g_clear_object(&entry->file);
    g_clear_object(&entry->icon);
    g_free(entry->display_name);
    g_free(entry->type_text);
    g_free(entry->preview_path);
    g_free(entry);
}

static gint
compare_names(const EntryData *entry_a, const EntryData *entry_b)
{
    return g_utf8_collate(entry_a->display_name, entry_b->display_name);
}

static gint
entry_data_compare(gconstpointer a, gconstpointer b, gpointer user_data)
{
    const EntryData *entry_a = *(EntryData * const *)a;
    const EntryData *entry_b = *(EntryData * const *)b;
    const DOpenLister *self = user_data;
    const gboolean a_is_dir = entry_a->type == G_FILE_TYPE_DIRECTORY;
    const gboolean b_is_dir = entry_b->type == G_FILE_TYPE_DIRECTORY;
    gint result = 0;

    /* Drawers always stay above files, regardless of the selected sort. */
    if (a_is_dir != b_is_dir)
        return a_is_dir ? -1 : 1;

    switch (self->sort_mode) {
    case DOPEN_SORT_NAME_DESC:
        result = -compare_names(entry_a, entry_b);
        break;
    case DOPEN_SORT_DATE_NEWEST:
        result = entry_a->modified_time < entry_b->modified_time ? 1 :
                 entry_a->modified_time > entry_b->modified_time ? -1 : 0;
        break;
    case DOPEN_SORT_DATE_OLDEST:
        result = entry_a->modified_time < entry_b->modified_time ? -1 :
                 entry_a->modified_time > entry_b->modified_time ? 1 : 0;
        break;
    case DOPEN_SORT_SIZE_LARGEST:
        result = entry_a->size < entry_b->size ? 1 :
                 entry_a->size > entry_b->size ? -1 : 0;
        break;
    case DOPEN_SORT_SIZE_SMALLEST:
        result = entry_a->size < entry_b->size ? -1 :
                 entry_a->size > entry_b->size ? 1 : 0;
        break;
    case DOPEN_SORT_TYPE_ASC:
        result = g_utf8_collate(entry_a->type_text != NULL ? entry_a->type_text : "",
                                entry_b->type_text != NULL ? entry_b->type_text : "");
        break;
    case DOPEN_SORT_NAME_ASC:
    default:
        result = compare_names(entry_a, entry_b);
        break;
    }

    /* Stable, predictable tie-breaker. */
    return result != 0 ? result : compare_names(entry_a, entry_b);
}

static const char *
sort_mode_label(DOpenSortMode mode)
{
    switch (mode) {
    case DOPEN_SORT_NAME_DESC: return "Name Z–A";
    case DOPEN_SORT_DATE_NEWEST: return "Date — newest first";
    case DOPEN_SORT_DATE_OLDEST: return "Date — oldest first";
    case DOPEN_SORT_SIZE_LARGEST: return "Size — largest first";
    case DOPEN_SORT_SIZE_SMALLEST: return "Size — smallest first";
    case DOPEN_SORT_TYPE_ASC: return "Type A–Z";
    case DOPEN_SORT_NAME_ASC:
    default: return "Name A–Z";
    }
}

static void
on_sort_selected(GtkButton *button, gpointer user_data)
{
    DOpenLister *self = user_data;
    DOpenSortMode mode = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(button), "dopen-sort-mode"));

    self->sort_mode = mode;
    gtk_widget_set_tooltip_text(self->sort_button, sort_mode_label(mode));
    gtk_menu_button_popdown(GTK_MENU_BUTTON(self->sort_button));
    mark_active(self);
    dopen_lister_load(self);
}

static GtkWidget *
make_sort_popover(DOpenLister *self)
{
    static const struct {
        const char *label;
        DOpenSortMode mode;
    } choices[] = {
        { "Name A–Z", DOPEN_SORT_NAME_ASC },
        { "Name Z–A", DOPEN_SORT_NAME_DESC },
        { "Date — newest first", DOPEN_SORT_DATE_NEWEST },
        { "Date — oldest first", DOPEN_SORT_DATE_OLDEST },
        { "Size — largest first", DOPEN_SORT_SIZE_LARGEST },
        { "Size — smallest first", DOPEN_SORT_SIZE_SMALLEST },
        { "Type A–Z", DOPEN_SORT_TYPE_ASC },
    };
    GtkWidget *popover = gtk_popover_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);

    gtk_widget_set_margin_start(box, 6);
    gtk_widget_set_margin_end(box, 6);
    gtk_widget_set_margin_top(box, 6);
    gtk_widget_set_margin_bottom(box, 6);

    for (guint i = 0; i < G_N_ELEMENTS(choices); i++) {
        GtkWidget *button = gtk_button_new_with_label(choices[i].label);
        gtk_widget_set_halign(button, GTK_ALIGN_FILL);
        gtk_widget_add_css_class(button, "flat");
        g_object_set_data(G_OBJECT(button),
                          "dopen-sort-mode",
                          GINT_TO_POINTER(choices[i].mode));
        g_signal_connect(button, "clicked", G_CALLBACK(on_sort_selected), self);
        gtk_box_append(GTK_BOX(box), button);
    }

    gtk_popover_set_child(GTK_POPOVER(popover), box);
    return popover;
}

static gboolean
restore_summary_status(gpointer user_data)
{
    DOpenLister *self = user_data;
    self->status_restore_id = 0;
    gtk_label_set_text(GTK_LABEL(self->status_label),
                       self->summary_text != NULL ? self->summary_text : "");
    return G_SOURCE_REMOVE;
}

static void
update_summary_status(DOpenLister *self)
{
    GList *rows;
    guint selected_count = 0;
    guint64 selected_bytes = 0;
    g_autofree char *selected_size = NULL;
    g_autofree char *free_size = NULL;
    g_autoptr(GString) summary = g_string_new(NULL);

    if (self->archive_root != NULL)
        g_string_append(summary, "Read-only archive view — ");
    g_string_append_printf(summary,
                           "%u dirs, %u files",
                           self->directory_count,
                           self->file_count);

    rows = gtk_list_box_get_selected_rows(GTK_LIST_BOX(self->list_box));
    for (GList *node = rows; node != NULL; node = node->next) {
        GtkWidget *row = node->data;
        guint64 *size = g_object_get_data(G_OBJECT(row), "dopen-entry-size");
        gboolean is_directory = GPOINTER_TO_INT(
            g_object_get_data(G_OBJECT(row), "ami-is-directory"));
        selected_count++;
        if (!is_directory && size != NULL)
            selected_bytes += *size;
    }
    g_list_free(rows);

    if (selected_count > 0) {
        selected_size = g_format_size_full(selected_bytes, G_FORMAT_SIZE_IEC_UNITS);
        g_string_append_printf(summary,
                               " | %u selected, %s",
                               selected_count,
                               selected_size);
    }

    if (self->have_free_space) {
        free_size = g_format_size_full(self->free_bytes, G_FORMAT_SIZE_IEC_UNITS);
        g_string_append_printf(summary, " | %s free", free_size);
    }
    if (self->archive_root != NULL)
        g_string_append(summary, " | copy items out to edit them");

    g_free(self->summary_text);
    self->summary_text = g_string_free(g_steal_pointer(&summary), FALSE);
    if (self->status_restore_id == 0)
        gtk_label_set_text(GTK_LABEL(self->status_label), self->summary_text);
}

static void
on_selection_changed(GtkListBox *box, gpointer user_data)
{
    DOpenLister *self = user_data;
    (void)box;
    if (!self->loading)
        update_summary_status(self);
}

void
dopen_lister_set_status(DOpenLister *self, const char *message)
{
    g_return_if_fail(self != NULL);

    if (self->status_restore_id != 0) {
        g_source_remove(self->status_restore_id);
        self->status_restore_id = 0;
    }
    if (message == NULL || *message == '\0') {
        gtk_label_set_text(GTK_LABEL(self->status_label),
                           self->summary_text != NULL ? self->summary_text : "");
        return;
    }

    gtk_label_set_text(GTK_LABEL(self->status_label), message);
    if (self->summary_text != NULL) {
        self->status_restore_id = g_timeout_add_seconds(4,
                                                       restore_summary_status,
                                                       self);
    }
}

static void
mark_active(DOpenLister *self)
{
    if (self->active_func != NULL)
        self->active_func(self, self->active_data);
}

static void
on_lister_pressed(GtkGestureClick *gesture,
                  int n_press,
                  double x,
                  double y,
                  gpointer user_data)
{
    (void)gesture;
    (void)n_press;
    (void)x;
    (void)y;
    mark_active(user_data);
}


static void
on_list_secondary_pressed(GtkGestureClick *gesture,
                          int n_press,
                          double x,
                          double y,
                          gpointer user_data)
{
    DOpenLister *self = user_data;
    GtkListBoxRow *row;
    GFile *file;
    gboolean is_directory;
    gboolean is_archive;
    gboolean is_pfs3_image;

    (void)n_press;
    (void)x;
    row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(self->list_box), (int)y);
    if (row == NULL)
        return;

    mark_active(self);
    if (!gtk_list_box_row_is_selected(row)) {
        gtk_list_box_unselect_all(GTK_LIST_BOX(self->list_box));
        gtk_list_box_select_row(GTK_LIST_BOX(self->list_box), row);
    }

    file = g_object_get_data(G_OBJECT(row), "ami-file");
    is_directory = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "ami-is-directory"));
    is_archive = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "dopen-is-archive"));
    is_pfs3_image = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "dopen-is-pfs3-image"));

    if (file != NULL && (is_directory || is_archive || is_pfs3_image) &&
        self->opposite_open_func != NULL) {
        self->opposite_open_func(self,
                                 file,
                                 self->opposite_open_data);
        gtk_gesture_set_state(GTK_GESTURE(gesture),
                              GTK_EVENT_SEQUENCE_CLAIMED);
    }
}

static GdkContentProvider *
on_drag_prepare(GtkDragSource *source,
                double x,
                double y,
                gpointer user_data)
{
    (void)x;
    DOpenLister *self = user_data;
    GtkListBoxRow *row;
    g_autoptr(GPtrArray) files = NULL;
    g_autoptr(GString) payload = NULL;

    (void)source;
    row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(self->list_box), (int)y);
    if (row != NULL &&
        !gtk_list_box_row_is_selected(row)) {
        gtk_list_box_unselect_all(GTK_LIST_BOX(self->list_box));
        gtk_list_box_select_row(GTK_LIST_BOX(self->list_box), row);
    }

    files = dopen_lister_get_selected_files(self);
    if (files == NULL || files->len == 0)
        return NULL;

    payload = g_string_new("DOPEN-FILES\n");
    for (guint i = 0; i < files->len; i++) {
        GFile *file = g_ptr_array_index(files, i);
        g_autofree char *uri = g_file_get_uri(file);
        if (uri != NULL) {
            g_string_append(payload, uri);
            g_string_append_c(payload, '\n');
        }
    }

    /* Do not change a GtkDropTarget controller's propagation phase while a
     * drag is active. GTK may already have begun a drop event for that
     * controller; changing the phase mid-drag can re-enter drop handling and
     * abort in gtk_drop_begin_event(). Same-lister drops are rejected by the
     * motion/drop callbacks instead. */
    drag_origin = self;
    mark_active(self);
    return gdk_content_provider_new_typed(G_TYPE_STRING, payload->str);
}

static void
on_drag_end(GtkDragSource *source,
            GdkDrag *drag,
            gboolean delete_data,
            gpointer user_data)
{
    DOpenLister *self = user_data;
    (void)source;
    (void)drag;
    (void)delete_data;

    if (drag_origin == self)
        drag_origin = NULL;
}

DOpenLister *
dopen_lister_get_drag_origin(void)
{
    return drag_origin;
}

GdkDragAction
dopen_lister_drag_motion(DOpenLister *self, double local_y)
{
    GtkListBoxRow *row;
    gboolean is_directory;

    if (self == NULL || drag_origin == NULL || drag_origin == self)
        return 0;

    mark_active(self);
    row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(self->list_box), (int)local_y);
    if (row == NULL)
        return (dopen_lister_is_cloud(self) || dopen_lister_is_cloud(drag_origin))
            ? GDK_ACTION_COPY
            : GDK_ACTION_MOVE;

    is_directory = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "ami-is-directory"));
    if (is_directory) {
        gtk_list_box_unselect_all(GTK_LIST_BOX(self->list_box));
        gtk_list_box_select_row(GTK_LIST_BOX(self->list_box), row);
    }
    return (dopen_lister_is_cloud(self) || dopen_lister_is_cloud(drag_origin))
        ? GDK_ACTION_COPY
        : GDK_ACTION_MOVE;
}

gboolean
dopen_lister_drop_text(DOpenLister *self, const char *text, double local_y)
{
    g_auto(GStrv) lines = NULL;
    g_autoptr(GPtrArray) files = NULL;
    g_autoptr(GFile) destination = NULL;
    GtkListBoxRow *row;

    if (self == NULL || text == NULL || drag_origin == NULL || drag_origin == self)
        return FALSE;
    if (!g_str_has_prefix(text, "DOPEN-FILES\n"))
        return FALSE;

    files = g_ptr_array_new_with_free_func(g_object_unref);
    lines = g_strsplit(text + strlen("DOPEN-FILES\n"), "\n", -1);
    for (guint i = 0; lines[i] != NULL; i++) {
        if (*lines[i] == '\0')
            continue;
        g_ptr_array_add(files, g_file_new_for_uri(lines[i]));
    }
    if (files->len == 0)
        return FALSE;

    mark_active(self);
    row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(self->list_box), (int)local_y);
    if (row != NULL && GPOINTER_TO_INT(
            g_object_get_data(G_OBJECT(row), "ami-is-directory"))) {
        GFile *row_file = g_object_get_data(G_OBJECT(row), "ami-file");
        if (row_file != NULL)
            destination = g_object_ref(row_file);
    }
    if (destination == NULL)
        destination = dopen_lister_get_current_dir(self);

    if (self->drop_files_func == NULL)
        return FALSE;

    return self->drop_files_func(self,
                                 drag_origin,
                                 files,
                                 destination,
                                 !(dopen_lister_is_cloud(self) ||
                                   dopen_lister_is_cloud(drag_origin)),
                                 self->drop_files_data);
}

static void
clear_rows(GtkListBox *list_box)
{
    GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(list_box));

    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(list_box, child);
        child = next;
    }
}

static GtkWidget *
make_row(const EntryData *entry)
{
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *icon;
    GtkWidget *name_label;
    GtkWidget *size_label;
    GtkWidget *type_label;
    g_autofree char *size_text = NULL;

    gtk_widget_set_margin_start(box, 6);
    gtk_widget_set_margin_end(box, 6);
    gtk_widget_set_margin_top(box, 3);
    gtk_widget_set_margin_bottom(box, 3);

    if (entry->preview_path != NULL && entry->is_image_preview) {
        g_autoptr(GError) error = NULL;
        g_autoptr(GdkPixbuf) pixbuf = NULL;
        g_autoptr(GdkTexture) texture = NULL;

        /* Decode a genuinely small thumbnail. GtkPicture keeps the source
         * image's natural size in its measurements, which can make a lister
         * row expand to the full dimensions of a large JPEG/PNG. */
        pixbuf = gdk_pixbuf_new_from_file_at_scale(entry->preview_path,
                                                   20,
                                                   20,
                                                   TRUE,
                                                   &error);
        if (pixbuf != NULL) {
            texture = gdk_texture_new_for_pixbuf(pixbuf);
            icon = gtk_image_new_from_paintable(GDK_PAINTABLE(texture));
        } else {
            icon = gtk_image_new_from_icon_name("image-x-generic-symbolic");
        }
    } else if (entry->preview_path != NULL) {
        icon = gtk_image_new_from_file(entry->preview_path);
    } else if (entry->is_pfs3_image)
        icon = gtk_image_new_from_icon_name("drive-harddisk-symbolic");
    else if (entry->is_archive)
        icon = gtk_image_new_from_icon_name("package-x-generic-symbolic");
    else if (entry->icon != NULL)
        icon = gtk_image_new_from_gicon(entry->icon);
    else if (entry->type == G_FILE_TYPE_DIRECTORY)
        icon = gtk_image_new_from_icon_name("folder-symbolic");
    else
        icon = gtk_image_new_from_icon_name("text-x-generic-symbolic");

    if (GTK_IS_IMAGE(icon))
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 20);
    gtk_widget_set_size_request(icon, 22, 22);
    gtk_box_append(GTK_BOX(box), icon);

    name_label = gtk_label_new(entry->display_name);
    gtk_label_set_xalign(GTK_LABEL(name_label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(name_label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(name_label, TRUE);
    gtk_box_append(GTK_BOX(box), name_label);

    if (entry->type == G_FILE_TYPE_DIRECTORY)
        size_text = g_strdup("");
    else
        size_text = g_format_size_full((guint64)MAX(entry->size, 0),
                                       G_FORMAT_SIZE_IEC_UNITS);

    size_label = gtk_label_new(size_text);
    gtk_label_set_xalign(GTK_LABEL(size_label), 1.0f);
    gtk_widget_set_size_request(size_label, 90, -1);
    gtk_widget_add_css_class(size_label, "dim-label");
    gtk_box_append(GTK_BOX(box), size_label);

    type_label = gtk_label_new(entry->type_text != NULL
                                   ? entry->type_text
                                   : (entry->type == G_FILE_TYPE_DIRECTORY
                                          ? "Drawer"
                                          : "File"));
    gtk_label_set_xalign(GTK_LABEL(type_label), 0.0f);
    gtk_widget_set_size_request(type_label, 92, -1);
    gtk_widget_add_css_class(type_label, "dim-label");
    gtk_box_append(GTK_BOX(box), type_label);

    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), TRUE);

    g_object_set_data_full(G_OBJECT(row),
                           "ami-file",
                           g_object_ref(entry->file),
                           g_object_unref);
    g_object_set_data(G_OBJECT(row),
                      "ami-is-directory",
                      GINT_TO_POINTER(entry->type == G_FILE_TYPE_DIRECTORY));
    g_object_set_data(G_OBJECT(row),
                      "dopen-is-archive",
                      GINT_TO_POINTER(entry->is_archive));
    g_object_set_data(G_OBJECT(row),
                      "dopen-is-pfs3-image",
                      GINT_TO_POINTER(entry->is_pfs3_image));
    g_object_set_data_full(G_OBJECT(row),
                           "dopen-display-name",
                           g_strdup(entry->display_name),
                           g_free);
    {
        guint64 *stored_size = g_new(guint64, 1);
        *stored_size = (guint64)MAX(entry->size, 0);
        g_object_set_data_full(G_OBJECT(row),
                               "dopen-entry-size",
                               stored_size,
                               g_free);
    }

    return row;
}

static char *
archive_display_path(DOpenLister *self, GFile *directory)
{
    g_autofree char *archive_name = NULL;
    g_autofree char *relative = NULL;

    if (self->archive_file == NULL || self->archive_root == NULL)
        return NULL;

    archive_name = g_file_get_basename(self->archive_file);
    relative = g_file_get_relative_path(self->archive_root, directory);
    if (relative == NULL || *relative == '\0')
        return g_strdup_printf("%s:", archive_name != NULL ? archive_name : "archive");
    return g_strdup_printf("%s:/%s",
                           archive_name != NULL ? archive_name : "archive",
                           relative);
}

static gboolean
open_directory_file_internal(DOpenLister *self,
                             GFile *directory,
                             gboolean preserve_archive)
{
    GFileType type;
    g_autofree char *display_location = NULL;

    g_return_val_if_fail(self != NULL, FALSE);
    g_return_val_if_fail(G_IS_FILE(directory), FALSE);

    type = g_file_query_file_type(directory, G_FILE_QUERY_INFO_NONE, NULL);
    if (type != G_FILE_TYPE_DIRECTORY) {
        dopen_lister_set_status(self, "That path is not a directory.");
        return FALSE;
    }

    if (!self->navigating_history &&
        self->archive_root == NULL &&
        self->current_dir != NULL &&
        !g_file_equal(self->current_dir, directory))
        push_current_to_back_history(self);

    if (!preserve_archive)
        clear_archive_view(self);

    g_set_object(&self->current_dir, directory);
    update_directory_monitor(self);
    if (self->archive_root != NULL)
        display_location = archive_display_path(self, directory);
    if (display_location == NULL) {
        g_autofree char *local_path = g_file_get_path(directory);
        display_location = dopen_cloud_format_path(local_path);
    }
    if (display_location == NULL)
        display_location = dopen_format_amiga_path(directory);
    if (display_location == NULL)
        display_location = g_file_get_path(directory);
    if (display_location == NULL)
        display_location = g_file_get_parse_name(directory);

    gtk_editable_set_text(GTK_EDITABLE(self->path_entry),
                          display_location != NULL ? display_location : "");
    dopen_lister_load(self);
    return TRUE;
}

static gboolean
open_archive(DOpenLister *self, GFile *archive)
{
    g_autoptr(GError) error = NULL;
    g_autofree char *temporary = NULL;
    g_autofree char *output = NULL;
    g_autoptr(GFile) root = NULL;
    g_autoptr(GFile) parent = NULL;

    temporary = g_dir_make_tmp("dopen-archive-XXXXXX", &error);
    if (temporary == NULL) {
        g_autofree char *message = g_strdup_printf("Could not create archive view: %s",
                                                   error->message);
        dopen_lister_set_status(self, message);
        return FALSE;
    }

    if (!dopen_extract_archive_to(archive, temporary, &output, &error)) {
        g_autofree char *message = g_strdup_printf("Could not open archive: %s",
                                                   error != NULL
                                                       ? error->message
                                                       : "unknown archive error");
        remove_tree_path(temporary);
        dopen_lister_set_status(self, message);
        return FALSE;
    }

    root = g_file_new_for_path(temporary);
    parent = g_file_get_parent(archive);
    push_current_to_back_history(self);
    clear_archive_view(self);
    self->archive_file = g_object_ref(archive);
    self->archive_parent = parent != NULL ? g_steal_pointer(&parent) : NULL;
    self->archive_root = g_object_ref(root);
    self->archive_temp_path = g_steal_pointer(&temporary);
    return open_directory_file_internal(self, root, TRUE);
}

static void
launch_default_file(DOpenLister *self, GFile *file)
{
    g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_object_unref);
    g_autoptr(GError) error = NULL;

    g_ptr_array_add(files, g_object_ref(file));
    if (!dopen_launch_files_default_detached(files, &error)) {
        g_autofree char *message = g_strdup_printf(
            "Could not open file: %s",
            error != NULL ? error->message : "unknown error");
        dopen_lister_set_status(self, message);
    }
}

static void
on_row_activated(GtkListBox *box,
                 GtkListBoxRow *row,
                 gpointer user_data)
{
    DOpenLister *self = user_data;
    GFile *file = g_object_get_data(G_OBJECT(row), "ami-file");
    const gboolean is_directory = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "ami-is-directory"));
    const gboolean is_archive = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "dopen-is-archive"));

    (void)box;
    mark_active(self);

    if (file == NULL)
        return;

    if (is_directory || is_archive) {
        dopen_lister_open_navigable(self, file);
        return;
    }

    if (self->file_activate_func != NULL &&
        self->file_activate_func(self, file, self->file_activate_data)) {
        return;
    }

    launch_default_file(self, file);
}

static void
on_path_activate(GtkEntry *entry, gpointer user_data)
{
    DOpenLister *self = user_data;
    const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
    g_autofree char *resolved = NULL;
    g_autoptr(GFile) file = NULL;

    mark_active(self);

    if (text == NULL || *text == '\0')
        return;

    resolved = dopen_cloud_resolve_path(text);
    if (resolved == NULL)
        resolved = dopen_resolve_assign_path(text);
    file = g_file_new_for_commandline_arg(resolved != NULL ? resolved : text);
    open_directory_file_internal(self, file, FALSE);
}

static void
on_back_clicked(GtkButton *button, gpointer user_data)
{
    DOpenLister *self = user_data;
    g_autoptr(GFile) previous = NULL;

    (void)button;
    mark_active(self);

    if (self->back_history == NULL || self->back_history->len == 0)
        return;

    previous = g_ptr_array_steal_index(self->back_history,
                                       self->back_history->len - 1);
    self->navigating_history = TRUE;
    if (!open_directory_file_internal(self, previous, FALSE))
        g_ptr_array_add(self->back_history, g_object_ref(previous));
    self->navigating_history = FALSE;
    update_back_button(self);
}

static void
on_up_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    dopen_lister_go_up(user_data);
}

static void
dopen_lister_load(DOpenLister *self)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileEnumerator) enumerator = NULL;
    g_autoptr(GPtrArray) entries = NULL;
    guint directory_count = 0;
    guint file_count = 0;
    g_autoptr(GString) icon_manifest = g_string_new(NULL);
    g_autoptr(GHashTable) queued_icons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    gboolean cloud_directory;

    if (self->loading)
        return;
    self->loading = TRUE;
    if (self->status_restore_id != 0) {
        g_source_remove(self->status_restore_id);
        self->status_restore_id = 0;
    }
    g_clear_pointer(&self->summary_text, g_free);

    clear_rows(GTK_LIST_BOX(self->list_box));

    if (self->current_dir == NULL) {
        dopen_lister_set_status(self, "No directory selected.");
        self->loading = FALSE;
        return;
    }
    if (!dopen_pfs3_check_file(self->current_dir, NULL)) {
        self->location_read_only = TRUE;
        dopen_lister_set_status(self,"Amiga drive disconnected — eject and check before reopening.");
        self->loading = FALSE;
        return;
    }
    update_location_read_only(self);
    cloud_directory = dopen_lister_is_cloud(self);

    /* Cloud mounts can turn seemingly harmless metadata fields such as
     * standard::icon and standard::content-type into extra remote lookups for
     * every row. Request only the fields needed for a fast cloud listing. */
    const char *attributes = cloud_directory
        ? G_FILE_ATTRIBUTE_STANDARD_NAME ","
          G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME ","
          G_FILE_ATTRIBUTE_STANDARD_TYPE ","
          G_FILE_ATTRIBUTE_STANDARD_SIZE ","
          G_FILE_ATTRIBUTE_TIME_MODIFIED ","
          "standard::is-hidden"
        : G_FILE_ATTRIBUTE_STANDARD_NAME ","
          G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME ","
          G_FILE_ATTRIBUTE_STANDARD_TYPE ","
          G_FILE_ATTRIBUTE_STANDARD_SIZE ","
          G_FILE_ATTRIBUTE_STANDARD_ICON ","
          G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE ","
          G_FILE_ATTRIBUTE_TIME_MODIFIED ","
          "standard::is-hidden";

    enumerator = g_file_enumerate_children(
        self->current_dir,
        attributes,
        G_FILE_QUERY_INFO_NONE,
        NULL,
        &error);

    if (enumerator == NULL) {
        g_autofree char *message = g_strdup_printf("Cannot read directory: %s",
                                                   error->message);
        dopen_lister_set_status(self, message);
        self->loading = FALSE;
        return;
    }

    entries = g_ptr_array_new_with_free_func((GDestroyNotify)entry_data_free);

    for (;;) {
        g_autoptr(GFileInfo) info = g_file_enumerator_next_file(enumerator,
                                                                NULL,
                                                                &error);
        EntryData *entry;
        const char *name;
        const char *display_name;
        GIcon *icon;
        g_autoptr(GFile) info_companion = NULL;

        if (info == NULL)
            break;

        name = g_file_info_get_name(info);
        if (name == NULL)
            continue;

        /* Amiberry .uaem sidecars follow the normal hidden-files toggle. */
        if (!self->show_hidden &&
            (name_is_uaem_sidecar(name) ||
             g_file_info_get_is_hidden(info) ||
             name[0] == '.'))
            continue;

        entry = g_new0(EntryData, 1);
        entry->file = g_file_get_child(self->current_dir, name);
        display_name = g_file_info_get_display_name(info);
        entry->display_name = g_strdup(display_name != NULL ? display_name : name);
        entry->type = g_file_info_get_file_type(info);
        entry->size = g_file_info_get_size(info);
        entry->modified_time = g_file_info_get_attribute_uint64(
            info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
        entry->is_archive = entry->type == G_FILE_TYPE_REGULAR &&
                            dopen_is_archive_file(entry->file);
        entry->is_pfs3_image = entry->type == G_FILE_TYPE_REGULAR &&
                               dopen_pfs3_is_image(entry->file);
        icon = cloud_directory ? NULL : g_file_info_get_icon(info);
        entry->icon = icon != NULL ? g_object_ref(icon) : NULL;

        {
            const char *content_type = cloud_directory
                ? NULL
                : g_file_info_get_content_type(info);
            gboolean cloud_image = FALSE;

            if (cloud_directory && entry->type == G_FILE_TYPE_REGULAR) {
                g_autofree char *lower_name = g_ascii_strdown(name, -1);
                cloud_image = g_str_has_suffix(lower_name, ".png") ||
                              g_str_has_suffix(lower_name, ".jpg") ||
                              g_str_has_suffix(lower_name, ".jpeg") ||
                              g_str_has_suffix(lower_name, ".gif") ||
                              g_str_has_suffix(lower_name, ".webp") ||
                              g_str_has_suffix(lower_name, ".bmp") ||
                              g_str_has_suffix(lower_name, ".tif") ||
                              g_str_has_suffix(lower_name, ".tiff");
            }

            if (entry->type == G_FILE_TYPE_REGULAR &&
                ((content_type != NULL && content_type_is_image(content_type)) ||
                 cloud_image)) {
                /* Loading thumbnails through a cloud mount can download every
                 * image in the directory. Keep cloud listings fast and only
                 * render previews for local files. */
                if (!cloud_directory) {
                    entry->preview_path = g_file_get_path(entry->file);
                    entry->is_image_preview = entry->preview_path != NULL;
                }
                entry->type_text = g_strdup("Image");
            } else if (!cloud_directory) {
                /* Companion probing performs extra metadata reads. Avoid one
                 * remote lookup per item while browsing Cloud. */
                info_companion = dopen_info_companion_for(entry->file);
            }
        }

        if (!entry->is_image_preview && info_companion != NULL) {
            gboolean needs_render = FALSE;
            g_autofree char *info_path = NULL;

            entry->type_text = dopen_amiga_icon_type_label(info_companion);
            entry->preview_path = dopen_amiga_icon_preview_path(info_companion,
                                                                &needs_render);
            info_path = g_file_get_path(info_companion);
            if (needs_render && info_path != NULL &&
                !g_hash_table_contains(queued_icons, info_path)) {
                g_hash_table_add(queued_icons, g_strdup(info_path));
                g_string_append_printf(icon_manifest,
                                       "%s\t%s\n",
                                       info_path,
                                       entry->preview_path);
            }
        } else if (entry->is_image_preview) {
            /* The image itself is the preview; its .info remains a separate row. */
        } else if (entry->is_pfs3_image) {
            entry->type_text = g_strdup("PFS3 image");
        } else if (entry->is_archive) {
            entry->type_text = g_strdup("Archive");
        } else if (entry->type == G_FILE_TYPE_DIRECTORY) {
            entry->type_text = g_strdup("Drawer");
        } else {
            entry->type_text = g_strdup("File");
        }

        if (entry->type == G_FILE_TYPE_DIRECTORY)
            directory_count++;
        else
            file_count++;

        g_ptr_array_add(entries, entry);
    }

    if (error != NULL) {
        g_autofree char *message = g_strdup_printf("Directory read stopped: %s",
                                                   error->message);
        dopen_lister_set_status(self, message);
        self->loading = FALSE;
        return;
    }

    if (icon_manifest->len > 0) {
        g_autofree char *manifest_path = NULL;
        gint manifest_fd = g_file_open_tmp("dopen-icons-XXXXXX",
                                           &manifest_path,
                                           NULL);
        if (manifest_fd >= 0) {
            close(manifest_fd);
            if (g_file_set_contents(manifest_path,
                                    icon_manifest->str,
                                    (gssize)icon_manifest->len,
                                    NULL)) {
                dopen_amiga_icon_render_manifest(manifest_path);
            }
            g_remove(manifest_path);
        }
    }

    g_ptr_array_sort_with_data(entries, entry_data_compare, self);

    for (guint i = 0; i < entries->len; i++) {
        EntryData *entry = g_ptr_array_index(entries, i);
        gtk_list_box_append(GTK_LIST_BOX(self->list_box), make_row(entry));
    }

    self->directory_count = directory_count;
    self->file_count = file_count;
    self->have_free_space = FALSE;
    self->free_bytes = 0;
    if (self->current_dir != NULL &&
        self->archive_root == NULL &&
        !dopen_lister_is_cloud(self)) {
        g_autoptr(GFileInfo) filesystem = g_file_query_filesystem_info(
            self->current_dir,
            G_FILE_ATTRIBUTE_FILESYSTEM_FREE,
            NULL,
            NULL);
        if (filesystem != NULL &&
            g_file_info_has_attribute(filesystem,
                                      G_FILE_ATTRIBUTE_FILESYSTEM_FREE)) {
            self->free_bytes = g_file_info_get_attribute_uint64(
                filesystem,
                G_FILE_ATTRIBUTE_FILESYSTEM_FREE);
            self->have_free_space = TRUE;
        }
    }
    update_summary_status(self);
    self->loading = FALSE;
}

static void
dopen_lister_free(gpointer data)
{
    DOpenLister *self = data;

    if (self->refresh_source_id != 0)
        g_source_remove(self->refresh_source_id);
    if (self->status_restore_id != 0)
        g_source_remove(self->status_restore_id);
    if (self->typeahead_reset_id != 0)
        g_source_remove(self->typeahead_reset_id);
    if (self->monitor != NULL)
        g_file_monitor_cancel(self->monitor);
    g_clear_object(&self->monitor);
    g_clear_object(&self->current_dir);
    g_clear_pointer(&self->back_history, g_ptr_array_unref);
    clear_archive_view(self);
    if (self->typeahead_buffer != NULL)
        g_string_free(self->typeahead_buffer, TRUE);
    g_free(self->summary_text);
    g_free(self->title);
    g_free(self);
}

DOpenLister *
dopen_lister_new(const char *title,
               const char *initial_path,
               gboolean show_hidden,
               DOpenListerActiveFunc active_func,
               gpointer user_data)
{
    DOpenLister *self = g_new0(DOpenLister, 1);
    GtkWidget *header;
    GtkWidget *up_button;
    GtkWidget *sort_image;
    GtkWidget *column_header;
    GtkWidget *name_header;
    GtkWidget *size_header;
    GtkWidget *type_header;
    GtkWidget *scroller;
    GtkGesture *gesture;
    GtkEventController *key_controller;
    g_autoptr(GFile) initial_file = NULL;

    self->active_func = active_func;
    self->active_data = user_data;
    self->title = g_strdup(title != NULL ? title : "Lister");
    self->show_hidden = show_hidden;
    self->back_history = g_ptr_array_new_with_free_func(g_object_unref);
    self->sort_mode = DOPEN_SORT_NAME_ASC;
    self->typeahead_buffer = g_string_new(NULL);

    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(self->root, "dopen-compact");
    gtk_widget_set_hexpand(self->root, TRUE);
    gtk_widget_set_vexpand(self->root, TRUE);
    gtk_widget_set_margin_start(self->root, 6);
    gtk_widget_set_margin_end(self->root, 6);
    gtk_widget_set_margin_top(self->root, 6);
    gtk_widget_set_margin_bottom(self->root, 6);
    g_object_set_data_full(G_OBJECT(self->root),
                           "ami-lister-state",
                           self,
                           dopen_lister_free);

    gesture = gtk_gesture_click_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture),
                                                GTK_PHASE_CAPTURE);
    g_signal_connect(gesture, "pressed", G_CALLBACK(on_lister_pressed), self);
    gtk_widget_add_controller(self->root, GTK_EVENT_CONTROLLER(gesture));

    key_controller = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key_controller, GTK_PHASE_CAPTURE);
    g_signal_connect(key_controller,
                     "key-pressed",
                     G_CALLBACK(on_typeahead_key_pressed),
                     self);
    gtk_widget_add_controller(self->root, key_controller);

    header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);

    self->path_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(self->path_entry),
                                   "Path or Amiga assign, for example Work:Tools");
    gtk_widget_set_hexpand(self->path_entry, TRUE);
    g_signal_connect(self->path_entry,
                     "activate",
                     G_CALLBACK(on_path_activate),
                     self);
    gtk_box_append(GTK_BOX(header), self->path_entry);

    self->sort_button = gtk_menu_button_new();
    sort_image = gtk_image_new_from_icon_name("view-sort-ascending-symbolic");
    gtk_menu_button_set_child(GTK_MENU_BUTTON(self->sort_button), sort_image);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(self->sort_button),
                                make_sort_popover(self));
    gtk_widget_set_tooltip_text(self->sort_button,
                                sort_mode_label(self->sort_mode));
    gtk_accessible_update_property(GTK_ACCESSIBLE(self->sort_button),
                                   GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   "Sort this lister",
                                   -1);
    gtk_box_append(GTK_BOX(header), self->sort_button);

    self->back_button = gtk_button_new_from_icon_name("go-previous-symbolic");
    gtk_widget_set_tooltip_text(self->back_button, "Back to previous location");
    gtk_widget_set_sensitive(self->back_button, FALSE);
    g_signal_connect(self->back_button,
                     "clicked",
                     G_CALLBACK(on_back_clicked),
                     self);
    gtk_box_append(GTK_BOX(header), self->back_button);

    up_button = gtk_button_new_from_icon_name("go-up-symbolic");
    gtk_widget_set_tooltip_text(up_button, "Parent directory / leave archive");
    g_signal_connect(up_button, "clicked", G_CALLBACK(on_up_clicked), self);
    gtk_box_append(GTK_BOX(header), up_button);

    gtk_box_append(GTK_BOX(self->root), header);

    column_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(column_header, 32);
    gtk_widget_set_margin_end(column_header, 6);

    name_header = gtk_label_new("Name");
    gtk_label_set_xalign(GTK_LABEL(name_header), 0.0f);
    gtk_widget_set_hexpand(name_header, TRUE);
    gtk_widget_add_css_class(name_header, "dim-label");
    gtk_box_append(GTK_BOX(column_header), name_header);

    size_header = gtk_label_new("Size");
    gtk_label_set_xalign(GTK_LABEL(size_header), 1.0f);
    gtk_widget_set_size_request(size_header, 90, -1);
    gtk_widget_add_css_class(size_header, "dim-label");
    gtk_box_append(GTK_BOX(column_header), size_header);

    type_header = gtk_label_new("Type");
    gtk_label_set_xalign(GTK_LABEL(type_header), 0.0f);
    gtk_widget_set_size_request(type_header, 92, -1);
    gtk_widget_add_css_class(type_header, "dim-label");
    gtk_box_append(GTK_BOX(column_header), type_header);

    gtk_box_append(GTK_BOX(self->root), column_header);

    self->list_box = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->list_box),
                                    GTK_SELECTION_MULTIPLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(self->list_box), FALSE);
    gtk_widget_add_css_class(self->list_box, "view");
    g_signal_connect(self->list_box,
                     "row-activated",
                     G_CALLBACK(on_row_activated),
                     self);
    g_signal_connect(self->list_box,
                     "selected-rows-changed",
                     G_CALLBACK(on_selection_changed),
                     self);

    {
        GtkGesture *secondary = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(secondary),
                                      GDK_BUTTON_SECONDARY);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(secondary),
                                                   GTK_PHASE_CAPTURE);
        g_signal_connect(secondary,
                         "pressed",
                         G_CALLBACK(on_list_secondary_pressed),
                         self);
        gtk_widget_add_controller(self->list_box,
                                  GTK_EVENT_CONTROLLER(secondary));
    }

    {
        GtkDragSource *drag_source = gtk_drag_source_new();
        gtk_drag_source_set_actions(drag_source,
                                    GDK_ACTION_COPY | GDK_ACTION_MOVE);
        g_signal_connect(drag_source,
                         "prepare",
                         G_CALLBACK(on_drag_prepare),
                         self);
        g_signal_connect(drag_source,
                         "drag-end",
                         G_CALLBACK(on_drag_end),
                         self);
        gtk_widget_add_controller(self->list_box,
                                  GTK_EVENT_CONTROLLER(drag_source));
    }


    scroller = gtk_scrolled_window_new();
    self->scroller = scroller;
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), self->list_box);
    gtk_widget_set_vexpand(scroller, TRUE);
    gtk_widget_set_hexpand(scroller, TRUE);
    gtk_box_append(GTK_BOX(self->root), scroller);

    self->status_label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(self->status_label), 0.0f);
    gtk_widget_add_css_class(self->status_label, "dim-label");
    gtk_box_append(GTK_BOX(self->root), self->status_label);

    initial_file = g_file_new_for_commandline_arg(
        initial_path != NULL ? initial_path : g_get_home_dir());
    open_directory_file_internal(self, initial_file, FALSE);

    return self;
}

GtkWidget *
dopen_lister_get_widget(DOpenLister *lister)
{
    g_return_val_if_fail(lister != NULL, NULL);
    return lister->root;
}

void
dopen_lister_set_file_activate_func(DOpenLister *lister,
                                   DOpenListerFileActivateFunc activate_func,
                                   gpointer user_data)
{
    g_return_if_fail(lister != NULL);
    lister->file_activate_func = activate_func;
    lister->file_activate_data = user_data;
}

void
dopen_lister_set_opposite_open_func(DOpenLister *lister,
                                   DOpenListerOppositeOpenFunc open_func,
                                   gpointer user_data)
{
    g_return_if_fail(lister != NULL);
    lister->opposite_open_func = open_func;
    lister->opposite_open_data = user_data;
}

void
dopen_lister_set_drop_files_func(DOpenLister *lister,
                               DOpenListerDropFilesFunc drop_func,
                               gpointer user_data)
{
    g_return_if_fail(lister != NULL);
    lister->drop_files_func = drop_func;
    lister->drop_files_data = user_data;
}

gboolean
dopen_lister_open_navigable(DOpenLister *lister, GFile *file)
{
    GFileType type;

    g_return_val_if_fail(lister != NULL, FALSE);
    g_return_val_if_fail(G_IS_FILE(file), FALSE);

    type = g_file_query_file_type(file,
                                  G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                  NULL);
    if (type == G_FILE_TYPE_DIRECTORY)
        return open_directory_file_internal(lister, file, FALSE);
    if (dopen_is_archive_file(file))
        return open_archive(lister, file);
    return FALSE;
}

void
dopen_lister_open_path(DOpenLister *lister, const char *path)
{
    g_autofree char *resolved = NULL;
    g_autoptr(GFile) file = NULL;

    g_return_if_fail(lister != NULL);
    g_return_if_fail(path != NULL);

    resolved = dopen_cloud_resolve_path(path);
    if (resolved == NULL)
        resolved = dopen_resolve_assign_path(path);
    file = g_file_new_for_commandline_arg(resolved != NULL ? resolved : path);
    open_directory_file_internal(lister, file, FALSE);
}

void
dopen_lister_focus_address(DOpenLister *lister)
{
    g_return_if_fail(lister != NULL);
    gtk_widget_grab_focus(lister->path_entry);
    gtk_editable_select_region(GTK_EDITABLE(lister->path_entry), 0, -1);
}

void
dopen_lister_go_up(DOpenLister *lister)
{
    g_autoptr(GFile) parent = NULL;

    g_return_if_fail(lister != NULL);
    mark_active(lister);

    if (lister->current_dir == NULL)
        return;

    if (lister->archive_root != NULL &&
        g_file_equal(lister->current_dir, lister->archive_root)) {
        if (lister->archive_parent != NULL) {
            g_autoptr(GFile) archive_parent = g_object_ref(lister->archive_parent);
            open_directory_file_internal(lister, archive_parent, FALSE);
        }
        return;
    }

    if (dopen_lister_is_cloud(lister)) {
        g_autofree char *path = g_file_get_path(lister->current_dir);
        g_autofree char *display = dopen_cloud_format_path(path);
        const char *cloud_part = display != NULL && g_str_has_prefix(display, "Cloud:")
            ? display + strlen("Cloud:")
            : NULL;
        if (cloud_part != NULL && strchr(cloud_part, '/') == NULL) {
            dopen_lister_set_status(lister, "Already at the cloud account root.");
            return;
        }
    }

    parent = g_file_get_parent(lister->current_dir);
    if (parent != NULL)
        open_directory_file_internal(lister,
                                     parent,
                                     lister->archive_root != NULL);
}

void
dopen_lister_refresh(DOpenLister *lister)
{
    g_return_if_fail(lister != NULL);

    if (lister->refresh_source_id != 0) {
        g_source_remove(lister->refresh_source_id);
        lister->refresh_source_id = 0;
    }
    dopen_lister_load(lister);
}

GFile *
dopen_lister_get_current_dir(DOpenLister *lister)
{
    g_return_val_if_fail(lister != NULL, NULL);
    return lister->current_dir != NULL ? g_object_ref(lister->current_dir) : NULL;
}

GPtrArray *
dopen_lister_get_selected_files(DOpenLister *lister)
{
    GPtrArray *files;
    GList *rows;

    g_return_val_if_fail(lister != NULL, NULL);
    files = g_ptr_array_new_with_free_func(g_object_unref);
    rows = gtk_list_box_get_selected_rows(GTK_LIST_BOX(lister->list_box));
    for (GList *node = rows; node != NULL; node = node->next) {
        GFile *file = g_object_get_data(G_OBJECT(node->data), "ami-file");
        if (file != NULL)
            g_ptr_array_add(files, g_object_ref(file));
    }
    g_list_free(rows);
    return files;
}

void
dopen_lister_select_all(DOpenLister *lister)
{
    GtkWidget *row;

    g_return_if_fail(lister != NULL);
    for (row = gtk_widget_get_first_child(lister->list_box);
         row != NULL;
         row = gtk_widget_get_next_sibling(row)) {
        gtk_list_box_select_row(GTK_LIST_BOX(lister->list_box),
                                GTK_LIST_BOX_ROW(row));
    }
}

void
dopen_lister_select_none(DOpenLister *lister)
{
    g_return_if_fail(lister != NULL);
    gtk_list_box_unselect_all(GTK_LIST_BOX(lister->list_box));
}

void
dopen_lister_invert_selection(DOpenLister *lister)
{
    GtkWidget *row;

    g_return_if_fail(lister != NULL);
    for (row = gtk_widget_get_first_child(lister->list_box);
         row != NULL;
         row = gtk_widget_get_next_sibling(row)) {
        if (gtk_list_box_row_is_selected(GTK_LIST_BOX_ROW(row)))
            gtk_list_box_unselect_row(GTK_LIST_BOX(lister->list_box),
                                      GTK_LIST_BOX_ROW(row));
        else
            gtk_list_box_select_row(GTK_LIST_BOX(lister->list_box),
                                    GTK_LIST_BOX_ROW(row));
    }
}

const char *
dopen_lister_get_title(DOpenLister *lister)
{
    g_return_val_if_fail(lister != NULL, "Lister");
    return lister->title;
}

gboolean
dopen_lister_is_read_only(DOpenLister *lister)
{
    g_return_val_if_fail(lister != NULL, TRUE);
    return lister->archive_root != NULL || lister->location_read_only ||
           !dopen_pfs3_check_file(lister->current_dir,NULL);
}

gboolean
dopen_lister_is_archive_view(DOpenLister *lister)
{
    g_return_val_if_fail(lister != NULL, FALSE);
    return lister->archive_root != NULL;
}

GFile *
dopen_lister_get_archive_file(DOpenLister *lister)
{
    g_return_val_if_fail(lister != NULL, NULL);
    return lister->archive_file != NULL ? g_object_ref(lister->archive_file) : NULL;
}

void
dopen_lister_set_active(DOpenLister *lister, gboolean active)
{
    g_return_if_fail(lister != NULL);
    lister->active = active;
    if (active)
        gtk_widget_add_css_class(lister->path_entry, "active-path");
    else {
        gtk_widget_remove_css_class(lister->path_entry, "active-path");
        if (lister->typeahead_buffer != NULL)
            g_string_truncate(lister->typeahead_buffer, 0);
    }
}

void
dopen_lister_set_show_hidden(DOpenLister *self, gboolean show_hidden)
{
    g_return_if_fail(self != NULL);

    show_hidden = !!show_hidden;
    if (self->show_hidden == show_hidden)
        return;

    self->show_hidden = show_hidden;
    dopen_lister_load(self);
}

gboolean
dopen_lister_get_show_hidden(DOpenLister *self)
{
    g_return_val_if_fail(self != NULL, FALSE);
    return self->show_hidden;
}


gboolean
dopen_lister_is_cloud(DOpenLister *lister)
{
    g_autofree char *path = NULL;

    g_return_val_if_fail(lister != NULL, FALSE);
    if (lister->current_dir == NULL)
        return FALSE;
    path = g_file_get_path(lister->current_dir);
    return dopen_cloud_path_is_mount(path);
}
