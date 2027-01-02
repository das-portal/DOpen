/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Actual X11 mouse and keyboard events, not direct selection callbacks. */
#include "../src/lister.c"
#include <gdk/x11/gdkx.h>
#include <glib/gstdio.h>

static gboolean finished;
static void done(GObject *proc,GAsyncResult *result,gpointer opaque)
{
    (void)opaque;
    g_autoptr(GError) error=NULL;
    g_assert_true(g_subprocess_wait_check_finish(G_SUBPROCESS(proc),result,&error));
    finished=TRUE;
}
static void settle(void)
{
    gint64 until=g_get_monotonic_time()+550000;
    while(g_get_monotonic_time()<until){while(g_main_context_iteration(NULL,FALSE));g_usleep(1000);}
}
static void input(const char *command)
{
    g_auto(GStrv) argv=NULL;gint argc=0;g_autoptr(GError) error=NULL;
    g_assert_true(g_shell_parse_argv(command,&argc,&argv,&error));
    g_autoptr(GSubprocess) proc=g_subprocess_newv((const char *const *)argv,G_SUBPROCESS_FLAGS_NONE,&error);
    g_assert_no_error(error);g_assert_nonnull(proc);
    finished=FALSE;g_subprocess_wait_check_async(proc,NULL,done,NULL);
    while(!finished)g_main_context_iteration(NULL,TRUE);
    settle();
}
static void point(GtkWidget *widget,GtkWidget *window,int *x,int *y)
{
    graphene_point_t center=GRAPHENE_POINT_INIT(gtk_widget_get_width(widget)/2,gtk_widget_get_height(widget)/2),out;
    g_assert_true(gtk_widget_compute_point(widget,window,&center,&out));
    *x=(int)out.x;*y=(int)out.y;
}
static void count(DOpenLister *lister,guint n)
{
    g_autoptr(GPtrArray) files=dopen_lister_get_selected_files(lister);
    g_assert_cmpuint(files->len,==,n);
}
static guint opposite_opens;
static void open_other(DOpenLister *source,GFile *drawer,gpointer opaque)
{
    DOpenLister *destination=opaque;
    g_assert_true(source!=destination);
    g_assert_true(dopen_lister_open_navigable(destination,drawer));
    dopen_lister_set_active(source,FALSE);dopen_lister_set_active(destination,TRUE);
    opposite_opens++;
}
int main(void)
{
    gtk_init();
    g_autofree char *left=g_dir_make_tmp("dopen-input-left-XXXXXX",NULL);
    g_autofree char *right=g_dir_make_tmp("dopen-input-right-XXXXXX",NULL);
    const char *names[]={"alpha","beta","gamma"};
    for(guint i=0;i<G_N_ELEMENTS(names);i++){g_autofree char *p=g_build_filename(left,names[i],NULL);g_file_set_contents(p,"x",-1,NULL);}
    GtkWidget *window=gtk_window_new(),*box=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
    DOpenLister *l=dopen_lister_new("Left",left,FALSE,NULL,NULL);
    DOpenLister *r=dopen_lister_new("Right",right,FALSE,NULL,NULL);
    gtk_widget_set_hexpand(l->root,TRUE);gtk_widget_set_hexpand(r->root,TRUE);
    gtk_box_append(GTK_BOX(box),l->root);gtk_box_append(GTK_BOX(box),r->root);
    gtk_window_set_child(GTK_WINDOW(window),box);gtk_window_set_default_size(GTK_WINDOW(window),1000,600);
    gtk_window_present(GTK_WINDOW(window));settle();
    GdkSurface *surface=gtk_native_get_surface(GTK_NATIVE(window));
    gulong xid=gdk_x11_surface_get_xid(surface);
    int x,y1,unused,y3;
    point(GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(l->list_box),0)),window,&x,&y1);
    point(GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(l->list_box),2)),window,&unused,&y3);
    dopen_lister_focus_address(l);
    g_autofree char *click=g_strdup_printf("xdotool windowfocus %lu key Return mousemove --window %lu %d %d click 1",xid,xid,x,y1);
    input(click);
    GtkWidget *focus=gtk_root_get_focus(GTK_ROOT(window));
    g_assert_true(focus==l->list_box || gtk_widget_is_ancestor(focus,l->list_box));
    count(l,1);
    gtk_list_box_unselect_all(GTK_LIST_BOX(l->list_box));
    g_autofree char *drag=g_strdup_printf("xdotool mousemove --window %lu %d %d mousedown 1 sleep 0.15 mousemove --window %lu %d %d sleep 0.15 mouseup 1",xid,x,y1,xid,x,y3);
    input(drag);count(l,3);
    input(drag);count(l,0);
    dopen_lister_set_active(l,TRUE);
    g_autofree char *cancel=g_strdup_printf("xdotool mousemove --window %lu %d %d mousedown 1 sleep 0.15 mousemove --window %lu %d %d sleep 0.15 key Escape mouseup 1",xid,x,y1,xid,x,y3);
    input(cancel); count(l,0);
    g_autofree char *drawer=g_build_filename(left,"drawer",NULL);
    g_assert_cmpint(g_mkdir(drawer,0700),==,0);
    dopen_lister_refresh(l);settle();
    dopen_lister_set_opposite_open_func(l,open_other,r);
    GtkWidget *row=GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(l->list_box),0));
    point(row,window,&x,&y1);
    int same_x=x+100;
    int to_x,to_y;point(r->list_box,window,&to_x,&to_y);
    g_autofree char *same=g_strdup_printf("xdotool mousemove --window %lu %d %d mousedown 1 sleep 0.15 mousemove --window %lu %d %d sleep 0.15 mouseup 1",xid,x,y1,xid,same_x,y1);
    input(same);g_assert_cmpuint(opposite_opens,==,0);count(l,0);
    g_autofree char *cross=g_strdup_printf("xdotool mousemove --window %lu %d %d mousedown 1 sleep 0.15 mousemove --window %lu %d %d sleep 0.15 mouseup 1",xid,x,y1,xid,to_x,y1);
    input(cross);g_assert_cmpuint(opposite_opens,==,1);count(l,0);
    g_assert_true(r->active);g_autoptr(GFile) expected=g_file_new_for_path(drawer);
    g_assert_true(g_file_equal(r->current_dir,expected));
    gtk_window_destroy(GTK_WINDOW(window));
    for(guint i=0;i<G_N_ELEMENTS(names);i++){g_autofree char *p=g_build_filename(left,names[i],NULL);g_remove(p);}
    g_rmdir(drawer);g_rmdir(left);g_rmdir(right);
    g_print("PASS real GTK/X11 click focus, paint select/deselect/cancel and cross-pane drawer release\n");
    return 0;
}
