/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <string.h>

#include "drives.h"
#include "lister.h"
#include "operations.h"
#include "pfs3_mount.h"
#include "workspace.h"

typedef struct {
    DOpenLister *left;
    DOpenLister *right;
    DOpenLister *active;
    GtkWidget *window;
    GtkWidget *outer_paned;
    GtkWidget *pages, *files_page, *disk_page, *collection_page;
    GtkEventController *file_shortcuts;
    GtkWidget *mount_status;
    guint mount_status_timer;
    GtkWidget *settings_popover;
    GtkCssProvider *text_css_provider;
    double text_scale;
    gboolean show_hidden;
    gboolean alternate_bank_active;
    GtkSwitch *hidden_switch;
    DOpenOperationContext operations;
    AmiDrives *drives;
    DOpenPFS3Manager *pfs3;
    char *settings_path;
} AppState;

typedef struct {
    const char *label;
    const char *command;
    gboolean enabled;
} Command;

static gboolean
system_prefers_dark(void)
{
    GSettingsSchemaSource *source = g_settings_schema_source_get_default();
    g_autoptr(GSettingsSchema) schema = NULL;

    if (source == NULL)
        return FALSE;

    schema = g_settings_schema_source_lookup(source,
                                              "org.gnome.desktop.interface",
                                              TRUE);
    if (schema == NULL || !g_settings_schema_has_key(schema, "color-scheme"))
        return FALSE;

    g_autoptr(GSettings) settings = g_settings_new_full(schema, NULL, NULL);
    g_autofree char *scheme = g_settings_get_string(settings, "color-scheme");
    return g_strcmp0(scheme, "prefer-dark") == 0;
}

static void
save_text_scale(AppState *state, double scale)
{
    g_autoptr(GKeyFile) key = g_key_file_new();
    g_autofree char *dir = g_path_get_dirname(state->settings_path);
    g_autofree char *data = NULL;
    gsize length = 0;

    g_key_file_load_from_file(key, state->settings_path, G_KEY_FILE_NONE, NULL);
    g_key_file_set_double(key, "Appearance", "TextScale", scale);
    data = g_key_file_to_data(key, &length, NULL);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(state->settings_path, data, (gssize)length, NULL);
}

static double
load_text_scale(AppState *state)
{
    g_autoptr(GKeyFile) key = g_key_file_new();
    double scale = 0.90;

    if (g_key_file_load_from_file(key, state->settings_path,
                                  G_KEY_FILE_NONE, NULL) &&
        g_key_file_has_key(key, "Appearance", "TextScale", NULL)) {
        scale = g_key_file_get_double(key, "Appearance", "TextScale", NULL);
    }
    return CLAMP(scale, 0.75, 1.35);
}

static void
apply_text_scale(AppState *state, double scale, gboolean save)
{
    g_autofree char *css = NULL;
    GdkDisplay *display = gdk_display_get_default();

    state->text_scale = CLAMP(scale, 0.75, 1.35);
    if (display == NULL)
        return;

    if (state->text_css_provider == NULL) {
        state->text_css_provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            display,
            GTK_STYLE_PROVIDER(state->text_css_provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    }

    css = g_strdup_printf(".dopen-window { font-size: %.2fem; }\n", state->text_scale);
    gtk_css_provider_load_from_string(state->text_css_provider, css);
    if (save)
        save_text_scale(state, state->text_scale);
}

static void
on_text_scale_changed(GtkRange *range, gpointer user_data)
{
    AppState *state = user_data;
    apply_text_scale(state, gtk_range_get_value(range) / 100.0, TRUE);
}

static void
save_appearance(AppState *state, guint selected)
{
    g_autoptr(GKeyFile) key = g_key_file_new();
    g_autofree char *dir = g_path_get_dirname(state->settings_path);
    g_autofree char *data = NULL;
    gsize length = 0;

    g_key_file_load_from_file(key,
                              state->settings_path,
                              G_KEY_FILE_NONE,
                              NULL);
    g_key_file_set_integer(key, "Appearance", "Mode", (gint)selected);
    data = g_key_file_to_data(key, &length, NULL);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(state->settings_path, data, (gssize)length, NULL);
}

static void
apply_appearance(AppState *state, guint selected, gboolean save)
{
    GtkSettings *settings = gtk_settings_get_default();

    if (settings != NULL) {
        gboolean dark = selected == 2 ||
                        (selected == 0 && system_prefers_dark());
        g_object_set(settings,
                     "gtk-application-prefer-dark-theme",
                     dark,
                     NULL);
    }

    if (save)
        save_appearance(state, selected);
}

static guint
load_appearance(AppState *state)
{
    g_autoptr(GKeyFile) key = g_key_file_new();
    gint mode = 0;

    if (g_key_file_load_from_file(key,
                                  state->settings_path,
                                  G_KEY_FILE_NONE,
                                  NULL)) {
        mode = g_key_file_get_integer(key, "Appearance", "Mode", NULL);
    }

    return (mode >= 0 && mode <= 2) ? (guint)mode : 0;
}

static gboolean
load_show_hidden(AppState *state)
{
    g_autoptr(GKeyFile) key = g_key_file_new();

    if (!g_key_file_load_from_file(key,
                                   state->settings_path,
                                   G_KEY_FILE_NONE,
                                   NULL))
        return FALSE;

    return g_key_file_get_boolean(key, "Browser", "ShowHidden", NULL);
}

static void
save_show_hidden(AppState *state, gboolean show_hidden)
{
    g_autoptr(GKeyFile) key = g_key_file_new();
    g_autofree char *dir = g_path_get_dirname(state->settings_path);
    g_autofree char *data = NULL;
    gsize length = 0;

    g_key_file_load_from_file(key, state->settings_path, G_KEY_FILE_NONE, NULL);
    g_key_file_set_boolean(key, "Browser", "ShowHidden", show_hidden);
    data = g_key_file_to_data(key, &length, NULL);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(state->settings_path, data, (gssize)length, NULL);
}

static void
on_show_hidden_changed(GtkSwitch *toggle,
                       GParamSpec *pspec,
                       gpointer user_data)
{
    AppState *state = user_data;
    gboolean show_hidden = gtk_switch_get_active(toggle);

    (void)pspec;
    state->show_hidden = show_hidden;
    save_show_hidden(state, show_hidden);

    if (state->left != NULL)
        dopen_lister_set_show_hidden(state->left, show_hidden);
    if (state->right != NULL)
        dopen_lister_set_show_hidden(state->right, show_hidden);
}

static void
load_window_state(AppState *state,
                  int *width,
                  int *height,
                  int *drive_width,
                  gboolean *maximized)
{
    g_autoptr(GKeyFile) key = g_key_file_new();
    int loaded_width = 1280;
    int loaded_height = 790;
    int loaded_drive_width = 125;
    gboolean loaded_maximized = FALSE;

    if (g_key_file_load_from_file(key,
                                  state->settings_path,
                                  G_KEY_FILE_NONE,
                                  NULL)) {
        gint value;

        value = g_key_file_get_integer(key, "Window", "Width", NULL);
        if (value >= 760 && value <= 10000)
            loaded_width = value;

        value = g_key_file_get_integer(key, "Window", "Height", NULL);
        if (value >= 480 && value <= 10000)
            loaded_height = value;

        value = g_key_file_get_integer(key, "Window", "DriveColumn", NULL);
        if (value >= 80 && value <= 600)
            loaded_drive_width = value;

        loaded_maximized = g_key_file_get_boolean(key,
                                                   "Window",
                                                   "Maximized",
                                                   NULL);
    }

    *width = loaded_width;
    *height = loaded_height;
    *drive_width = loaded_drive_width;
    *maximized = loaded_maximized;
}

static void
save_window_state(AppState *state)
{
    g_autoptr(GKeyFile) key = g_key_file_new();
    g_autofree char *directory = g_path_get_dirname(state->settings_path);
    g_autofree char *data = NULL;
    gsize length = 0;
    int width;
    int height;
    int drive_width;

    if (state->window == NULL || state->outer_paned == NULL)
        return;

    g_key_file_load_from_file(key,
                              state->settings_path,
                              G_KEY_FILE_NONE,
                              NULL);

    width = gtk_widget_get_width(state->window);
    height = gtk_widget_get_height(state->window);
    drive_width = gtk_paned_get_position(GTK_PANED(state->outer_paned));

    if (!gtk_window_is_maximized(GTK_WINDOW(state->window))) {
        if (width >= 760)
            g_key_file_set_integer(key, "Window", "Width", width);
        if (height >= 480)
            g_key_file_set_integer(key, "Window", "Height", height);
    }
    if (drive_width >= 80)
        g_key_file_set_integer(key, "Window", "DriveColumn", drive_width);
    g_key_file_set_boolean(key,
                           "Window",
                           "Maximized",
                           gtk_window_is_maximized(GTK_WINDOW(state->window)));

    data = g_key_file_to_data(key, &length, NULL);
    g_mkdir_with_parents(directory, 0700);
    g_file_set_contents(state->settings_path, data, (gssize)length, NULL);
}

static gboolean
on_window_close_request(GtkWindow *window, gpointer user_data)
{
    AppState *state = user_data;
    (void)window;

    if (!dopen_disk_can_close() || !dopen_collection_can_close())
        return TRUE;
    if (!dopen_pfs3_unmount_all(state->pfs3))
        return TRUE;
    save_window_state(state);
    return FALSE;
}

static void
on_appearance_toggled(GtkCheckButton *button, gpointer user_data)
{
    AppState *state = user_data;
    guint mode;

    if (!gtk_check_button_get_active(button))
        return;

    mode = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button),
                                              "dopen-appearance-mode"));
    apply_appearance(state, mode, TRUE);

    /* The settings choices are direct actions, not another menu level. */
    if (state->settings_popover != NULL)
        gtk_popover_popdown(GTK_POPOVER(state->settings_popover));
}

