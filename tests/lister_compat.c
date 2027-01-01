/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Link with the application's non-main objects; run under xvfb-run. */
#include "../src/lister.c"
#include <glib/gstdio.h>

static void test_toggle_paint_refresh(void)
{
    g_autofree char *dir = g_dir_make_tmp("dopen-lister-XXXXXX", NULL);
    g_autofree char *a = g_build_filename(dir, "a", NULL);
    g_autofree char *b = g_build_filename(dir, "b", NULL);
    g_file_set_contents(a, "a", -1, NULL);
    g_file_set_contents(b, "bb", -1, NULL);
    DOpenLister *self = dopen_lister_new("test", dir, FALSE, NULL, NULL);
    g_object_ref_sink(self->root);
    GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(self->list_box), 0);
    GtkListBoxRow *second = gtk_list_box_get_row_at_index(GTK_LIST_BOX(self->list_box), 1);
    gtk_list_box_select_row(GTK_LIST_BOX(self->list_box), first);
    gtk_list_box_select_row(GTK_LIST_BOX(self->list_box), second);
    dopen_lister_refresh(self);
    g_autoptr(GPtrArray) selected = dopen_lister_get_selected_files(self);
    g_assert_cmpuint(selected->len, ==, 2);
    /* Refresh discards entries that disappeared without losing surviving ones. */
    g_remove(a);
    dopen_lister_refresh(self);
    g_clear_pointer(&selected, g_ptr_array_unref);
    selected = dopen_lister_get_selected_files(self);
    g_assert_cmpuint(selected->len, ==, 1);
    dopen_lister_open_path(self, "/");
    dopen_lister_go_back(self);
    g_assert_true(g_file_equal(self->current_dir, self->listed_dir));
    g_clear_pointer(&selected, g_ptr_array_unref);
    selected = dopen_lister_get_selected_files(self);
    g_assert_cmpuint(selected->len, ==, 1);
    dopen_lister_clear_buffers(self);
    g_assert_cmpuint(self->back_history->len, ==, 0);
    g_assert_cmpuint(self->forward_history->len, ==, 0);
    g_object_unref(self->root);
    g_remove(b); g_rmdir(dir);
}

static void test_sort_mixed(void)
{
    EntryData dir = { .display_name = "z", .type = G_FILE_TYPE_DIRECTORY };
    EntryData file = { .display_name = "a", .type = G_FILE_TYPE_REGULAR };
    EntryData *dp = &dir, *fp = &file;
    DOpenLister self = { .directories_first = TRUE, .sort_mode = DOPEN_SORT_NAME_ASC };
    g_assert_cmpint(entry_data_compare(&dp, &fp, &self), <, 0);
    self.directories_first = FALSE;
    g_assert_cmpint(entry_data_compare(&dp, &fp, &self), >, 0);
}

int main(int argc, char **argv)
{
    gtk_init();
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/lister/refresh-buffers", test_toggle_paint_refresh);
    g_test_add_func("/lister/mixed-sort", test_sort_mixed);
    return g_test_run();
}
