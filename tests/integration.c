#define _POSIX_C_SOURCE 200809L
#include <gtk/gtk.h>
#include <linux/magic.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <glib/gstdio.h>
#include "pfs3_mount.h"
static gboolean fail_sidecar(GFile *src,GFile *dst,GFileCopyFlags flags,
 GCancellable *cancel,GFileProgressCallback cb,gpointer data,GError **error)
{
    g_autofree char *name = g_file_get_basename(src);
    if (g_str_equal(name,"source.uaem")) {
        g_assert_true(g_file_set_contents("source","new",-1,NULL));
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"sidecar fault");
        return FALSE;
    }
    return g_file_move(src,dst,flags,cancel,cb,data,error);
}
#define g_file_move fail_sidecar
#include "../src/operations.c"
#undef g_file_move
int main(int argc,char **argv)
{
    gtk_init();
    g_assert_cmpint(argc,==,2);
    g_autoptr(GFile) image = g_file_new_for_commandline_arg(argv[1]);
    g_autofree char *original_dir = g_get_current_dir();
    g_autofree char *tmp = g_dir_make_tmp("dopen-test-XXXXXX",NULL);
    g_assert_nonnull(tmp);
    g_assert_cmpint(g_chdir(tmp),==,0);
    DOpenOperationContext ctx = {0};
    ConflictState conflicts = {0};
    UndoEntry *undo = undo_entry_new("Move");
    g_autoptr(GError) error = NULL;
    g_assert_cmpint(g_mkdir("drawer",0700),==,0);
    g_assert_cmpint(symlink("drawer","alias"),==,0);
    g_assert_true(transfer_overlaps(g_file_new_for_path("drawer"),g_file_new_for_path("alias/subdir"),TRUE));
    g_assert_true(g_file_set_contents("drawer/inside","test",-1,NULL));
    g_assert_true(transfer_overlaps(g_file_new_for_path("alias/inside"),g_file_new_for_path("drawer"),FALSE));
    g_assert_true(g_file_set_contents("source","original",-1,NULL));
    g_assert_true(g_file_set_contents("source.uaem","meta",-1,NULL));
    g_autoptr(GFile) source = g_file_new_for_path("source");
    g_autoptr(GFile) dest = g_file_new_for_path("dest");
    g_assert_cmpint(transfer_one_to_target(&ctx,source,dest,TRUE,TRUE,"Move",
                    &conflicts,undo,&error),==,TRANSFER_FAILED);
    g_assert_error(error,G_IO_ERROR,G_IO_ERROR_FAILED);
    g_clear_error(&error);
    g_autofree char *contents = NULL;
    g_assert_true(g_file_get_contents("dest",&contents,NULL,NULL));
    g_assert_cmpstr(contents,==,"original");
    g_print("PASS overlap and failed sidecar rollback\n");

    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    DOpenLister *left = dopen_lister_new("Left",tmp,FALSE,NULL,NULL);
    DOpenLister *right = dopen_lister_new("Right",tmp,FALSE,NULL,NULL);
    AmiDrives *drives = ami_drives_new(window,NULL,NULL);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(box), ami_drives_get_widget(drives));
    gtk_box_append(GTK_BOX(box), dopen_lister_get_widget(left));
    gtk_box_append(GTK_BOX(box), dopen_lister_get_widget(right));
    gtk_window_set_child(window, box);
    gtk_window_present(window);
    DOpenPFS3Manager *m = dopen_pfs3_manager_new(window,left,right,drives);
    g_assert_true(dopen_pfs3_browse(m,image,left));
    gint64 until = g_get_monotonic_time()+30*G_TIME_SPAN_SECOND;
    g_autoptr(GFile) dir = NULL;
    while (g_get_monotonic_time()<until) {
        g_main_context_iteration(NULL,FALSE);
        g_clear_object(&dir);
        dir = dopen_lister_get_current_dir(left);
        if (dir && g_strcmp0(g_file_peek_path(dir),tmp)!=0) break;
        g_usleep(10000);
    }
    g_assert_nonnull(dir);
    g_assert_cmpstr(g_file_peek_path(dir),!=,tmp);
    struct statfs fs;
    g_assert_cmpint(statfs(g_file_peek_path(dir), &fs), ==, 0);
    g_assert_cmpuint(fs.f_type, ==, FUSE_SUPER_MAGIC);
    g_assert_false(dopen_lister_is_read_only(left));
    g_autoptr(GFile) file = g_file_get_child(dir,"DOpenTest");
    g_assert_true(copy_tree_to(dest,file,G_FILE_COPY_NONE,&error));
    g_assert_no_error(error);
    g_clear_pointer(&contents, g_free);
    g_assert_true(g_file_load_contents(file,NULL,&contents,NULL,NULL,&error));
    g_assert_no_error(error);
    g_assert_cmpstr(contents,==,"original");
    struct timespec stamp[2]={{.tv_nsec=UTIME_OMIT},{.tv_sec=946684800,.tv_nsec=340000000}};
    g_assert_cmpint(utimensat(AT_FDCWD,g_file_peek_path(file),stamp,0),==,0);
    struct stat stamped;
    g_assert_cmpint(stat(g_file_peek_path(file),&stamped),==,0);
    g_assert_cmpint(stamped.st_mtim.tv_sec,==,946684800);
    g_assert_cmpint(stamped.st_mtim.tv_nsec,==,340000000);
    g_print("PASS real mounted native DateStamp\n");
    g_assert_cmpint(symlink(g_file_peek_path(image), "same-image.hdf"), ==, 0);
    g_autoptr(GFile) alias = g_file_new_for_path("same-image.hdf");
    g_assert_true(dopen_pfs3_browse(m,alias,right));
    g_autoptr(GFile) right_dir = dopen_lister_get_current_dir(right);
    g_assert_true(g_file_equal(dir,right_dir));
    /* Real unexpected mount loss: keep both listers on the stale pathname.
     * A lazy unmount here is TEST ONLY, never used by the application. */
    g_autofree char *fuse = g_find_program_in_path("fusermount3");
    char *fault_argv[]={fuse,"-u","-z",(char *)g_file_peek_path(dir),NULL};
    int status=0;
    g_assert_true(g_spawn_sync(NULL,fault_argv,NULL,0,NULL,NULL,NULL,NULL,&status,&error));
    g_assert_no_error(error);
    g_assert_true(g_spawn_check_wait_status(status,&error));
    g_assert_no_error(error);
    g_assert_false(dopen_pfs3_check_file(dir,NULL));
    g_assert_true(dopen_lister_is_read_only(left));
    g_assert_true(dopen_lister_is_read_only(right));
    g_autoptr(GFile) lost_target=g_file_get_child(dir,"LostFile");
    for(int move=0;move<2;move++){
        g_assert_cmpint(transfer_one_to_target(&ctx,dest,lost_target,move,TRUE,"Fault",
                        &conflicts,undo,&error),==,TRANSFER_FAILED);
        g_assert_nonnull(error);g_clear_error(&error);
        g_assert_true(g_file_query_exists(dest,NULL));
    }
    g_autoptr(GFile) drawer=g_file_new_for_path("drawer");
    g_autoptr(GFile) lost_drawer=g_file_get_child(dir,"LostDrawer");
    g_assert_false(copy_tree_to(drawer,lost_drawer,G_FILE_COPY_NONE,&error));
    g_clear_error(&error);
    gboolean preserve=FALSE;
    g_assert_false(move_tree_to(drawer,lost_drawer,&preserve,&error));
    g_clear_error(&error);
    g_assert_true(g_file_test("drawer/inside",G_FILE_TEST_IS_REGULAR));
    struct stat backing;
    g_assert_cmpint(g_stat(g_file_peek_path(dir),&backing),==,0);
    g_assert_cmpuint(backing.st_mode&0777,==,0);
    /* Inspect the disposable protected directory, then re-protect it. */
    g_assert_cmpint(g_chmod(g_file_peek_path(dir),0700),==,0);
    GDir *empty=g_dir_open(g_file_peek_path(dir),0,&error);
    g_assert_no_error(error);g_assert_nonnull(empty);g_assert_null(g_dir_read_name(empty));g_dir_close(empty);
    g_assert_cmpint(g_chmod(g_file_peek_path(dir),0000),==,0);
    g_assert_true(dopen_pfs3_unmount_all(m));
    g_assert_false(g_file_query_exists(dir,NULL));
    g_print("PASS unexpected FUSE loss: both listers, copy/move and recursive copy/move refused; source intact and protected host directory empty\n");
    dopen_pfs3_manager_free(m);
    gtk_window_destroy(window);
    undo_entry_free(undo);
    dopen_operation_context_clear(&ctx);
    g_assert_cmpint(g_chdir(original_dir), ==, 0);
    g_autoptr(GFile) temp_dir = g_file_new_for_path(tmp);
    g_assert_true(delete_tree_file(temp_dir, &error));
    g_assert_no_error(error);
    g_print("PASS GTK writable mount, copy, second pane reuse and eject\n");
    return 0;
}