static void
on_cloud_accounts_clicked(GtkButton *button, gpointer user_data)
{
    AppState *state = user_data;
    (void)button;
    if (state->settings_popover != NULL)
        gtk_popover_popdown(GTK_POPOVER(state->settings_popover));
    if (state->drives != NULL)
        ami_drives_show_cloud_accounts(state->drives);
}

static void
on_trash_clicked(GtkButton *button, gpointer user_data)
{
    AppState *state = user_data;
    (void)button;
    if (state->drives != NULL)
        ami_drives_open_trash(state->drives);
}

static void
on_empty_trash_clicked(GtkButton *button, gpointer user_data)
{
    AppState *state = user_data;
    (void)button;
    if (state->settings_popover != NULL)
        gtk_popover_popdown(GTK_POPOVER(state->settings_popover));
    if (state->drives != NULL)
        ami_drives_empty_trash(state->drives);
}

static GtkWidget *
make_settings_popover(AppState *state,
                      guint initial_mode,
                      double initial_text_scale,
                      gboolean initial_show_hidden)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *title = gtk_label_new("Appearance");
    GtkWidget *system = gtk_check_button_new_with_label("System");
    GtkWidget *light = gtk_check_button_new_with_label("Light");
    GtkWidget *dark = gtk_check_button_new_with_label("Dark");
    GtkCheckButton *buttons[] = {
        GTK_CHECK_BUTTON(system),
        GTK_CHECK_BUTTON(light),
        GTK_CHECK_BUTTON(dark)
    };

    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 10);
    gtk_widget_set_margin_bottom(box, 10);

    gtk_widget_add_css_class(title, "heading");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 3);
    gtk_box_append(GTK_BOX(box), title);

    gtk_check_button_set_group(GTK_CHECK_BUTTON(light), GTK_CHECK_BUTTON(system));
    gtk_check_button_set_group(GTK_CHECK_BUTTON(dark), GTK_CHECK_BUTTON(system));

    for (guint i = 0; i < G_N_ELEMENTS(buttons); i++) {
        g_object_set_data(G_OBJECT(buttons[i]),
                          "dopen-appearance-mode",
                          GUINT_TO_POINTER(i));
        gtk_box_append(GTK_BOX(box), GTK_WIDGET(buttons[i]));
    }

    /* Set the initial radio state before connecting signals. */
    gtk_check_button_set_active(buttons[MIN(initial_mode, 2)], TRUE);

    for (guint i = 0; i < G_N_ELEMENTS(buttons); i++) {
        g_signal_connect(buttons[i],
                         "toggled",
                         G_CALLBACK(on_appearance_toggled),
                         state);
    }

    GtkWidget *separator = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    GtkWidget *text_title = gtk_label_new("Text size");
    GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,
                                                 75.0, 135.0, 5.0);
    gtk_widget_set_margin_top(separator, 6);
    gtk_box_append(GTK_BOX(box), separator);
    gtk_widget_add_css_class(text_title, "heading");
    gtk_widget_set_halign(text_title, GTK_ALIGN_START);
    gtk_widget_set_margin_top(text_title, 5);
    gtk_box_append(GTK_BOX(box), text_title);
    gtk_scale_set_draw_value(GTK_SCALE(scale), TRUE);
    gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
    gtk_scale_set_digits(GTK_SCALE(scale), 0);
    gtk_range_set_value(GTK_RANGE(scale), initial_text_scale * 100.0);
    gtk_widget_set_size_request(scale, 210, -1);
    gtk_widget_set_tooltip_text(scale, "Adjust Directory Open text size");
    g_signal_connect(scale, "value-changed",
                     G_CALLBACK(on_text_scale_changed), state);
    gtk_box_append(GTK_BOX(box), scale);

    GtkWidget *browser_separator = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    GtkWidget *hidden_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *hidden_label = gtk_label_new("Show hidden files");
    GtkWidget *hidden_switch = gtk_switch_new();
    gtk_widget_set_margin_top(browser_separator, 6);
    gtk_box_append(GTK_BOX(box), browser_separator);
    gtk_widget_set_hexpand(hidden_label, TRUE);
    gtk_widget_set_halign(hidden_label, GTK_ALIGN_START);
    gtk_widget_set_tooltip_text(hidden_label,
                                "Show Linux dotfiles such as .config and .cache");
    gtk_switch_set_active(GTK_SWITCH(hidden_switch), initial_show_hidden);
    state->hidden_switch = GTK_SWITCH(hidden_switch);
    gtk_box_append(GTK_BOX(hidden_row), hidden_label);
    gtk_box_append(GTK_BOX(hidden_row), hidden_switch);
    gtk_box_append(GTK_BOX(box), hidden_row);
    g_signal_connect(hidden_switch,
                     "notify::active",
                     G_CALLBACK(on_show_hidden_changed),
                     state);

    GtkWidget *locations_separator = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    GtkWidget *locations_title = gtk_label_new("Locations");
    GtkWidget *cloud_accounts = gtk_button_new_with_label("Cloud accounts…");
    GtkWidget *empty_trash = gtk_button_new_with_label("Empty Trash…");
    gtk_widget_set_margin_top(locations_separator, 6);
    gtk_box_append(GTK_BOX(box), locations_separator);
    gtk_widget_add_css_class(locations_title, "heading");
    gtk_widget_set_halign(locations_title, GTK_ALIGN_START);
    gtk_widget_set_margin_top(locations_title, 5);
    gtk_box_append(GTK_BOX(box), locations_title);
    gtk_widget_set_halign(cloud_accounts, GTK_ALIGN_FILL);
    gtk_widget_set_halign(empty_trash, GTK_ALIGN_FILL);
    g_signal_connect(cloud_accounts, "clicked",
                     G_CALLBACK(on_cloud_accounts_clicked), state);
    g_signal_connect(empty_trash, "clicked",
                     G_CALLBACK(on_empty_trash_clicked), state);
    gtk_box_append(GTK_BOX(box), cloud_accounts);
    gtk_box_append(GTK_BOX(box), empty_trash);

    return box;
}

static void
install_css(GtkApplication *application)
{
    static const char css[] =
        ".drive-header button { min-width: 22px; min-height: 22px; padding: 0; }\n"
        ".command-bank { padding: 4px 5px 5px 5px; }\n"
        ".command-group { padding: 2px; }\n"
        ".command-group button { min-height: 26px; padding: 2px 5px; font-size: 1em; }\n"
        ".command-group button:disabled { opacity: 0.43; }\n"
        ".group-basic button { background: #315f91; color: white; }\n"
        ".group-basic button:hover { background: #3e73ab; }\n"
        ".group-advanced button { background: #5b6470; color: white; }\n"
        ".group-advanced button:hover { background: #707b88; }\n"
        ".group-app button { background: #3f5871; color: white; }\n"
        ".group-app button:hover { background: #506d89; }\n"
        ".group-archive button { background: #294b6d; color: white; }\n"
        ".group-archive button:hover { background: #38658f; }\n"
        ".active-path { outline: 2px solid @theme_selected_bg_color; outline-offset: -2px; }\n";
    GdkDisplay *display = gdk_display_get_default();

    if (display == NULL ||
        g_object_get_data(G_OBJECT(application), "dopen-css") != NULL) {
        return;
    }

    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, css);
    gtk_style_context_add_provider_for_display(
        display,
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_set_data_full(G_OBJECT(application),
                           "dopen-css",
                           provider,
                           g_object_unref);
}

static void
on_lister_active(DOpenLister *lister, gpointer user_data)
{
    AppState *state = user_data;

    state->active = lister;
    state->operations.active = lister;
    dopen_lister_set_active(state->left, lister == state->left);
    dopen_lister_set_active(state->right, lister == state->right);
}

static gboolean
on_lister_file_activated(DOpenLister *lister,
                         GFile *file,
                         gpointer user_data)
{
    AppState *state = user_data;

    on_lister_active(lister, state);
    if (dopen_pfs3_is_image(file))
        return dopen_pfs3_browse(state->pfs3, file, lister);
    return dopen_operation_handle_activated_file(&state->operations, file);
}

static void
on_image_actions(DOpenLister *active, gpointer user_data)
{
    dopen_pfs3_show_image_actions(user_data, active);
}


static void
on_lister_open_opposite(DOpenLister *lister,
                        GFile *directory,
                        gpointer user_data)
{
    AppState *state = user_data;
    DOpenLister *opposite = lister == state->left ? state->right : state->left;
    g_autofree char *path = NULL;

    if (opposite == NULL || directory == NULL)
        return;

    path = g_file_get_path(directory);
    if (path == NULL)
        path = g_file_get_uri(directory);
    if (path == NULL)
        return;

    if (dopen_pfs3_is_image(directory)) {
        if (dopen_pfs3_browse(state->pfs3, directory, opposite))
            dopen_lister_set_status(lister, "Opening PFS3 image in the opposite lister.");
        return;
    }

    if (dopen_lister_open_navigable(opposite, directory))
        dopen_lister_set_status(lister, "Opened in the opposite lister.");
}


