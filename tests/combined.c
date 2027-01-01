/* Installed component inside the production DOpen host, with loopback DAT
 * and archive fixture. No test-only exports from the installed module. */
#define main dopen_main
#include "../src/main.c"
#undef main
#include <Python.h>
static void spin(unsigned ms){
    gint64 end=g_get_monotonic_time()+ms*1000L;
    do {while(g_main_context_iteration(NULL,FALSE)){}g_usleep(1000);}while(g_get_monotonic_time()<end);
}
static GtkWidget *button_named(GtkWidget *root,const char *label){
    if(GTK_IS_BUTTON(root)&&!g_strcmp0(gtk_button_get_label(GTK_BUTTON(root)),label))return root;
    for(GtkWidget *c=gtk_widget_get_first_child(root);c;c=gtk_widget_get_next_sibling(c)){
        GtkWidget *r=button_named(c,label);if(r)return r;
    }
    return NULL;
}
static GtkWindow *dialog_named(GtkWindow *owner,const char *title){
    GListModel *list=gtk_window_get_toplevels();
    for(guint i=0;i<g_list_model_get_n_items(list);i++){
        GtkWindow *w=g_list_model_get_item(list,i);
        if(w!=owner&&gtk_widget_get_visible(GTK_WIDGET(w))&&
            (title?!g_strcmp0(title,gtk_window_get_title(w)):GTK_IS_MESSAGE_DIALOG(w)))return w;
        g_object_unref(w);
    }return NULL;
}
static void response(GtkWindow *w,int code){
    GtkWidget *b=gtk_dialog_get_widget_for_response(GTK_DIALOG(w),code);
    g_assert_nonnull(b);g_signal_emit_by_name(b,"clicked");spin(200);
}
static void idle(GtkWidget *button){
    g_assert_nonnull(button);
    for(int i=0;i<3000&&!gtk_widget_is_sensitive(button);i++)spin(20);
    g_assert_true(gtk_widget_is_sensitive(button));spin(200);
}
static void run_python(const char *script){
    PyGILState_STATE gil=PyGILState_Ensure();
    g_assert_cmpint(PyRun_SimpleString(script),==,0);
    PyGILState_Release(gil);
}
int main(int argc,char **argv){
    g_assert_cmpint(argc,==,2);
    g_autoptr(GtkApplication) app=gtk_application_new("org.dopen.combinedtest",G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app),NULL,NULL));on_activate(app,NULL);spin(250);
    GtkWindow *window=gtk_application_get_active_window(app);
    AppState *state=g_object_get_data(G_OBJECT(window),"dopen-state");
    g_autoptr(GFile) image=g_file_new_for_path(argv[1]);
    g_assert_true(dopen_pfs3_open_partition(state->pfs3,image,2,TRUE,state->active));
    for(int i=0;i<500;i++){spin(20);g_autoptr(GFile) d=dopen_lister_get_current_dir(state->active);if(d&&strstr(g_file_peek_path(d),"pfs3-mounts"))break;}
    g_autoptr(GFile) current=dopen_lister_get_current_dir(state->active);
    g_assert_nonnull(strstr(g_file_peek_path(current),"pfs3-mounts"));
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->collection_page);spin(500);
    GtkWidget *update=button_named(state->collection_page,"Update catalogue");
    idle(update);
    dopen_collection_open_partition(argv[1],"2");spin(300);
    GtkWindow *d=dialog_named(window,NULL);g_assert_nonnull(d);
    gtk_dialog_response(GTK_DIALOG(d),GTK_RESPONSE_CLOSE);g_object_unref(d);
    g_assert_true(dopen_pfs3_unmount_all(state->pfs3));
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->disk_page);spin(150);
    g_assert_true(dopen_disk_show(argv[1]));spin(1800);
    run_python("import disk_workspace as d\n"
        "assert not d.view.busy and len(d.view.rows)==2\n"
        "d.view.select(1)\n"
        "before_free=d.view.rows[1][4]\n"
        "d.view.use_for_games()\n");
    spin(300);
    g_assert_true(gtk_stack_get_visible_child(GTK_STACK(state->pages))==state->collection_page);
    d=dialog_named(window,"Open Amiga HDF");g_assert_nonnull(d);
    GtkWidget *parts=g_object_get_data(G_OBJECT(d),"partitions");
    GtkWidget *p2=gtk_widget_get_next_sibling(gtk_widget_get_first_child(parts));
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(p2)));
    g_assert_cmpstr(g_object_get_data(G_OBJECT(p2),"partition"),==,"2");
    gtk_check_button_set_active(g_object_get_data(G_OBJECT(d),"confirm-closed"),TRUE);
    response(d,GTK_RESPONSE_APPLY);g_object_unref(d);idle(update);
    g_autofree char *mounted=dopen_collection_mount_status();
    g_assert_nonnull(mounted);g_assert_nonnull(strstr(mounted,"Games"));
    g_signal_emit_by_name(update,"clicked");idle(update);
    GtkWidget *download=button_named(state->collection_page,"Download");
    g_assert_nonnull(download);g_signal_emit_by_name(download,"clicked");spin(300);
    d=dialog_named(window,"Download missing archives");g_assert_nonnull(d);
    g_assert_nonnull(g_object_get_data(G_OBJECT(d),"transfer"));
    response(d,GTK_RESPONSE_APPLY);g_object_unref(d);idle(update);
    g_assert_null(dialog_named(window,NULL));
    GtkWidget *close=button_named(state->collection_page,"Close HDF");g_assert_true(gtk_widget_get_visible(close));
    g_signal_emit_by_name(close,"clicked");idle(update);
    g_assert_false(gtk_widget_get_visible(close));g_assert_null(dopen_collection_mount_status());
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->disk_page);spin(1800);
    run_python("assert not d.view.busy and d.view.rows[d.view.selected][0]=='2'\n"
        "assert d.view.rows[1][4]<before_free\n"
        "d.view.open_volume(False)\n");
    spin(700);
    g_assert_true(gtk_stack_get_visible_child(GTK_STACK(state->pages))==state->files_page);
    for(int i=0;i<500;i++){spin(20);g_clear_object(&current);current=dopen_lister_get_current_dir(state->active);if(current&&strstr(g_file_peek_path(current),"pfs3-mounts"))break;}
    g_assert_true(dopen_lister_is_read_only(state->active));
    g_assert_true(dopen_pfs3_unmount_all(state->pfs3));
    g_print("PASS combined installed host: competing Files write lock refused, selected Games partition, loopback download, clean close, refreshed selected meter and Files read-only reopen\n");
    return 0;
}
