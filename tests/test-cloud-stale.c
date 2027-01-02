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
static void local_rclone_mount(void)
{
    if(access("/dev/fuse",R_OK|W_OK)!=0 || !dopen_cloud_rclone_available()){
        g_test_skip("No usable FUSE device or rclone; stale namespace tests still run.");return;
    }
    g_autofree char *root=g_dir_make_tmp("dopen-local-cloud-XXXXXX",NULL);
    g_autofree char *backing=g_build_filename(root,"backing",NULL);
    g_autofree char *other=g_build_filename(root,"other",NULL);
    g_autofree char *config=g_build_filename(root,"rclone.conf",NULL);
    g_mkdir(backing,0700);g_mkdir(other,0700);
    g_autofree char *record=g_build_filename(backing,"record.txt",NULL);
    g_file_set_contents(record,"local cloud fixture",-1,NULL);
    g_autofree char *conf=g_strdup_printf("[fixture]\ntype = alias\nremote = %s\n[replacement]\ntype = alias\nremote = %s\n",backing,other);
    g_assert_true(g_file_set_contents(config,conf,-1,NULL));
    g_setenv("RCLONE_CONFIG",config,TRUE);
    g_autoptr(GError) error=NULL;
    g_autoptr(DOpenCloudMountResult) mount=dopen_cloud_mount_remote("fixture",&error);
    if(error)g_test_message("rclone mount: %s",error->message);
    g_assert_no_error(error);g_assert_nonnull(mount);
    g_autofree char *remote=g_build_filename(mount->mount_path,"record.txt",NULL),*contents=NULL;
    g_assert_true(dopen_cloud_check_path(remote,&error));
    g_assert_true(g_file_get_contents(remote,&contents,NULL,&error));
    g_assert_cmpstr(contents,==,"local cloud fixture");
    g_assert_true(dopen_cloud_unmount_path(mount->mount_path,&error));
    g_assert_no_error(error);
    g_assert_false(dopen_cloud_check_path(remote,&error));g_clear_error(&error);
    /* Mount a different local alias at the exact cached path, without
     * re-registering it. Identity mismatch must remain closed. */
    char *argv[]={"rclone","mount","replacement:",mount->mount_path,"--daemon","--daemon-wait=20s",NULL};
    gint status=0;g_autofree char *stderr_text=NULL;
    g_assert_true(g_spawn_sync(NULL,argv,NULL,G_SPAWN_SEARCH_PATH,NULL,NULL,NULL,&stderr_text,&status,&error));
    if(stderr_text && *stderr_text)g_test_message("%s",stderr_text);
    g_assert_true(g_spawn_check_wait_status(status,&error));
    g_assert_false(dopen_cloud_check_path(remote,&error));g_clear_error(&error);
    /* The old mount path must not be accepted as the originally requested remote. */
    g_autoptr(DOpenCloudMountResult) refused=dopen_cloud_mount_remote("fixture",&error);
    g_assert_null(refused);g_assert_nonnull(error);g_clear_error(&error);
    char *unmount[]={"fusermount3","-u",mount->mount_path,NULL};
    g_assert_true(g_spawn_sync(NULL,unmount,NULL,G_SPAWN_SEARCH_PATH,NULL,NULL,NULL,NULL,&status,&error));
    g_assert_true(g_spawn_check_wait_status(status,&error));
    g_remove(record);g_remove(config);g_rmdir(backing);g_rmdir(other);g_rmdir(root);
}
int main(int argc, char **argv)
{
    g_autofree char *cache = g_dir_make_tmp("dopen-cloud-test-XXXXXX", NULL);
    g_setenv("XDG_CACHE_HOME", cache, TRUE);
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/cloud/stale-namespace", stale_mount);
    g_test_add_func("/cloud/local-rclone-mount-detach-swap",local_rclone_mount);
    return g_test_run();
}