typedef struct {
    GtkWidget *window;
    AppState *state;
    DOpenLister *target;
    DOpenLister *source;
    GPtrArray *files;
    GFile *destination;
    gboolean move;
} PendingDropTransfer;

static void
pending_drop_transfer_free(gpointer data)
{
    PendingDropTransfer *pending = data;

    if (pending == NULL)
        return;
    g_clear_pointer(&pending->files, g_ptr_array_unref);
    g_clear_object(&pending->destination);
    g_clear_object(&pending->window);
    g_free(pending);
}

static gboolean
perform_pending_drop_transfer(gpointer data)
{
    PendingDropTransfer *pending = data;
    AppState *state;

    /* The window reference keeps the listers and AppState alive until this
     * idle callback has completed.  Re-read the attached state as a guard
     * against ever running against a different window instance. */
    state = g_object_get_data(G_OBJECT(pending->window), "dopen-state");
    if (state == NULL || state != pending->state)
        return G_SOURCE_REMOVE;

    on_lister_active(pending->target, state);
    dopen_operation_transfer_files(&state->operations,
                                   pending->source,
                                   pending->target,
                                   pending->files,
                                   pending->destination,
                                   pending->move);
    return G_SOURCE_REMOVE;
}

static gboolean
on_lister_drop_files(DOpenLister *target,
                     DOpenLister *source,
                     GPtrArray *files,
                     GFile *destination,
                     gboolean move,
                     gpointer user_data)
{
    AppState *state = user_data;
    PendingDropTransfer *pending;

    if (state == NULL || state->window == NULL || target == NULL ||
        source == NULL || files == NULL || files->len == 0)
        return FALSE;

    pending = g_new0(PendingDropTransfer, 1);
    pending->window = g_object_ref(state->window);
    pending->state = state;
    pending->target = target;
    pending->source = source;
    pending->files = g_ptr_array_new_with_free_func(g_object_unref);
    pending->destination = destination != NULL ? g_object_ref(destination) : NULL;
    pending->move = move;

    for (guint i = 0; i < files->len; i++) {
        GFile *file = g_ptr_array_index(files, i);
        if (file != NULL)
            g_ptr_array_add(pending->files, g_object_ref(file));
    }

    if (pending->files->len == 0) {
        pending_drop_transfer_free(pending);
        return FALSE;
    }

    /* A GtkDropTarget::drop handler must return before DOpen refreshes either
     * lister or opens a filename-conflict dialog.  Doing that work inline can
     * enter a nested GTK event loop while GtkDrop is still active, producing
     * gtk_drop_begin_event: assertion failed: (self->active == FALSE).
     * Run the actual transfer on the next main-loop iteration instead. */
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,
                    perform_pending_drop_transfer,
                    pending,
                    pending_drop_transfer_free);
    return TRUE;
}

static void
on_drive_open(const char *location, gpointer user_data)
{
    AppState *state = user_data;

    if (state->active == NULL)
        state->active = state->left;

    dopen_lister_open_path(state->active, location);
}


typedef struct {
    char *label;
    char *command;
    gboolean enabled;
    gboolean editable;
} BankItem;

typedef struct {
    AppState *state;
    GtkWidget *button;
    guint slot;
} BankButton;

#define BANK_BUILTIN_COUNT 32
#define BANK_CUSTOM_COUNT 16
#define BANK_ITEM_COUNT (BANK_BUILTIN_COUNT + BANK_CUSTOM_COUNT)

static BankItem bank_items[BANK_ITEM_COUNT];
static BankButton bank_buttons[BANK_ITEM_COUNT];
static gboolean bank_initialised = FALSE;


static const char DEFAULT_CREATE_SHA[] =
    "f=%f; [ -n \"$f\" ] || exit 1; dir=$(dirname -- \"$f\"); "
    "base=$(basename -- \"$f\"); stem=${base%.*}; "
    "out=\"$dir/${stem}-SHA.txt\"; "
    "(cd -- \"$dir\" && sha256sum -- \"$base\") > \"$out\"; "
    "notify-send 'DOpen SHA-256' \"Created ${stem}-SHA.txt\"";

static const char DEFAULT_VERIFY_SHA[] =
    "sumfile=%f; [ -n \"$sumfile\" ] || exit 1; "
    "dir=$(dirname -- \"$sumfile\"); base=$(basename -- \"$sumfile\"); "
    "tmp=$(mktemp); (cd -- \"$dir\" && sha256sum -c -- \"$base\") >\"$tmp\" 2>&1; "
    "rc=$?; if command -v zenity >/dev/null 2>&1; then "
    "zenity --text-info --title='DOpen SHA-256 Verification' --width=620 --height=320 --filename=\"$tmp\"; "
    "else xdg-open \"$tmp\"; fi; rm -f \"$tmp\"; exit $rc";

static const char DEFAULT_CONVERT_FLAC[] =
    "mkdir -p %d/FLAC; for f in %F; do "
    "ffmpeg -hide_banner -loglevel warning -n -i \"$f\" -vn "
    "%d/FLAC/\"$(basename \"${f%.*}\").flac\"; done; "
    "notify-send 'DOpen' 'FLAC conversion complete'";

static const char DEFAULT_CONVERT_MP3[] =
    "mkdir -p %d/MP3; for f in %F; do "
    "ffmpeg -hide_banner -loglevel warning -n -i \"$f\" -vn -q:a 2 "
    "%d/MP3/\"$(basename \"${f%.*}\").mp3\"; done; "
    "notify-send 'DOpen' 'MP3 conversion complete'";

static const Command bank_defaults[BANK_BUILTIN_COUNT] = {
    {"Copy", "copy", TRUE}, {"Move", "move", TRUE},
    {"Rename", "rename", TRUE}, {"Trash", "delete", TRUE},
    {"New Dir", "mkdir", TRUE}, {"New File", "newfile", TRUE},
    {"Duplicate", "duplicate", TRUE}, {"Link", "link", TRUE},
    {"Select All", "selectall", TRUE}, {"Select None", "selectnone", TRUE},
    {"Invert", "invert", TRUE}, {"Restore", "restore", TRUE},
    {"Compare", "compare", TRUE}, {"Checksum", "checksum", TRUE},
    {"Assign", "assign", TRUE}, {"Open", "open", TRUE},
    {"Open With", "openwith", TRUE}, {"Sync Preview", "syncpreview", TRUE},
    {"Edit", "edit", TRUE}, {"Execute", "execute", TRUE},
    {"Terminal", "terminal", TRUE}, {"Info", "info", TRUE},
    {"Print", "print", TRUE}, {"Archive Actions", "archive", TRUE},
    {"Search", "search", TRUE}, {"Refresh", "refresh", TRUE},
    {"Undo", "undo", TRUE}, {"Image Actions", "image", TRUE},
    {"Terminal", "terminal", TRUE}, {"Restore", "restore", TRUE},
    {"Open With", "openwith", TRUE}, {"Undo", "undo", TRUE}
};

typedef struct {
    const char *command;
    Command alternate;
} AlternateCommand;

static const AlternateCommand alternate_commands[] = {
    {"copy",        {"Duplicate", "duplicate", TRUE}},
    {"duplicate",   {"Link", "link", TRUE}},
    {"move",        {"Open Opposite", "openopposite", TRUE}},
    {"rename",      {"Info", "info", TRUE}},
    {"delete",      {"Restore", "restore", TRUE}},
    {"mkdir",       {"New File", "newfile", TRUE}},
    {"newfile",     {"New Dir", "mkdir", TRUE}},
    {"link",        {"Assign", "assign", TRUE}},
    {"selectall",   {"Invert", "invert", TRUE}},
    {"selectnone",  {"Select All", "selectall", TRUE}},
    {"invert",      {"Select None", "selectnone", TRUE}},
    {"restore",     {"Undo", "undo", TRUE}},
    {"compare",     {"Checksum", "checksum", TRUE}},
    {"checksum",    {"Compare", "compare", TRUE}},
    {"assign",      {"Link", "link", TRUE}},
    {"open",        {"Open With", "openwith", TRUE}},
    {"openwith",    {"Open", "open", TRUE}},
    {"syncpreview", {"Compare", "compare", TRUE}},
    {"edit",        {"Execute", "execute", TRUE}},
    {"execute",     {"Edit", "edit", TRUE}},
    {"terminal",    {"Search", "search", TRUE}},
    {"info",        {"Protect", "protect", TRUE}},
    {"print",       {"Checksum", "checksum", TRUE}},
    {"archive",     {"Extract To", "extract", TRUE}},
    {"image",       {"Info", "info", TRUE}},
    {"search",      {"List Archive", "listarc", TRUE}},
    {"refresh",     {"Test Archive", "testarc", TRUE}},
    {"undo",        {"Restore", "restore", TRUE}},
    {NULL,            {NULL, NULL, FALSE}}
};

static const Command *
alternate_for_item(const BankItem *item)
{
    if (item == NULL || item->editable || item->command == NULL)
        return NULL;
    for (guint i = 0; alternate_commands[i].command != NULL; i++) {
        if (g_str_equal(item->command, alternate_commands[i].command))
            return &alternate_commands[i].alternate;
    }
    return NULL;
}

static char *
bank_config_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "dopen", "buttons.ini", NULL);
}

static void
bank_item_set(BankItem *item, const char *label, const char *command,
              gboolean enabled, gboolean editable)
{
    g_free(item->label);
    g_free(item->command);
    item->label = g_strdup(label != NULL ? label : "Custom");
    item->command = g_strdup(command != NULL ? command : "");
    item->enabled = enabled;
    item->editable = editable;
}

