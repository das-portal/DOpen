#define _POSIX_C_SOURCE 200809L
#include <gtk/gtk.h>
#include <unistd.h>
#include <glib/gstdio.h>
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
    char *tmp = g_dir_make_tmp("dopen-test-XXXXXX",NULL);
    g_assert_cmpint(g_chdir(tmp),==,0);
    DOpenOperationContext ctx = {0};
    ConflictState conflicts = {0};
    UndoEntry *undo = undo_entry_new("Move");
    GError *error = NULL;
    g_assert_cmpint(g_mkdir("drawer",0700),==,0);
    g_assert_cmpint(symlink("drawer","alias"),==,0);
    g_assert_true(transfer_overlaps(g_file_new_for_path("drawer"),g_file_new_for_path("alias/subdir"),TRUE));
    g_assert_true(g_file_set_contents("source","original",-1,NULL));
    g_assert_true(g_file_set_contents("source.uaem","meta",-1,NULL));
    GFile *source = g_file_new_for_path("source"), *dest = g_file_new_for_path("dest");
    g_assert_cmpint(transfer_one_to_target(&ctx,source,dest,TRUE,TRUE,"Move",
                    &conflicts,undo,&error),==,TRANSFER_FAILED);
    g_assert_error(error,G_IO_ERROR,G_IO_ERROR_FAILED);
    g_clear_error(&error);
    char *contents = NULL;
    g_assert_true(g_file_get_contents("dest",&contents,NULL,NULL));
    g_assert_cmpstr(contents,==,"original");
    g_print("PASS overlap and failed sidecar rollback\n");

    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    DOpenLister *left = dopen_lister_new("Left",tmp,FALSE,NULL,NULL);
    DOpenLister *right = dopen_lister_new("Right",tmp,FALSE,NULL,NULL);
    AmiDrives *drives = ami_drives_new(window,NULL,NULL);
    DOpenPFS3Manager *m = dopen_pfs3_manager_new(window,left,right,drives);
    GFile *image = g_file_new_for_path(argv[1]);
    g_assert_true(dopen_pfs3_browse(m,image,left));
    gint64 until = g_get_monotonic_time()+30*G_TIME_SPAN_SECOND;
    GFile *dir = NULL;
    while (g_get_monotonic_time()<until) {
        g_main_context_iteration(NULL,FALSE);
        g_clear_object(&dir);
        dir = dopen_lister_get_current_dir(left);
        if (dir && g_strcmp0(g_file_peek_path(dir),tmp)!=0) break;
        g_usleep(10000);
    }
    g_assert_nonnull(dir);
    g_assert_cmpstr(g_file_peek_path(dir),!=,tmp);
    g_assert_false(dopen_lister_is_read_only(left));
    GFile *file = g_file_get_child(dir,"DOpenTest");
    g_assert_true(copy_tree_to(dest,file,G_FILE_COPY_NONE,&error));
    g_assert_true(dopen_pfs3_browse(m,image,right));
    g_assert_true(g_file_equal(dir,dopen_lister_get_current_dir(right)));
    g_assert_true(dopen_pfs3_unmount_all(m));
    dopen_pfs3_manager_free(m);
    g_print("PASS GTK writable mount, copy, second pane reuse and eject\n");
    return 0;
}
