/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/operations.c"

static void put(const char *path,const char *bytes)
{
    g_assert_true(g_file_set_contents(path,bytes,-1,NULL));
}
static void expect(const char *path,const char *bytes)
{
    g_autofree char *actual=NULL;
    g_assert_true(g_file_get_contents(path,&actual,NULL,NULL));
    g_assert_cmpstr(actual,==,bytes);
}
int main(void)
{
    g_autofree char *root=g_dir_make_tmp("dopen-dev7-XXXXXX",NULL);
    g_autofree char *data=g_build_filename(root,"data",NULL);
    g_autofree char *cache=g_build_filename(root,"cache",NULL);
    g_setenv("XDG_DATA_HOME",data,TRUE);g_setenv("XDG_CACHE_HOME",cache,TRUE);
    g_autoptr(GError) error=NULL;
    g_autoptr(GRegex) pattern=dopen_pattern_compile("#?.(txt|doc)",&error);
    g_assert_no_error(error);g_assert_nonnull(pattern);
    g_assert_true(dopen_pattern_matches(pattern,"ALPHA.TXT"));
    g_assert_true(dopen_pattern_matches(pattern,"other.doc"));
    g_assert_false(dopen_pattern_matches(pattern,"excluded.bin"));
    g_assert_null(dopen_pattern_compile("~(#?.txt)",&error));g_clear_error(&error);

    g_autofree char *srcpath=g_build_filename(root,"Sub.txt",NULL);
    g_autofree char *destpath=g_build_filename(root,"target",NULL);
    g_autofree char *sub=g_build_filename(srcpath,"nested",NULL);
    g_assert_cmpint(g_mkdir_with_parents(sub,0700),==,0);
    g_autofree char *match=g_build_filename(sub,"alpha.txt",NULL);
    g_autofree char *uaem=g_strconcat(match,".uaem",NULL);
    g_autofree char *skip=g_build_filename(sub,"excluded.bin",NULL);
    g_autofree char *tomatch=g_build_filename(destpath,"nested","alpha.txt",NULL);
    g_autofree char *toside=g_strconcat(tomatch,".uaem",NULL);
    g_autofree char *toskip=g_build_filename(destpath,"nested","excluded.bin",NULL);
    put(match,"matching");put(uaem,"metadata");put(skip,"excluded");
    g_autoptr(GFile) src=g_file_new_for_path(srcpath),dest=g_file_new_for_path(destpath);
    ConflictState conflicts={0};
    UndoEntry *undo=undo_entry_new("filtered");
    g_assert_cmpint(transfer_filtered_target(NULL,src,dest,FALSE,"Copy",&conflicts,undo,"#?.txt",&error),==,TRANSFER_DONE);
    g_assert_no_error(error);expect(tomatch,"matching");expect(toside,"metadata");expect(skip,"excluded");
    g_assert_false(g_file_test(toskip,G_FILE_TEST_EXISTS));
    for(gint i=(gint)undo->actions->len-1;i>=0;i--)g_assert_true(undo_action_execute(g_ptr_array_index(undo->actions,i),&error));
    g_assert_no_error(error);undo_entry_free(undo);
    g_assert_false(g_file_test(destpath,G_FILE_TEST_EXISTS));
    undo=undo_entry_new("filtered move");
    g_assert_cmpint(transfer_filtered_target(NULL,src,dest,TRUE,"Move",&conflicts,undo,"*.txt",&error),==,TRANSFER_DONE);
    g_assert_no_error(error);expect(tomatch,"matching");expect(toside,"metadata");expect(skip,"excluded");
    g_assert_false(g_file_test(match,G_FILE_TEST_EXISTS));g_assert_false(g_file_test(toskip,G_FILE_TEST_EXISTS));
    for(gint i=(gint)undo->actions->len-1;i>=0;i--)g_assert_true(undo_action_execute(g_ptr_array_index(undo->actions,i),&error));
    undo_entry_free(undo);expect(match,"matching");expect(uaem,"metadata");expect(skip,"excluded");
    g_autofree char *expanded=expand_name_pattern("{stem}-{n}{ext}","alpha.txt",4);
    g_assert_cmpstr(expanded,==,"alpha-5.txt");

    g_autofree char *stale=g_build_filename(cache,"dopen","cloud-mounts","fake",NULL);
    g_assert_cmpint(g_mkdir_with_parents(stale,0700),==,0);
    g_autofree char *stale_target=g_build_filename(stale,"alpha.txt",NULL);
    g_autoptr(GFile) cloud=g_file_new_for_path(stale_target);
    g_autoptr(GFile) local=g_file_new_for_path(match);
    gboolean preserve=FALSE;
    g_assert_false(move_tree_to(local,cloud,&preserve,&error));
    g_assert_nonnull(error);g_clear_error(&error);expect(match,"matching");
    g_assert_false(g_file_test(stale_target,G_FILE_TEST_EXISTS));

    g_autofree char *trashpath=g_build_filename(root,"recover-me",NULL);
    put(trashpath,"recoverable");
    g_autoptr(GFile) trash=g_file_new_for_path(trashpath);
    g_assert_true(trash_one_to_home(trash,&error));g_assert_no_error(error);
    put(trashpath,"occupied");
    UndoAction action={.type=UNDO_RESTORE_TRASH,.path=trashpath};
    g_assert_false(undo_action_execute(&action,&error));g_clear_error(&error);expect(trashpath,"occupied");
    g_remove(trashpath);
    g_assert_true(undo_central_trash(trash,trashpath,&error));g_assert_no_error(error);expect(trashpath,"recoverable");
    g_rmdir(stale);g_autofree char *mounts=g_path_get_dirname(stale);g_rmdir(mounts);
    g_autoptr(GFile) cleanup=g_file_new_for_path(root);
    g_assert_true(delete_tree_file(cleanup,&error));g_assert_no_error(error);
    g_print("PASS operation filter copy/move/undo, companion preservation, naming, stale cloud move and central Trash restore\n");
    return 0;
}