static void
bank_save(void)
{
    g_autoptr(GKeyFile) key = g_key_file_new();
    g_autofree char *path = bank_config_path();
    g_autofree char *dir = g_path_get_dirname(path);
    g_autofree char *data = NULL;
    gsize length = 0;

    for (guint i = 0; i < BANK_ITEM_COUNT; i++) {
        g_autofree char *group = g_strdup_printf("Button%u", i);
        g_key_file_set_string(key, group, "Label", bank_items[i].label);
        g_key_file_set_string(key, group, "Command", bank_items[i].command);
        g_key_file_set_boolean(key, group, "Enabled", bank_items[i].enabled);
        g_key_file_set_boolean(key, group, "Editable", bank_items[i].editable);
    }
    data = g_key_file_to_data(key, &length, NULL);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(path, data, (gssize)length, NULL);
}

static void
bank_load(void)
{
    g_autoptr(GKeyFile) key = g_key_file_new();
    g_autofree char *path = bank_config_path();
    gboolean loaded = g_key_file_load_from_file(key, path, G_KEY_FILE_NONE, NULL);

    guint custom_number = 1;
    static const guint group_builtins[4][8] = {
        {0, 1, 2, 3, 4, 5, 6, 7},
        {8, 9, 10, 11, 12, 13, 14, 31},
        {15, 16, 17, 18, 19, 20, 21, 22},
        {23, 24, 25, 26, 27, 28, 29, 30}
    };

    for (guint group = 0; group < 4; group++) {
        guint base = group * 12;
        for (guint i = 0; i < 8; i++) {
            const Command *command = &bank_defaults[group_builtins[group][i]];
            bank_item_set(&bank_items[base + i], command->label,
                          command->command, command->enabled, FALSE);
        }
        for (guint i = 8; i < 12; i++) {
            g_autofree char *label = g_strdup_printf("Custom %u", custom_number++);
            bank_item_set(&bank_items[base + i], label, "", FALSE, TRUE);
        }
    }

    /* Useful defaults for a fresh installation.  A saved buttons.ini loaded
     * below always takes priority, so upgrades never overwrite user choices. */
    bank_item_set(&bank_items[20], "Create SHA256", DEFAULT_CREATE_SHA, TRUE, TRUE);
    bank_item_set(&bank_items[22], "Verify SHA256", DEFAULT_VERIFY_SHA, TRUE, TRUE);
    bank_item_set(&bank_items[32], "Convert to FLAC", DEFAULT_CONVERT_FLAC, TRUE, TRUE);
    bank_item_set(&bank_items[33], "Convert to MP3", DEFAULT_CONVERT_MP3, TRUE, TRUE);
    bank_item_set(&bank_items[44], "Protect", "dopen:protect", TRUE, TRUE);
    bank_item_set(&bank_items[45], "ToolTypes", "dopen:tooltypes", TRUE, TRUE);

    if (loaded) {
        for (guint i = 0; i < BANK_ITEM_COUNT; i++) {
            g_autofree char *group = g_strdup_printf("Button%u", i);
            g_autofree char *label = g_key_file_get_string(key, group, "Label", NULL);
            g_autofree char *command = g_key_file_get_string(key, group, "Command", NULL);
            if (label != NULL && command != NULL) {
                gboolean enabled = g_key_file_get_boolean(key, group, "Enabled", NULL);
                gboolean editable = g_key_file_get_boolean(key, group, "Editable", NULL);
                bank_item_set(&bank_items[i], label, command, enabled, editable);
            }
        }
    }

    /* The public Linux wording is New Dir.  Preserve the command position
     * even when a saved button layout still contains the older label. */
    {
        gboolean migrated = FALSE;
        for (guint i = 0; i < BANK_ITEM_COUNT; i++) {
            if (!bank_items[i].editable &&
                g_strcmp0(bank_items[i].command, "mkdir") == 0 &&
                g_strcmp0(bank_items[i].label, "New Dir") != 0) {
                bank_item_set(&bank_items[i], "New Dir", "mkdir", TRUE, FALSE);
                migrated = TRUE;
            }
        }
        if (migrated)
            bank_save();
    }

    /* The Amiga-specific Protect and ToolTypes actions live in removable
     * custom buttons. Their former built-in slots are general Linux actions.
     * 0.5.0 removes the redundant Bookmark feature and exposes the existing
     * Open Opposite action in its place. */
    {
        gboolean migrated = FALSE;
        gboolean have_protect = FALSE;
        gboolean have_tooltypes = FALSE;

        for (guint i = 0; i < BANK_ITEM_COUNT; i++) {
            if (!bank_items[i].editable &&
                g_strcmp0(bank_items[i].command, "protect") == 0) {
                bank_item_set(&bank_items[i], "Sync Preview", "syncpreview", TRUE, FALSE);
                migrated = TRUE;
            } else if (!bank_items[i].editable &&
                       g_strcmp0(bank_items[i].command, "tooltypes") == 0) {
                bank_item_set(&bank_items[i], "Open Opposite", "openopposite", TRUE, FALSE);
                migrated = TRUE;
            } else if (!bank_items[i].editable &&
                     g_strcmp0(bank_items[i].command, "bookmark") == 0) {
                bank_item_set(&bank_items[i], "Open Opposite", "openopposite", TRUE, FALSE);
                migrated = TRUE;
            }
            if (g_strcmp0(bank_items[i].command, "dopen:protect") == 0)
                have_protect = TRUE;
            if (g_strcmp0(bank_items[i].command, "dopen:tooltypes") == 0)
                have_tooltypes = TRUE;
        }

        {
            static const guint preferred_custom_slots[] = {
                44, 45, 46, 47, 32, 33, 34, 35,
                20, 21, 22, 23, 8, 9, 10, 11
            };
            for (guint n = 0;
                 n < G_N_ELEMENTS(preferred_custom_slots) &&
                 (!have_protect || !have_tooltypes);
                 n++) {
                guint i = preferred_custom_slots[n];
                if (!bank_items[i].editable ||
                    (bank_items[i].command != NULL && *bank_items[i].command != '\0'))
                    continue;
                if (!have_protect) {
                    bank_item_set(&bank_items[i], "Protect", "dopen:protect", TRUE, TRUE);
                    have_protect = TRUE;
                    migrated = TRUE;
                } else if (!have_tooltypes) {
                    bank_item_set(&bank_items[i], "ToolTypes", "dopen:tooltypes", TRUE, TRUE);
                    have_tooltypes = TRUE;
                    migrated = TRUE;
                }
            }
        }
        if (migrated)
            bank_save();
    }

    /* 0.6.0 replaces the row of separate archive commands with one central
     * Archive requester. Saved non-editable layouts from 0.5.x are migrated,
     * while custom buttons remain untouched. */
    {
        static const Command archive_group[] = {
            {"Archive Actions", "archive", TRUE},
            {"Search", "search", TRUE},
            {"Refresh", "refresh", TRUE},
            {"Undo", "undo", TRUE},
            {"Info", "info", TRUE},
            {"Terminal", "terminal", TRUE},
            {"Restore", "restore", TRUE},
            {"Open With", "openwith", TRUE}
        };
        gboolean old_archive_group = TRUE;
        static const char *old_commands[] = {
            "extract", "extracthere", "makelha", "makezip",
            "testarc", "listarc", "openopposite", "search"
        };

        for (guint i = 0; i < G_N_ELEMENTS(old_commands); i++) {
            guint slot = 36 + i;
            if (bank_items[slot].editable ||
                g_strcmp0(bank_items[slot].command, old_commands[i]) != 0) {
                old_archive_group = FALSE;
                break;
            }
        }
        if (old_archive_group) {
            for (guint i = 0; i < G_N_ELEMENTS(archive_group); i++)
                bank_item_set(&bank_items[36 + i],
                              archive_group[i].label,
                              archive_group[i].command,
                              archive_group[i].enabled,
                              FALSE);
            bank_save();
        }
    }

    /* 0.6.1 clarifies that this button opens the central requester. Preserve
     * its command and position in saved layouts while updating only the
     * built-in label; custom buttons are never renamed. */
    {
        gboolean migrated = FALSE;
        for (guint i = 0; i < BANK_ITEM_COUNT; i++) {
            if (!bank_items[i].editable &&
                g_strcmp0(bank_items[i].command, "archive") == 0 &&
                g_strcmp0(bank_items[i].label, "Archive Actions") != 0) {
                bank_item_set(&bank_items[i],
                              "Archive Actions",
                              "archive",
                              TRUE,
                              FALSE);
                migrated = TRUE;
            }
        }
        if (migrated)
            bank_save();
    }

    /* 1.0.1 retains the former duplicate Info slot for the PFS3 Image Actions
     * requester. This only changes the fixed 0.6.x built-in archive/tools
     * layout; editable user buttons remain untouched. */
    if (!bank_items[40].editable &&
        g_strcmp0(bank_items[36].command, "archive") == 0 &&
        g_strcmp0(bank_items[40].command, "info") == 0) {
        bank_item_set(&bank_items[40], "Image Actions", "image", TRUE, FALSE);
        bank_save();
    }

    /* Migrate the two cookbook checksum buttons from older test builds.
     * buttons.ini deliberately persists user commands, so merely replacing
     * the cookbook cannot update an already configured button.  Restrict the
     * migration to these exact labels. */
    {
        const char *create_sha = DEFAULT_CREATE_SHA;
        const char *verify_sha = DEFAULT_VERIFY_SHA;
        gboolean migrated = FALSE;
        for (guint i = 0; i < BANK_ITEM_COUNT; i++) {
            if (!bank_items[i].editable)
                continue;
            if (g_strcmp0(bank_items[i].label, "Create SHA256") == 0 &&
                g_strcmp0(bank_items[i].command, create_sha) != 0) {
                bank_item_set(&bank_items[i], bank_items[i].label,
                              create_sha, TRUE, TRUE);
                migrated = TRUE;
            } else if (g_strcmp0(bank_items[i].label, "Verify SHA256") == 0 &&
                       g_strcmp0(bank_items[i].command, verify_sha) != 0) {
                bank_item_set(&bank_items[i], bank_items[i].label,
                              verify_sha, TRUE, TRUE);
                migrated = TRUE;
            }
        }
        if (migrated)
            bank_save();
    }
    bank_initialised = TRUE;
}

