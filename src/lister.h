/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef struct _DOpenLister DOpenLister;
typedef void (*DOpenListerActiveFunc)(DOpenLister *lister, gpointer user_data);
typedef gboolean (*DOpenListerFileActivateFunc)(DOpenLister *lister,
                                                GFile *file,
                                                gpointer user_data);
typedef void (*DOpenListerOppositeOpenFunc)(DOpenLister *lister,
                                           GFile *directory,
                                           gpointer user_data);
typedef gboolean (*DOpenListerDropFilesFunc)(DOpenLister *target,
                                            DOpenLister *source,
                                            GPtrArray *files,
                                            GFile *destination,
                                            gboolean move,
                                            gpointer user_data);

DOpenLister *dopen_lister_new(const char *title,
                          const char *initial_path,
                          gboolean show_hidden,
                          DOpenListerActiveFunc active_func,
                          gpointer user_data);
GtkWidget *dopen_lister_get_widget(DOpenLister *lister);
void dopen_lister_set_file_activate_func(DOpenLister *lister,
                                       DOpenListerFileActivateFunc activate_func,
                                       gpointer user_data);
void dopen_lister_set_opposite_open_func(DOpenLister *lister,
                                       DOpenListerOppositeOpenFunc open_func,
                                       gpointer user_data);
void dopen_lister_set_drop_files_func(DOpenLister *lister,
                                    DOpenListerDropFilesFunc drop_func,
                                    gpointer user_data);
void dopen_lister_open_path(DOpenLister *lister, const char *path);
gboolean dopen_lister_open_navigable(DOpenLister *lister, GFile *file);
void dopen_lister_go_up(DOpenLister *lister);
void dopen_lister_focus_address(DOpenLister *lister);
void dopen_lister_refresh(DOpenLister *lister);
void dopen_lister_set_status(DOpenLister *lister, const char *message);
GFile *dopen_lister_get_current_dir(DOpenLister *lister); /* new ref */
GPtrArray *dopen_lister_get_selected_files(DOpenLister *lister); /* GFile refs */
void dopen_lister_select_all(DOpenLister *lister);
void dopen_lister_select_none(DOpenLister *lister);
void dopen_lister_invert_selection(DOpenLister *lister);
const char *dopen_lister_get_title(DOpenLister *lister);
gboolean dopen_lister_is_read_only(DOpenLister *lister);
gboolean dopen_lister_is_archive_view(DOpenLister *lister);
GFile *dopen_lister_get_archive_file(DOpenLister *lister); /* new ref */
void dopen_lister_set_active(DOpenLister *lister, gboolean active);
void dopen_lister_set_show_hidden(DOpenLister *lister, gboolean show_hidden);
gboolean dopen_lister_get_show_hidden(DOpenLister *lister);
gboolean dopen_lister_is_cloud(DOpenLister *lister);

DOpenLister *dopen_lister_get_drag_origin(void);
GdkDragAction dopen_lister_drag_motion(DOpenLister *target, double local_y);
gboolean dopen_lister_drop_text(DOpenLister *target, const char *text, double local_y);

G_END_DECLS
