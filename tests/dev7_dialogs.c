/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/operations.c"

static void pump(void){while(g_main_context_iteration(NULL,FALSE));}
static GtkDialog *find_dialog(const char *title)
{
    GListModel *model=gtk_window_get_toplevels();
    for(guint i=0;i<g_list_model_get_n_items(model);i++){
        GtkWindow *win=g_list_model_get_item(model,i);
        if(GTK_IS_DIALOG(win) && g_strcmp0(gtk_window_get_title(win),title)==0)return GTK_DIALOG(win);
        g_object_unref(win);
    }
    g_error("Missing dialog: %s",title);
    return NULL;
}
static void collect_entries(GtkWidget *widget,GPtrArray *out)
{
    if(GTK_IS_ENTRY(widget))g_ptr_array_add(out,widget);
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child))
        collect_entries(child,out);
}
static GtkWidget *find_button(GtkWidget *widget,const char *label)
{
    if(GTK_IS_BUTTON(widget) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(widget)),label)==0)return widget;
    for(GtkWidget *child=gtk_widget_get_first_child(widget);child;child=gtk_widget_get_next_sibling(child)){
        GtkWidget *found=find_button(child,label);if(found)return found;
    }
    return NULL;
}
static void run_named(DOpenOperationContext *ctx,const char *command,const char *title,const char *pattern,gboolean apply)
{
    dopen_operation_run(command,ctx);pump();
    g_autoptr(GtkDialog) dialog=find_dialog(title);
    g_autoptr(GPtrArray) fields=g_ptr_array_new();
    collect_entries(GTK_WIDGET(dialog),fields);
    g_assert_cmpuint(fields->len,==,3); /* batch pattern and two editable previews */
    gtk_editable_set_text(GTK_EDITABLE(g_ptr_array_index(fields,0)),pattern);
    GtkWidget *preview=find_button(GTK_WIDGET(dialog),"Preview names");g_assert_nonnull(preview);
    g_signal_emit_by_name(preview,"clicked");
    g_assert_true(g_str_has_prefix(gtk_editable_get_text(GTK_EDITABLE(g_ptr_array_index(fields,1))),"new-"));
    gtk_dialog_response(dialog,apply?GTK_RESPONSE_OK:GTK_RESPONSE_CANCEL);pump();
}
static void put(const char *dir,const char *name,const char *bytes)
{
    g_autofree char *path=g_build_filename(dir,name,NULL);
    g_assert_true(g_file_set_contents(path,bytes,-1,NULL));
}
static void expect(const char *dir,const char *name,const char *bytes)
{
    g_autofree char *path=g_build_filename(dir,name,NULL),*actual=NULL;
    if(bytes){g_assert_true(g_file_get_contents(path,&actual,NULL,NULL));g_assert_cmpstr(actual,==,bytes);}
    else g_assert_false(g_file_test(path,G_FILE_TEST_EXISTS));
}
int main(void)
{
    gtk_init();
    g_autofree char *root=g_dir_make_tmp("dopen-dialog-XXXXXX",NULL);
    g_autofree char *left=g_build_filename(root,"left",NULL),*right=g_build_filename(root,"right",NULL);
    g_autofree char *data=g_build_filename(root,"data",NULL);
    g_setenv("XDG_DATA_HOME",data,TRUE);
    g_mkdir(left,0700);g_mkdir(right,0700);
    put(left,"alpha.txt","alpha");put(left,"beta.txt","beta");
    GtkWidget *window=gtk_window_new(),*box=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    DOpenLister *l=dopen_lister_new("Source",left,FALSE,NULL,NULL),*r=dopen_lister_new("Destination",right,FALSE,NULL,NULL);
    gtk_box_append(GTK_BOX(box),dopen_lister_get_widget(l));gtk_box_append(GTK_BOX(box),dopen_lister_get_widget(r));
    gtk_window_set_child(GTK_WINDOW(window),box);gtk_window_present(GTK_WINDOW(window));pump();
    DOpenOperationContext ctx={.window=GTK_WINDOW(window),.source=l,.destination=r,.active=l};
    dopen_lister_select_pattern(l,"#?.txt",FALSE);
    run_named(&ctx,"copyas","Destination name","new-{name}",FALSE);
    expect(right,"new-alpha.txt",NULL);expect(left,"alpha.txt","alpha");
    run_named(&ctx,"copyas","Destination name","new-{name}",TRUE);
    expect(right,"new-alpha.txt","alpha");expect(right,"new-beta.txt","beta");
    dopen_lister_select_pattern(l,"#?.txt",FALSE);
    run_named(&ctx,"clone","Destination name","new-{name}",TRUE);
    expect(left,"new-alpha.txt","alpha");expect(left,"new-beta.txt","beta");
    /* Rename two clones using per-item preview fields. */
    dopen_lister_select_none(l);dopen_lister_select_pattern(l,"new-#?.txt",FALSE);
    run_named(&ctx,"rename","Rename selected items","new-renamed-{name}",TRUE);
    expect(left,"new-alpha.txt",NULL);expect(left,"new-renamed-new-alpha.txt","alpha");
    dopen_lister_select_none(l);dopen_lister_select_pattern(l,"(alpha|beta).txt",FALSE);
    run_named(&ctx,"moveas","Destination name","new-moved-{name}",TRUE);
    expect(left,"alpha.txt",NULL);expect(right,"new-moved-alpha.txt","alpha");expect(right,"new-moved-beta.txt","beta");
    dopen_lister_select_none(l);dopen_lister_select_pattern(l,"new-renamed-#?.txt",FALSE);
    dopen_operation_run("delete",&ctx);pump();
    g_autoptr(GtkDialog) trash=find_dialog("Move to recoverable Trash?");
    gtk_dialog_response(trash,GTK_RESPONSE_CANCEL);pump();
    expect(left,"new-renamed-new-alpha.txt","alpha");
    dopen_operation_context_clear(&ctx);
    gtk_window_destroy(GTK_WINDOW(window));
    g_autoptr(GFile) cleanup=g_file_new_for_path(root);delete_tree_file(cleanup,NULL);
    g_print("PASS batch Copy As, Clone, Rename, Move As, cancel and default Delete confirmation\n");
    return 0;
}