static char *
shell_quote_file(GFile *file)
{
    g_autofree char *path = g_file_get_path(file);
    if (path == NULL)
        path = g_file_get_uri(file);
    return g_shell_quote(path != NULL ? path : "");
}

static char *
expand_macro(AppState *state, const char *macro)
{
    g_autoptr(GString) out = g_string_new(NULL);
    g_autoptr(GPtrArray) files = dopen_lister_get_selected_files(state->active);
    g_autoptr(GFile) dir = dopen_lister_get_current_dir(state->active);
    DOpenLister *other = state->active == state->left ? state->right : state->left;
    g_autoptr(GFile) other_dir = dopen_lister_get_current_dir(other);

    for (const char *p = macro; *p != '\0'; p++) {
        if (*p != '%' || p[1] == '\0') {
            g_string_append_c(out, *p);
            continue;
        }
        p++;
        if (*p == '%') g_string_append_c(out, '%');
        else if (*p == 'f' || *p == 'n') {
            if (files->len > 0) {
                GFile *file = g_ptr_array_index(files, 0);
                if (*p == 'f') {
                    g_autofree char *q = shell_quote_file(file);
                    g_string_append(out, q);
                } else {
                    g_autofree char *name = g_file_get_basename(file);
                    g_autofree char *q = g_shell_quote(name != NULL ? name : "");
                    g_string_append(out, q);
                }
            }
        } else if (*p == 'F') {
            for (guint i = 0; i < files->len; i++) {
                g_autofree char *q = shell_quote_file(g_ptr_array_index(files, i));
                if (i > 0) g_string_append_c(out, ' ');
                g_string_append(out, q);
            }
        } else if (*p == 'd' || *p == 'D') {
            g_autofree char *q = shell_quote_file(*p == 'd' ? dir : other_dir);
            g_string_append(out, q);
        } else {
            g_string_append_c(out, '%');
            g_string_append_c(out, *p);
        }
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

static void
run_macro(AppState *state, const char *macro)
{
    g_autofree char *expanded = expand_macro(state, macro);
    g_autoptr(GError) error = NULL;
    const char *argv[] = { "/bin/sh", "-c", expanded, NULL };

    if (expanded == NULL || *expanded == '\0')
        return;
    if (!g_spawn_async(NULL, (char **)argv, NULL,
                       G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &error)) {
        GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(state->window),
            GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
            "Could not run custom command");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
            "%s", error->message);
        g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_window_destroy), dialog);
        gtk_window_present(GTK_WINDOW(dialog));
    }
}

static void
bank_refresh_buttons(AppState *state)
{
    for (guint i = 0; i < BANK_ITEM_COUNT; i++) {
        GtkWidget *button = bank_buttons[i].button;
        const Command *alternate;
        const char *label;
        gboolean sensitive;
        g_autofree char *tooltip = NULL;

        if (button == NULL)
            continue;
        alternate = state != NULL && state->alternate_bank_active
            ? alternate_for_item(&bank_items[i])
            : NULL;
        label = alternate != NULL ? alternate->label : bank_items[i].label;
        sensitive = alternate != NULL
            ? alternate->enabled
            : (bank_items[i].enabled || bank_items[i].editable);
        gtk_button_set_label(GTK_BUTTON(button), label);
        gtk_widget_set_sensitive(button, sensitive);

        if (bank_items[i].editable) {
            tooltip = g_strdup("Right-click to edit; drag to swap");
        } else {
            const Command *hint = alternate_for_item(&bank_items[i]);
            tooltip = hint != NULL
                ? g_strdup_printf("%s — hold Ctrl for %s",
                                  bank_items[i].label,
                                  hint->label)
                : g_strdup("Drag to swap");
        }
        gtk_widget_set_tooltip_text(button, tooltip);
    }
}

static void
on_custom_edit_response(GtkDialog *dialog, int response, gpointer user_data)
{
    BankButton *bb = user_data;
    GtkWidget *label_entry = g_object_get_data(G_OBJECT(dialog), "label-entry");
    GtkWidget *command_entry = g_object_get_data(G_OBJECT(dialog), "command-entry");

    if (response == GTK_RESPONSE_OK) {
        const char *label = gtk_editable_get_text(GTK_EDITABLE(label_entry));
        const char *command = gtk_editable_get_text(GTK_EDITABLE(command_entry));
        bank_item_set(&bank_items[bb->slot], label, command,
                      command != NULL && *command != '\0', TRUE);
        bank_save();
        bank_refresh_buttons(bb->state);
    }
    gtk_window_destroy(GTK_WINDOW(dialog));
}

static void
edit_custom_button(BankButton *bb)
{
    BankItem *item = &bank_items[bb->slot];
    GtkWidget *dialog, *box, *label_entry, *command_entry, *help;

    if (!item->editable) return;
    dialog = gtk_dialog_new_with_buttons("Edit custom button",
        GTK_WINDOW(bb->state->window), GTK_DIALOG_MODAL,
        "Cancel", GTK_RESPONSE_CANCEL, "Save", GTK_RESPONSE_OK, NULL);
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    label_entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(label_entry), item->label);
    gtk_entry_set_placeholder_text(GTK_ENTRY(label_entry), "Button label");
    command_entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(command_entry), item->command);
    gtk_entry_set_placeholder_text(GTK_ENTRY(command_entry), "Shell command or macro");
    help = gtk_label_new("Macros: %f first file, %F all selected, %d active drawer, %D opposite drawer, %n filename, %% percent. Internal actions use dopen:command, for example dopen:tooltypes.");
    gtk_label_set_wrap(GTK_LABEL(help), TRUE);
    gtk_label_set_xalign(GTK_LABEL(help), 0.0f);
    gtk_box_append(GTK_BOX(box), gtk_label_new("Label"));
    gtk_box_append(GTK_BOX(box), label_entry);
    gtk_box_append(GTK_BOX(box), gtk_label_new("Command / macro"));
    gtk_box_append(GTK_BOX(box), command_entry);
    gtk_box_append(GTK_BOX(box), help);
    gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), box);
    g_object_set_data(G_OBJECT(dialog), "label-entry", label_entry);
    g_object_set_data(G_OBJECT(dialog), "command-entry", command_entry);
    g_signal_connect(dialog, "response", G_CALLBACK(on_custom_edit_response), bb);
    gtk_window_present(GTK_WINDOW(dialog));
}

static void
on_bank_pressed(GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
    BankButton *bb = user_data;
    (void)n_press; (void)x; (void)y;
    if (gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)) == GDK_BUTTON_SECONDARY)
        edit_custom_button(bb);
}

static GdkContentProvider *
on_bank_drag_prepare(GtkDragSource *source, double x, double y, gpointer user_data)
{
    BankButton *bb = user_data;
    (void)source; (void)x; (void)y;
    return gdk_content_provider_new_typed(G_TYPE_UINT, bb->slot);
}

static gboolean
on_bank_drop(GtkDropTarget *target, const GValue *value, double x, double y, gpointer user_data)
{
    BankButton *dest = user_data;
    guint source_slot;
    BankItem tmp;
    (void)target; (void)x; (void)y;
    if (!G_VALUE_HOLDS_UINT(value)) return FALSE;
    source_slot = g_value_get_uint(value);
    if (source_slot >= BANK_ITEM_COUNT || source_slot == dest->slot) return FALSE;
    tmp = bank_items[source_slot];
    bank_items[source_slot] = bank_items[dest->slot];
    bank_items[dest->slot] = tmp;
    bank_save();
    bank_refresh_buttons(dest->state);
    return TRUE;
}

static void
on_command_clicked(GtkButton *button, gpointer user_data)
{
    AppState *state = user_data;
    guint slot = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "dopen-slot"));

    state->operations.active = state->active;
    if (slot >= BANK_ITEM_COUNT)
        return;
    if (state->alternate_bank_active) {
        const Command *alternate = alternate_for_item(&bank_items[slot]);
        if (alternate != NULL) {
            dopen_operation_run(alternate->command, &state->operations);
            return;
        }
    }
    if (bank_items[slot].editable &&
        g_str_has_prefix(bank_items[slot].command, "dopen:"))
        dopen_operation_run(bank_items[slot].command + strlen("dopen:"),
                            &state->operations);
    else if (bank_items[slot].editable)
        run_macro(state, bank_items[slot].command);
    else
        dopen_operation_run(bank_items[slot].command, &state->operations);
}

