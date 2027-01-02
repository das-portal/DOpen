/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Real X11 right clicks exercise the production gesture/menu and dispatch. */
#define DOPEN_TEST_ENTRY dev8_drag_main
#include "dev8_drag.c"
#undef DOPEN_TEST_ENTRY

static GtkWidget *command_button(GtkWidget *w,const char *command)
{
    if(GTK_IS_BUTTON(w) && g_strcmp0(g_object_get_data(G_OBJECT(w),"dopen-command"),command)==0)return w;
    for(GtkWidget *c=gtk_widget_get_first_child(w);c;c=gtk_widget_get_next_sibling(c)){
        GtkWidget *found=command_button(c,command);if(found)return found;
    }
    return NULL;
}
static GtkWidget *menu(AppState *s,DOpenLister *l,const char *name)
{
    g_print("Right click %s: %s\n",dopen_lister_get_title(l),name?name:"blank");
    Point p=name?row_point(s,l,name):blank_point(s,l);
    gulong xid=gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(s->window)));
    g_autofree char *command=g_strdup_printf("xdotool windowfocus %lu mousemove --window %lu %d %d click 3",xid,xid,p.x,p.y);
    input(command);
    GtkWidget *popover=find_type(dopen_lister_get_widget(l),GTK_TYPE_POPOVER);
    /* The sort menu may already own a different popover. Find menu by its command. */
    GtkWidget *button=command_button(dopen_lister_get_widget(l),name?"contextopen":"mkdir");
    g_assert_nonnull(button);
    for(popover=button;popover && !GTK_IS_POPOVER(popover);popover=gtk_widget_get_parent(popover));
    g_assert_nonnull(popover);g_assert_true(gtk_widget_get_visible(popover));
    g_assert_true(s->active==l);
    return popover;
}
static void activate(GtkWidget *popover,const char *command)
{
    g_print("Context action %s\n",command);
    GtkWidget *button=command_button(popover,command);
    g_assert_nonnull(button);g_assert_true(gtk_widget_get_sensitive(button));
    g_signal_emit_by_name(button,"clicked");settle();
}
static GtkDialog *dialog_with(const char *key)
{
    GListModel *all=gtk_window_get_toplevels();
    for(guint i=0;i<g_list_model_get_n_items(all);i++){
        GtkWidget *w=g_list_model_get_item(all,i);
        gboolean match=GTK_IS_DIALOG(w) && gtk_widget_get_visible(w) && (!key || g_object_get_data(G_OBJECT(w),key));
        g_object_unref(w);if(match)return GTK_DIALOG(w);
    }
    g_error("Missing dialog: %s",key?key:"any");return NULL;
}
static void accept_name(const char *name)
{
    GtkDialog *d=dialog_with(NULL);
    GtkWidget *e=find_type(GTK_WIDGET(d),GTK_TYPE_ENTRY);g_assert_nonnull(e);
    gtk_editable_set_text(GTK_EDITABLE(e),name);
    gtk_dialog_response(d,GTK_RESPONSE_OK);settle();
}
static void dismiss(GtkWidget *popover)
{
    gtk_popover_popdown(GTK_POPOVER(popover));settle();
}
int main(void)
{
    g_autofree char *root=g_dir_make_tmp("dopen-dev11-context-XXXXXX",NULL);
    g_autofree char *left=g_build_filename(root,"left",NULL),*right=g_build_filename(root,"right",NULL);
    g_autofree char *data=g_build_filename(root,"data",NULL),*config=g_build_filename(root,"config",NULL);
    g_setenv("XDG_DATA_HOME",data,TRUE);g_setenv("XDG_CONFIG_HOME",config,TRUE);
    put(left,"alpha.txt","alpha");put(left,"beta.txt","beta");drawer(left,"Drawer");
    put(right,"other.txt","other");
    put(root,"archived.txt","archive payload");
    put(root,"archived.txt.uaem","----rwed 2020-01-02 03:04:05.00 archive comment\n");
    g_autofree char *archive=g_build_filename(left,"Sample.lha",NULL),*member=g_build_filename(root,"archived.txt",NULL);
    const char *args[]={"dopen-lha-helper","create",archive,"store",member,NULL};
    g_autoptr(GSubprocess) process=g_subprocess_newv(args,G_SUBPROCESS_FLAGS_NONE,NULL);
    g_assert_true(g_subprocess_wait_check(process,NULL,NULL));
    gtk_init();
    /* Use a harmless private desktop handler rather than a real GUI editor. */
    g_autofree char *viewer=g_build_filename(root,"viewer",NULL),*opened=g_build_filename(root,"opened",NULL);
    g_autofree char *quoted=g_shell_quote(opened);
    g_autofree char *script=g_strdup_printf("#!/bin/sh\nprintf '%%s' \"$1\" > %s\n",quoted);
    g_assert_true(g_file_set_contents(viewer,script,-1,NULL));
    g_assert_cmpint(g_chmod(viewer,0700),==,0);
    g_autoptr(GError) app_error=NULL;
    g_autoptr(GAppInfo) app=g_app_info_create_from_commandline(viewer,"Dev11 fixture viewer",G_APP_INFO_CREATE_NONE,&app_error);
    g_assert_no_error(app_error);g_assert_nonnull(app);
    g_assert_true(g_app_info_set_as_default_for_type(app,"text/plain",&app_error));
    g_assert_no_error(app_error);
    AppState s={0};s.window=gtk_window_new();g_object_set_data(G_OBJECT(s.window),"dopen-state",&s);
    s.left=dopen_lister_new("Left",left,FALSE,on_lister_active,&s);
    s.right=dopen_lister_new("Right",right,FALSE,on_lister_active,&s);
    s.operations=(DOpenOperationContext){.window=GTK_WINDOW(s.window),.source=s.left,.destination=s.right,.active=s.left};
    dopen_lister_set_context_func(s.left,on_lister_context,&s);
    dopen_lister_set_context_func(s.right,on_lister_context,&s);
    GtkWidget *paned=gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_start_child(GTK_PANED(paned),dopen_lister_get_widget(s.left));
    gtk_paned_set_end_child(GTK_PANED(paned),dopen_lister_get_widget(s.right));
    gtk_paned_set_position(GTK_PANED(paned),650);
    gtk_window_set_child(GTK_WINDOW(s.window),paned);gtk_window_set_default_size(GTK_WINDOW(s.window),1400,950);
    gtk_window_present(GTK_WINDOW(s.window));settle();on_lister_active(s.left,&s);

    Point filepoint=row_point(&s,s.left,"alpha.txt");
    gulong xid=gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(s.window)));
    g_autofree char *doubleclick=g_strdup_printf("xdotool windowfocus %lu mousemove --window %lu %d %d click --repeat 2 --delay 75 1",xid,xid,filepoint.x,filepoint.y);
    input(doubleclick);
    g_autofree char *alpha=g_build_filename(left,"alpha.txt",NULL);
    expect(root,"opened",alpha);
    dopen_lister_select_all(s.left);
    GtkWidget *p=menu(&s,s.left,"alpha.txt");
    g_autoptr(GPtrArray) selected=dopen_lister_get_selected_files(s.left);
    g_assert_cmpuint(selected->len,==,4);
    g_assert_false(gtk_widget_get_sensitive(command_button(p,"openwith")));
    dismiss(p);
    dopen_lister_select_none(s.left);
    p=menu(&s,s.left,"alpha.txt");
    g_clear_pointer(&selected,g_ptr_array_unref);selected=dopen_lister_get_selected_files(s.left);
    g_assert_cmpuint(selected->len,==,1);
    g_assert_nonnull(command_button(p,"rename"));g_assert_nonnull(command_button(p,"delete"));
    g_assert_nonnull(command_button(p,"createarchive"));g_assert_nonnull(command_button(p,"info"));
    activate(p,"openwith");
    GtkDialog *dialog=dialog_with(NULL);
    g_assert_true(GTK_IS_APP_CHOOSER_DIALOG(dialog));
    gtk_dialog_response(dialog,GTK_RESPONSE_CANCEL);settle();
    p=menu(&s,s.left,"alpha.txt");activate(p,"copy");
    expect(right,"alpha.txt","alpha");undo(&s);expect(right,"alpha.txt",NULL);
    p=menu(&s,s.left,"alpha.txt");activate(p,"move");
    expect(right,"alpha.txt","alpha");expect(left,"alpha.txt",NULL);
    undo(&s);expect(right,"alpha.txt",NULL);expect(left,"alpha.txt","alpha");
    p=menu(&s,s.left,"alpha.txt");activate(p,"info");
    dialog=dialog_with(NULL);gtk_dialog_response(dialog,GTK_RESPONSE_CLOSE);settle();
    p=menu(&s,s.left,"alpha.txt");activate(p,"rename");
    dialog=dialog_with(NULL);gtk_dialog_response(dialog,GTK_RESPONSE_CANCEL);settle();
    p=menu(&s,s.left,"alpha.txt");activate(p,"delete");
    dialog=dialog_with(NULL);gtk_dialog_response(dialog,GTK_RESPONSE_OK);settle();
    expect(left,"alpha.txt",NULL);undo(&s);expect(left,"alpha.txt","alpha");
    p=menu(&s,s.left,"alpha.txt");activate(p,"clipboardcopy");
    p=menu(&s,s.right,NULL);activate(p,"clipboardpaste");
    expect(right,"alpha.txt","alpha");undo(&s);expect(right,"alpha.txt",NULL);
    p=menu(&s,s.right,"other.txt");dismiss(p);
    p=menu(&s,s.right,NULL);
    g_clear_pointer(&selected,g_ptr_array_unref);selected=dopen_lister_get_selected_files(s.right);
    g_assert_cmpuint(selected->len,==,1);
    g_assert_null(command_button(p,"delete"));
    activate(p,"mkdir");accept_name("New Drawer");
    g_autofree char *newdir=g_build_filename(right,"New Drawer",NULL);
    g_assert_true(g_file_test(newdir,G_FILE_TEST_IS_DIR));
    p=menu(&s,s.right,NULL);activate(p,"newfile");accept_name("plain");
    expect(right,"plain","");
    p=menu(&s,s.right,NULL);activate(p,"newtext");accept_name("Note");expect(right,"Note.txt","");
    p=menu(&s,s.right,NULL);activate(p,"newdocx");accept_name("Document");
    g_autofree char *docx=g_build_filename(right,"Document.docx",NULL);g_assert_true(g_file_test(docx,G_FILE_TEST_EXISTS));
    p=menu(&s,s.right,NULL);activate(p,"newodt");accept_name("Document");
    g_autofree char *odt=g_build_filename(right,"Document.odt",NULL);g_assert_true(g_file_test(odt,G_FILE_TEST_EXISTS));
    p=menu(&s,s.right,NULL);activate(p,"newarchive");accept_name("Empty");
    g_autofree char *empty=g_build_filename(right,"Empty.lha",NULL);g_assert_true(g_file_test(empty,G_FILE_TEST_EXISTS));
    p=menu(&s,s.right,NULL);g_assert_nonnull(command_button(p,"terminal"));activate(p,"refresh");
    p=menu(&s,s.left,"beta.txt");activate(p,"createarchive");
    dialog=dialog_with("dopen-create-archive-data");
    gtk_dialog_response(dialog,GTK_RESPONSE_OK);settle();
    g_autofree char *created=g_build_filename(left,"beta.lha",NULL);
    g_assert_true(g_file_test(created,G_FILE_TEST_EXISTS));
    p=menu(&s,s.left,"Drawer");activate(p,"contextopen");
    g_autoptr(GFile) current=dopen_lister_get_current_dir(s.left);
    g_autofree char *base=g_file_get_basename(current);g_assert_cmpstr(base,==,"Drawer");
    dopen_lister_open_path(s.left,left);settle();
    puts("PASS real GTK row/blank menus, both listers, single/multiple selection, Linux default double click, Open With, context Copy/Move/Trash/Undo, Properties/Rename, clipboard/paste/Undo, valid creation actions and drawer Open");

    p=menu(&s,s.left,"Sample.lha");
    g_assert_nonnull(command_button(p,"addlha"));g_assert_nonnull(command_button(p,"testarc"));
    activate(p,"testarc");
    p=menu(&s,s.left,"Sample.lha");activate(p,"listarc");
    dialog=dialog_with(NULL);gtk_dialog_response(dialog,GTK_RESPONSE_CLOSE);settle();
    p=menu(&s,s.left,"Sample.lha");activate(p,"contextextract");
    dialog=dialog_with("dopen-extract-data");gtk_dialog_response(dialog,GTK_RESPONSE_OK);settle();
    expect(right,"archived.txt","archive payload");
    expect(right,"archived.txt.uaem","----rwed 2020-01-02 03:04:05.00 archive comment\n");
    p=menu(&s,s.left,"Sample.lha");activate(p,"extractdrawer");
    dialog=dialog_with("dopen-extract-data");gtk_dialog_response(dialog,GTK_RESPONSE_OK);settle();
    expect(left,"Sample/archived.txt","archive payload");
    expect(left,"Sample/archived.txt.uaem","----rwed 2020-01-02 03:04:05.00 archive comment\n");
    p=menu(&s,s.left,"Sample.lha");activate(p,"contextextracthere");
    dialog=dialog_with("dopen-extract-data");gtk_dialog_response(dialog,GTK_RESPONSE_OK);settle();
    expect(left,"archived.txt","archive payload");
    expect(left,"archived.txt.uaem","----rwed 2020-01-02 03:04:05.00 archive comment\n");
    p=menu(&s,s.left,"Sample.lha");activate(p,"contextopen");
    g_assert_true(dopen_lister_is_archive_view(s.left));g_assert_true(dopen_lister_is_read_only(s.left));
    p=menu(&s,s.left,NULL);
    g_assert_false(gtk_widget_get_sensitive(command_button(p,"mkdir")));
    g_assert_false(gtk_widget_get_sensitive(command_button(p,"clipboardpaste")));dismiss(p);
    p=menu(&s,s.left,"archived.txt");
    g_assert_false(gtk_widget_get_sensitive(command_button(p,"delete")));
    g_assert_true(gtk_widget_get_sensitive(command_button(p,"copy")));dismiss(p);
    dopen_lister_go_up(s.left);settle();g_assert_false(dopen_lister_is_archive_view(s.left));
    puts("PASS LHA test/information, opposite/current/new drawer extraction, read-only internal browsing and return");
    dopen_operation_context_clear(&s.operations);gtk_window_destroy(GTK_WINDOW(s.window));settle();
    return 0;
}
