/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "cloud.h"
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <unistd.h>

static void stale_mount(void)
{
    g_autofree char *root = g_build_filename(g_get_user_cache_dir(), "dopen", "cloud-mounts", "fake-stale", NULL);
    g_autofree char *child = g_build_filename(root, "sentinel", NULL);
    g_autofree char *contents = NULL;
    g_autoptr(GError) error = NULL;
    g_assert_cmpint(g_mkdir_with_parents(root, 0700), ==, 0);
    g_assert_true(g_file_set_contents(child, "preserve", -1, NULL));
    g_assert_true(dopen_cloud_path_is_mount(child));
    g_assert_false(dopen_cloud_check_path(child, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CLOSED);
    g_assert_true(g_file_get_contents(child, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, "preserve");
    g_assert_true(dopen_cloud_check_path("/tmp/ordinary-local", NULL));
    g_autofree char *alias=g_build_filename(g_get_user_cache_dir(),"alias",NULL);
    g_assert_cmpint(symlink(root,alias),==,0);
    g_autofree char *alias_target=g_build_filename(alias,"new-file",NULL);
    g_clear_error(&error);
    g_assert_false(dopen_cloud_check_path(alias_target,&error));
    g_assert_error(error,G_IO_ERROR,G_IO_ERROR_CLOSED);
    g_remove(alias);
    g_remove(child);
    g_rmdir(root);
}
int main(int argc, char **argv)
{
    g_autofree char *cache = g_dir_make_tmp("dopen-cloud-test-XXXXXX", NULL);
    g_setenv("XDG_CACHE_HOME", cache, TRUE);
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/cloud/stale-namespace", stale_mount);
    return g_test_run();
}