static GtkWidget *
make_group(AppState *state,
           const char *title,
           const char *css_class,
           guint start_slot,
           guint count)
{
    GtkWidget *frame = gtk_frame_new(title);
    GtkWidget *grid = gtk_grid_new();

    gtk_widget_add_css_class(frame, "command-group");
    gtk_widget_add_css_class(frame, css_class);
    gtk_widget_set_hexpand(frame, TRUE);
    gtk_widget_set_halign(frame, GTK_ALIGN_FILL);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 2);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_widget_set_hexpand(grid, TRUE);
    gtk_widget_set_margin_start(grid, 3);
    gtk_widget_set_margin_end(grid, 3);
    gtk_widget_set_margin_top(grid, 3);
    gtk_widget_set_margin_bottom(grid, 3);

    for (guint i = 0; i < count; i++) {
        guint slot = start_slot + i;
        GtkWidget *button = gtk_button_new_with_label(bank_items[slot].label);
        GtkGesture *click = gtk_gesture_click_new();
        GtkDragSource *drag = gtk_drag_source_new();
        GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_UINT, GDK_ACTION_MOVE);

        bank_buttons[slot].state = state;
        bank_buttons[slot].button = button;
        bank_buttons[slot].slot = slot;
        gtk_widget_set_hexpand(button, TRUE);
        gtk_widget_set_halign(button, GTK_ALIGN_FILL);
        gtk_widget_set_sensitive(button, bank_items[slot].enabled || bank_items[slot].editable);
        g_object_set_data(G_OBJECT(button), "dopen-slot", GUINT_TO_POINTER(slot));
        g_object_set_data(G_OBJECT(button), "dopen-command", bank_items[slot].command);
        g_signal_connect(button, "clicked", G_CALLBACK(on_command_clicked), state);
        /* Keep editing available after a custom command has been assigned.
         * A dedicated secondary-button gesture in capture phase prevents the
         * button click and drag controllers from swallowing the right-click. */
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_SECONDARY);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click),
                                                   GTK_PHASE_CAPTURE);
        g_signal_connect(click, "pressed", G_CALLBACK(on_bank_pressed), &bank_buttons[slot]);
        gtk_widget_add_controller(button, GTK_EVENT_CONTROLLER(click));
        gtk_drag_source_set_actions(drag, GDK_ACTION_MOVE);
        g_signal_connect(drag, "prepare", G_CALLBACK(on_bank_drag_prepare), &bank_buttons[slot]);
        gtk_widget_add_controller(button, GTK_EVENT_CONTROLLER(drag));
        g_signal_connect(drop, "drop", G_CALLBACK(on_bank_drop), &bank_buttons[slot]);
        gtk_widget_add_controller(button, GTK_EVENT_CONTROLLER(drop));
        gtk_grid_attach(GTK_GRID(grid), button, (int)(i % 2), (int)(i / 2), 1, 1);
    }
    gtk_frame_set_child(GTK_FRAME(frame), grid);
    return frame;
}

static GtkWidget *
make_command_bank(AppState *state)
{
    GtkWidget *bank = gtk_grid_new();
    if (!bank_initialised) bank_load();

    gtk_widget_add_css_class(bank, "command-bank");
    gtk_widget_set_hexpand(bank, TRUE);
    gtk_widget_set_halign(bank, GTK_ALIGN_FILL);
    gtk_grid_set_column_spacing(GTK_GRID(bank), 4);
    gtk_grid_set_column_homogeneous(GTK_GRID(bank), TRUE);

    gtk_grid_attach(GTK_GRID(bank), make_group(state, "Basic File Ops", "group-basic", 0, 12), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(bank), make_group(state, "Selection / Advanced", "group-advanced", 12, 12), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(bank), make_group(state, "Open / Applications", "group-app", 24, 12), 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(bank), make_group(state, "Archive / Tools", "group-archive", 36, 12), 3, 0, 1, 1);
    bank_refresh_buttons(state);
    return bank;
}

static gboolean
on_bank_modifier_pressed(GtkEventControllerKey *controller,
                         guint keyval,
                         guint keycode,
                         GdkModifierType modifiers,
                         gpointer user_data)
{
    AppState *state = user_data;
    (void)controller;
    (void)keycode;
    (void)modifiers;

    if ((keyval == GDK_KEY_Control_L || keyval == GDK_KEY_Control_R) &&
        !state->alternate_bank_active) {
        state->alternate_bank_active = TRUE;
        bank_refresh_buttons(state);
    }
    return FALSE;
}

static void
on_bank_modifier_released(GtkEventControllerKey *controller,
                          guint keyval,
                          guint keycode,
                          GdkModifierType modifiers,
                          gpointer user_data)
{
    AppState *state = user_data;
    (void)controller;
    (void)keycode;
    (void)modifiers;

    if ((keyval == GDK_KEY_Control_L || keyval == GDK_KEY_Control_R) &&
        state->alternate_bank_active) {
        state->alternate_bank_active = FALSE;
        bank_refresh_buttons(state);
    }
}

static void
on_window_active_changed(GObject *object,
                         GParamSpec *pspec,
                         gpointer user_data)
{
    AppState *state = user_data;
    (void)pspec;

    if (!gtk_window_is_active(GTK_WINDOW(object)) &&
        state->alternate_bank_active) {
        state->alternate_bank_active = FALSE;
        bank_refresh_buttons(state);
    }
}

static void
install_bank_modifier_controller(AppState *state)
{
    GtkEventController *controller = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
    g_signal_connect(controller,
                     "key-pressed",
                     G_CALLBACK(on_bank_modifier_pressed),
                     state);
    g_signal_connect(controller,
                     "key-released",
                     G_CALLBACK(on_bank_modifier_released),
                     state);
    gtk_widget_add_controller(state->window, controller);
    g_signal_connect(state->window,
                     "notify::is-active",
                     G_CALLBACK(on_window_active_changed),
                     state);
}

static gboolean
shortcut_command(GtkWidget *widget, GVariant *args, gpointer user_data)
{
    AppState *state = user_data;
    const char *command = g_variant_get_string(args, NULL);
    (void)widget;
    state->operations.active = state->active;
    dopen_operation_run(command, &state->operations);
    return TRUE;
}

static gboolean
shortcut_go_up(GtkWidget *widget, GVariant *args, gpointer user_data)
{
    AppState *state = user_data;
    (void)widget;
    (void)args;
    dopen_lister_go_up(state->active);
    return TRUE;
}

static gboolean
shortcut_focus_left(GtkWidget *widget, GVariant *args, gpointer user_data)
{
    AppState *state = user_data;
    (void)widget;
    (void)args;
    on_lister_active(state->left, state);
    gtk_widget_grab_focus(dopen_lister_get_widget(state->left));
    return TRUE;
}

static gboolean
shortcut_focus_right(GtkWidget *widget, GVariant *args, gpointer user_data)
{
    AppState *state = user_data;
    (void)widget;
    (void)args;
    on_lister_active(state->right, state);
    gtk_widget_grab_focus(dopen_lister_get_widget(state->right));
    return TRUE;
}

static gboolean
shortcut_focus_address(GtkWidget *widget, GVariant *args, gpointer user_data)
{
    AppState *state = user_data;
    (void)widget;
    (void)args;
    dopen_lister_focus_address(state->active);
    return TRUE;
}

static gboolean
shortcut_toggle_hidden(GtkWidget *widget, GVariant *args, gpointer user_data)
{
    AppState *state = user_data;
    (void)widget;
    (void)args;
    gtk_switch_set_active(state->hidden_switch,
                          !gtk_switch_get_active(state->hidden_switch));
    return TRUE;
}

static gboolean
shortcut_open_opposite(GtkWidget *widget, GVariant *args, gpointer user_data)
{
    AppState *state = user_data;
    DOpenLister *opposite = state->active == state->left ? state->right : state->left;
    g_autoptr(GPtrArray) selected = NULL;
    g_autoptr(GFileInfo) info = NULL;
    g_autoptr(GError) error = NULL;
    g_autofree char *location = NULL;

    (void)widget;
    (void)args;
    selected = dopen_lister_get_selected_files(state->active);
    if (selected->len != 1)
        return TRUE;

    GFile *file = g_ptr_array_index(selected, 0);
    info = g_file_query_info(file,
                             G_FILE_ATTRIBUTE_STANDARD_TYPE,
                             G_FILE_QUERY_INFO_NONE,
                             NULL,
                             &error);
    if (info == NULL || g_file_info_get_file_type(info) != G_FILE_TYPE_DIRECTORY)
        return TRUE;

    location = g_file_get_path(file);
    if (location == NULL)
        location = g_file_get_uri(file);
    if (location != NULL)
        dopen_lister_open_path(opposite, location);
    return TRUE;
}

static gboolean
shortcut_swap_listers(GtkWidget *widget, GVariant *args, gpointer user_data)
{
    AppState *state = user_data;
    g_autoptr(GFile) left_dir = dopen_lister_get_current_dir(state->left);
    g_autoptr(GFile) right_dir = dopen_lister_get_current_dir(state->right);
    g_autofree char *left = NULL;
    g_autofree char *right = NULL;

    (void)widget;
    (void)args;
    left = g_file_get_path(left_dir);
    if (left == NULL)
        left = g_file_get_uri(left_dir);
    right = g_file_get_path(right_dir);
    if (right == NULL)
        right = g_file_get_uri(right_dir);
    if (left != NULL && right != NULL) {
        dopen_lister_open_path(state->left, right);
        dopen_lister_open_path(state->right, left);
    }
    return TRUE;
}

static void
add_shortcut(GtkShortcutController *controller,
             guint keyval,
             GdkModifierType modifiers,
             GtkShortcutFunc callback,
             gpointer user_data,
             GVariant *args)
{
    GtkShortcutTrigger *trigger = gtk_keyval_trigger_new(keyval, modifiers);
    GtkShortcutAction *action = gtk_callback_action_new(callback,
                                                         user_data,
                                                         NULL);
    GtkShortcut *shortcut = gtk_shortcut_new(trigger, action);
    if (args != NULL)
        gtk_shortcut_set_arguments(shortcut, args);
    gtk_shortcut_controller_add_shortcut(controller, shortcut);
}

static void
add_command_shortcut(GtkShortcutController *controller,
                     guint keyval,
                     GdkModifierType modifiers,
                     const char *command,
                     AppState *state)
{
    add_shortcut(controller,
                 keyval,
                 modifiers,
                 shortcut_command,
                 state,
                 g_variant_new_string(command));
}

static void
install_shortcuts(AppState *state)
{
    GtkEventController *event_controller = gtk_shortcut_controller_new();
    GtkShortcutController *controller = GTK_SHORTCUT_CONTROLLER(event_controller);
    GdkModifierType ctrl = GDK_CONTROL_MASK;
    GdkModifierType shift = GDK_SHIFT_MASK;
    GdkModifierType alt = GDK_ALT_MASK;

    gtk_shortcut_controller_set_scope(controller, GTK_SHORTCUT_SCOPE_GLOBAL);

    add_command_shortcut(controller, GDK_KEY_c, ctrl, "copy", state);
    add_command_shortcut(controller, GDK_KEY_m, ctrl, "move", state);
    add_command_shortcut(controller, GDK_KEY_F2, 0, "rename", state);
    add_command_shortcut(controller, GDK_KEY_d, ctrl, "delete", state);
    add_command_shortcut(controller, GDK_KEY_Delete, 0, "delete", state);
    add_command_shortcut(controller, GDK_KEY_z, ctrl, "undo", state);
    add_command_shortcut(controller, GDK_KEY_d, ctrl | shift, "duplicate", state);
    add_command_shortcut(controller, GDK_KEY_n, ctrl | shift, "mkdir", state);
    add_command_shortcut(controller, GDK_KEY_n, ctrl, "newfile", state);
    add_command_shortcut(controller, GDK_KEY_l, ctrl, "link", state);

    add_command_shortcut(controller, GDK_KEY_Return, 0, "open", state);
    add_shortcut(controller, GDK_KEY_Return, ctrl,
                 shortcut_open_opposite, state, NULL);
    add_shortcut(controller, GDK_KEY_Up, alt, shortcut_go_up, state, NULL);
    add_shortcut(controller, GDK_KEY_Left, alt, shortcut_focus_left, state, NULL);
    add_shortcut(controller, GDK_KEY_Right, alt, shortcut_focus_right, state, NULL);
    add_shortcut(controller, GDK_KEY_Tab, ctrl, shortcut_swap_listers, state, NULL);
    add_shortcut(controller, GDK_KEY_g, ctrl, shortcut_focus_address, state, NULL);

    add_command_shortcut(controller, GDK_KEY_a, ctrl, "selectall", state);
    add_command_shortcut(controller, GDK_KEY_a, ctrl | shift, "selectnone", state);
    add_command_shortcut(controller, GDK_KEY_i, ctrl, "invert", state);

    add_command_shortcut(controller, GDK_KEY_F3, 0, "protect", state);
    add_command_shortcut(controller, GDK_KEY_F4, 0, "edit", state);
    add_command_shortcut(controller, GDK_KEY_o, ctrl | shift, "openwith", state);
    add_command_shortcut(controller, GDK_KEY_e, ctrl, "execute", state);
    add_command_shortcut(controller, GDK_KEY_t, ctrl, "terminal", state);
    add_command_shortcut(controller, GDK_KEY_Return, alt, "info", state);
    add_command_shortcut(controller, GDK_KEY_t, alt, "tooltypes", state);

    add_command_shortcut(controller, GDK_KEY_f, ctrl, "search", state);
    add_command_shortcut(controller, GDK_KEY_c, ctrl | shift, "compare", state);
    add_command_shortcut(controller, GDK_KEY_k, ctrl, "checksum", state);
    add_command_shortcut(controller, GDK_KEY_s, ctrl | shift, "syncpreview", state);
    add_shortcut(controller, GDK_KEY_h, ctrl, shortcut_toggle_hidden, state, NULL);

    add_command_shortcut(controller, GDK_KEY_e, ctrl | shift, "extracthere", state);
    add_command_shortcut(controller, GDK_KEY_e, alt | shift, "extract", state);
    add_command_shortcut(controller, GDK_KEY_l, ctrl | shift, "makelha", state);
    add_command_shortcut(controller, GDK_KEY_z, ctrl | shift, "makezip", state);
    add_command_shortcut(controller, GDK_KEY_t, ctrl | shift, "testarc", state);
    add_command_shortcut(controller, GDK_KEY_i, ctrl | shift, "listarc", state);

    state->file_shortcuts = event_controller;
    gtk_widget_add_controller(state->window, event_controller);
}

static void
state_free(gpointer data)
{
    AppState *state = data;
    if(state->mount_status_timer)g_source_remove(state->mount_status_timer);
    dopen_pfs3_manager_free(state->pfs3);
    dopen_operation_context_clear(&state->operations);
    g_clear_object(&state->text_css_provider);
    g_free(state->settings_path);
    g_free(state);
}

static gboolean
point_in_widget(GtkWidget *from, GtkWidget *widget, double x, double y, double *local_y)
{
    graphene_point_t source = GRAPHENE_POINT_INIT((float)x, (float)y);
    graphene_point_t local;

    if (!gtk_widget_compute_point(from, widget, &source, &local))
        return FALSE;
    if (local.x < 0.0f || local.y < 0.0f ||
        local.x >= (float)gtk_widget_get_width(widget) ||
        local.y >= (float)gtk_widget_get_height(widget))
        return FALSE;
    if (local_y != NULL)
        *local_y = local.y;
    return TRUE;
}

static DOpenLister *
lister_at_drop_point(AppState *state, GtkWidget *drop_widget,
                     double x, double y, double *local_y)
{
    if (point_in_widget(drop_widget, dopen_lister_get_widget(state->left),
                        x, y, local_y))
        return state->left;
    if (point_in_widget(drop_widget, dopen_lister_get_widget(state->right),
                        x, y, local_y))
        return state->right;
    return NULL;
}

static GdkDragAction
on_listers_drop_motion(GtkDropTarget *target, double x, double y, gpointer user_data)
{
    AppState *state = user_data;
    GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    double local_y = 0.0;
    DOpenLister *destination = lister_at_drop_point(state, widget, x, y, &local_y);

    return destination != NULL ? dopen_lister_drag_motion(destination, local_y) : 0;
}

static gboolean
on_listers_drop(GtkDropTarget *target, const GValue *value,
                double x, double y, gpointer user_data)
{
    AppState *state = user_data;
    GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    double local_y = 0.0;
    DOpenLister *destination;

    if (!G_VALUE_HOLDS_STRING(value))
        return FALSE;
    destination = lister_at_drop_point(state, widget, x, y, &local_y);
    return destination != NULL &&
           dopen_lister_drop_text(destination, g_value_get_string(value), local_y);
}

static void
workspace_changed(GObject *object, GParamSpec *spec, gpointer data)
{
    AppState *state = data;
    (void)object; (void)spec;
    GtkWidget *selected = gtk_stack_get_visible_child(GTK_STACK(state->pages));
    if (state->file_shortcuts)
        gtk_event_controller_set_propagation_phase(state->file_shortcuts,
            selected == state->files_page ? GTK_PHASE_BUBBLE : GTK_PHASE_NONE);
    if (selected == state->disk_page)
        dopen_disk_show(NULL);
    else if (selected == state->collection_page &&
             !gtk_widget_get_first_child(state->collection_page)) {
        GtkWidget *child = dopen_collection_create(GTK_WINDOW(state->window));
        gtk_widget_set_vexpand(child,TRUE);
        gtk_box_append(GTK_BOX(state->collection_page),child);
    }
}

static void
disk_open_volume(const char *path, int index, gboolean writable, gboolean linux_open, gpointer data)
{
    AppState *state = data;
    g_autoptr(GFile) image = g_file_new_for_path(path);
    if (dopen_pfs3_open_partition(state->pfs3,image,index,writable,linux_open ? NULL : state->active) && !linux_open)
        gtk_stack_set_visible_child(GTK_STACK(state->pages),state->files_page);
}

static void
disk_show_linux(const char *path, gpointer data)
{
    AppState *state = data;
    g_autoptr(GFile) image = g_file_new_for_path(path);
    dopen_pfs3_show_mounted_linux(state->pfs3,image);
}

static void
disk_eject_volume(const char *path, gpointer data)
{
    AppState *state = data;
    g_autoptr(GFile) image = g_file_new_for_path(path);
    if (dopen_pfs3_eject_image(state->pfs3,image)) dopen_disk_show(path);
}

static gboolean
disk_files_mounted(const char *path,gpointer data)
{
    return dopen_pfs3_has_image(((AppState *)data)->pfs3,path);
}

static void
disk_use_for_games(const char *path,const char *part,gpointer data)
{
    AppState *state=data;
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->collection_page);
    dopen_collection_open_partition(path,part);
}

static gboolean
update_mount_status(gpointer data)
{
    AppState *state=data;
    g_autofree char *files=dopen_pfs3_mount_status(state->pfs3);
    g_autofree char *games=dopen_collection_mount_status();
    g_autofree char *text=files&&games?g_strjoin("  |  ",files,games,NULL):g_strdup(files?files:games?games:"No Amiga drives open");
    if(g_strcmp0(text,gtk_label_get_text(GTK_LABEL(state->mount_status)))){
        gtk_label_set_text(GTK_LABEL(state->mount_status),text);
        gtk_widget_set_tooltip_text(state->mount_status,text);
    }
    return G_SOURCE_CONTINUE;
}

static void
manage_disk_clicked(GtkButton *button, gpointer data)
{
    AppState *state = data;
    (void)button;
    g_autoptr(GPtrArray) selection = dopen_lister_get_selected_files(state->active);
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->disk_page);
    if (selection && selection->len == 1) {
        GFile *file = g_ptr_array_index(selection,0);
        g_autofree char *path = g_file_get_path(file);
        if (path && dopen_pfs3_is_image(file)) dopen_disk_show(path);
    }
}

static void
on_activate(GtkApplication *application, gpointer user_data)
{
    GtkWindow *existing = gtk_application_get_active_window(application);
    if (existing) { gtk_window_present(existing); return; }
    AppState *state = g_new0(AppState, 1);
    guint appearance;
    double text_scale;
    gboolean show_hidden;
    GtkWidget *window;
    GtkWidget *header;
    GtkWidget *title;
    GtkWidget *settings_button;
    GtkWidget *root;
    GtkWidget *outer;
    GtkWidget *listers;
    AmiDrives *drives;
    const char *source_path;
    const char *destination_path;
    int window_width;
    int window_height;
    int drive_width;
    gboolean start_maximized;

    (void)user_data;

    state->settings_path = g_build_filename(g_get_user_config_dir(),
                                             "dopen",
                                             "settings.ini",
                                             NULL);
    appearance = load_appearance(state);
    text_scale = load_text_scale(state);
    show_hidden = load_show_hidden(state);
    state->show_hidden = show_hidden;
    load_window_state(state,
                      &window_width,
                      &window_height,
                      &drive_width,
                      &start_maximized);
    install_css(application);
    apply_appearance(state, appearance, FALSE);
    apply_text_scale(state, text_scale, FALSE);

    window = gtk_application_window_new(application);
    state->window = window;
    gtk_window_set_title(GTK_WINDOW(window), "DOpen 2.0");
    gtk_widget_add_css_class(window, "dopen-window");
    gtk_window_set_default_size(GTK_WINDOW(window), window_width, window_height);
    g_object_set_data_full(G_OBJECT(window),
                           "dopen-state",
                           state,
                           state_free);
    g_signal_connect(window,
                     "close-request",
                     G_CALLBACK(on_window_close_request),
                     state);

    header = gtk_header_bar_new();
    title = gtk_label_new("DOpen 2.0");
    gtk_widget_add_css_class(title, "title");
    gtk_widget_set_margin_top(title, 4);
    gtk_widget_set_margin_bottom(title, 4);
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), title);


    settings_button = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(settings_button),
                                  "emblem-system-symbolic");
    gtk_widget_set_tooltip_text(settings_button, "Settings");
    state->settings_popover = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(state->settings_popover),
                          make_settings_popover(state, appearance, text_scale, show_hidden));
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(settings_button),
                                state->settings_popover);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), settings_button);
    gtk_window_set_titlebar(GTK_WINDOW(window), header);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    state->pages = gtk_stack_new();
    gtk_widget_set_vexpand(state->pages,TRUE);
    state->files_page = root;
    state->disk_page = gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    state->collection_page = gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    gtk_stack_add_titled(GTK_STACK(state->pages),root,"files","Files");
    gtk_stack_add_titled(GTK_STACK(state->pages),state->disk_page,"disks","Amiga drives");
    gtk_stack_add_titled(GTK_STACK(state->pages),state->collection_page,"whdget","Games & demos");
    GtkWidget *switcher = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher),GTK_STACK(state->pages));
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header),switcher);
    GtkWidget *shell=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    gtk_box_append(GTK_BOX(shell),state->pages);
    gtk_box_append(GTK_BOX(shell),gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    state->mount_status=gtk_label_new("No Amiga drives open");
    gtk_label_set_ellipsize(GTK_LABEL(state->mount_status),PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_xalign(GTK_LABEL(state->mount_status),0);
    gtk_widget_set_margin_start(state->mount_status,8);
    gtk_widget_set_margin_end(state->mount_status,8);
    gtk_widget_set_margin_top(state->mount_status,3);
    gtk_widget_set_margin_bottom(state->mount_status,3);
    gtk_box_append(GTK_BOX(shell),state->mount_status);
    gtk_window_set_child(GTK_WINDOW(window),shell);
    dopen_workspace_setup(GTK_WINDOW(window),state->disk_page,disk_open_volume,disk_show_linux,disk_eject_volume,disk_use_for_games,disk_files_mounted,state);

    outer = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    state->outer_paned = outer;
    gtk_widget_set_vexpand(outer, TRUE);
    gtk_widget_set_hexpand(outer, TRUE);
    gtk_paned_set_position(GTK_PANED(outer), drive_width);
    gtk_paned_set_resize_start_child(GTK_PANED(outer), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(outer), FALSE);
    gtk_box_append(GTK_BOX(root), outer);

    drives = ami_drives_new(GTK_WINDOW(window), on_drive_open, state);
    state->drives = drives;
    source_path = ami_drives_get_path(drives, 0);
    destination_path = ami_drives_get_path(drives, 1);
    if (source_path == NULL)
        source_path = g_get_home_dir();
    if (destination_path == NULL)
        destination_path = source_path;

    state->left = dopen_lister_new("Source",
                                 source_path,
                                 show_hidden,
                                 on_lister_active,
                                 state);
    state->right = dopen_lister_new("Destination",
                                  destination_path,
                                  show_hidden,
                                  on_lister_active,
                                  state);
    state->active = state->left;
    dopen_lister_set_active(state->left, TRUE);
    dopen_lister_set_active(state->right, FALSE);
    state->operations.window = GTK_WINDOW(window);
    state->operations.source = state->left;
    state->operations.destination = state->right;
    state->operations.active = state->left;
    state->operations.drives = drives;
    state->pfs3 = dopen_pfs3_manager_new(GTK_WINDOW(window),
                                         state->left,
                                         state->right,
                                         drives);
    state->operations.image_actions_func = on_image_actions;
    state->operations.image_actions_data = state->pfs3;
    dopen_lister_set_file_activate_func(state->left,
                                      on_lister_file_activated,
                                      state);
    dopen_lister_set_file_activate_func(state->right,
                                      on_lister_file_activated,
                                      state);
    dopen_lister_set_opposite_open_func(state->left,
                                      on_lister_open_opposite,
                                      state);
    dopen_lister_set_opposite_open_func(state->right,
                                      on_lister_open_opposite,
                                      state);
    dopen_lister_set_drop_files_func(state->left,
                                   on_lister_drop_files,
                                   state);
    dopen_lister_set_drop_files_func(state->right,
                                   on_lister_drop_files,
                                   state);

    gtk_paned_set_start_child(GTK_PANED(outer),
                              ami_drives_get_widget(drives));

    listers = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_position(GTK_PANED(listers), 565);
    gtk_paned_set_start_child(GTK_PANED(listers),
                              dopen_lister_get_widget(state->left));
    gtk_paned_set_end_child(GTK_PANED(listers),
                            dopen_lister_get_widget(state->right));
    {
        GtkDropTarget *lister_drop = gtk_drop_target_new(
            G_TYPE_STRING,
            GDK_ACTION_COPY | GDK_ACTION_MOVE);
        g_signal_connect(lister_drop, "motion",
                         G_CALLBACK(on_listers_drop_motion), state);
        g_signal_connect(lister_drop, "drop",
                         G_CALLBACK(on_listers_drop), state);
        gtk_widget_add_controller(listers, GTK_EVENT_CONTROLLER(lister_drop));
    }
    gtk_paned_set_end_child(GTK_PANED(outer), listers);

    GtkWidget *disk_button = gtk_button_new_with_label("Manage selected HDF…");
    gtk_widget_set_tooltip_text(disk_button,"Open Disk Manager for the selected image, or create a new drive");
    gtk_widget_set_halign(disk_button,GTK_ALIGN_START);
    gtk_widget_set_margin_start(disk_button,8);
    gtk_widget_set_margin_top(disk_button,4);
    g_signal_connect(disk_button,"clicked",G_CALLBACK(manage_disk_clicked),state);
    gtk_box_append(GTK_BOX(root),disk_button);
    gtk_box_append(GTK_BOX(root), make_command_bank(state));
    install_bank_modifier_controller(state);
    install_shortcuts(state);
    g_signal_connect(state->pages,"notify::visible-child",G_CALLBACK(workspace_changed),state);
    state->mount_status_timer=g_timeout_add(750,update_mount_status,state);
    if (start_maximized)
        gtk_window_maximize(GTK_WINDOW(window));
    gtk_window_present(GTK_WINDOW(window));
}

int
main(int argc, char **argv)
{
    g_autoptr(GtkApplication) app = gtk_application_new(
        "org.dopen.dopen",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
