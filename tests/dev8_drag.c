/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Actual GTK pointer events, production lister and queued file operations. */
#define main dopen_main
#include "../src/main.c"
#undef main
#include <gdk/x11/gdkx.h>

typedef struct {int x,y;} Point;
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
static GtkWidget *find_type(GtkWidget *w,GType type)
{
    if(g_type_is_a(G_OBJECT_TYPE(w),type))return w;
    for(GtkWidget *child=gtk_widget_get_first_child(w);child;child=gtk_widget_get_next_sibling(child)){
        GtkWidget *found=find_type(child,type);
        if(found)return found;
    }
    return NULL;
}
static Point point(GtkWidget *widget,GtkWidget *window,int y)
{
    graphene_point_t center=GRAPHENE_POINT_INIT(gtk_widget_get_width(widget)/2,y),out;
    g_assert_true(gtk_widget_compute_point(widget,window,&center,&out));
    return (Point){(int)out.x,(int)out.y};
}
static GtkWidget *row(DOpenLister *l,const char *name)
{
    GtkWidget *list=find_type(dopen_lister_get_widget(l),GTK_TYPE_LIST_BOX);
    g_assert_nonnull(list);
    for(GtkWidget *w=gtk_widget_get_first_child(list);w;w=gtk_widget_get_next_sibling(w)){
        GFile *f=g_object_get_data(G_OBJECT(w),"ami-file");
        g_autofree char *base=f?g_file_get_basename(f):NULL;
        if(g_strcmp0(base,name)==0)return w;
    }
    g_error("Cannot find row %s",name);
    return NULL;
}
static Point row_point(AppState *s,DOpenLister *l,const char *name)
{
    GtkWidget *w=row(l,name);
    Point p=point(w,s->window,gtk_widget_get_height(w)/2);
    GtkWidget *hit=gtk_widget_pick(s->window,p.x,p.y,GTK_PICK_DEFAULT);
    g_assert_true(hit==w || (hit && gtk_widget_is_ancestor(hit,w)));
    return p;
}
static Point blank_point(AppState *s,DOpenLister *l)
{
    GtkWidget *scroll=find_type(dopen_lister_get_widget(l),GTK_TYPE_SCROLLED_WINDOW);
    Point p=point(scroll,s->window,gtk_widget_get_height(scroll)-20);
    GtkWidget *hit=gtk_widget_pick(s->window,p.x,p.y,GTK_PICK_DEFAULT);
    g_assert_nonnull(hit);g_assert_true(hit==scroll || gtk_widget_is_ancestor(hit,scroll));
    for(GtkWidget *w=hit;w!=scroll;w=gtk_widget_get_parent(w))g_assert_false(GTK_IS_LIST_BOX_ROW(w));
    return p;
}
static void drag(AppState *s,DOpenLister *source,const char *name,Point to,gboolean move,gboolean escape)
{
    gulong xid=gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(s->window)));
    dopen_lister_select_none(source);
    Point from=row_point(s,source,name);
    g_autofree char *select=g_strdup_printf("xdotool windowfocus %lu mousemove --window %lu %d %d click 1",xid,xid,from.x,from.y);
    input(select);
    g_autoptr(GString) command=g_string_new(NULL);
    g_string_append_printf(command,"xdotool keydown Control_L %s mousemove --window %lu %d %d mousedown 1 sleep 0.15",
                           move?"keydown Shift_L":"",xid,from.x,from.y);
    /* Intermediate real events cross the splitter, like Dot's reproduction. */
    for(int i=1;i<=8;i++)
        g_string_append_printf(command," mousemove --window %lu %d %d sleep 0.04",xid,
            from.x+(to.x-from.x)*i/8,from.y+(to.y-from.y)*i/8);
    g_string_append_printf(command," sleep 0.12 %s mouseup 1 %s keyup Control_L",
                           escape?"key Escape":"",move?"keyup Shift_L":"");
    input(command->str);
    g_print("Gesture %s %s (%d,%d -> %d,%d)\n",move?"Move":"Copy",name,from.x,from.y,to.x,to.y);
}
static void put(const char *dir,const char *rel,const char *payload)
{
    g_autofree char *path=g_build_filename(dir,rel,NULL),*parent=g_path_get_dirname(path);
    g_assert_cmpint(g_mkdir_with_parents(parent,0700),==,0);
    g_assert_true(g_file_set_contents(path,payload,-1,NULL));
}
static void drawer(const char *dir,const char *rel)
{
    g_autofree char *path=g_build_filename(dir,rel,NULL);
    g_assert_cmpint(g_mkdir_with_parents(path,0700),==,0);
}
static void expect(const char *dir,const char *rel,const char *payload)
{
    g_autofree char *path=g_build_filename(dir,rel,NULL),*actual=NULL;
    if(payload){
        if(!g_file_get_contents(path,&actual,NULL,NULL))g_error("Missing expected file %s",path);
        g_assert_cmpstr(actual,==,payload);
    }else if(g_file_test(path,G_FILE_TEST_EXISTS))g_error("Unexpected file %s",path);
}
static void undo(AppState *s){dopen_operation_run("undo",&s->operations);settle();}
#ifndef DOPEN_TEST_ENTRY
#define DOPEN_TEST_ENTRY main
#endif
int DOPEN_TEST_ENTRY(void)
{
    g_autofree char *root=g_dir_make_tmp("dopen-dev8-drag-XXXXXX",NULL);
    g_assert_nonnull(root);
    g_autofree char *left=g_build_filename(root,"left",NULL),*right=g_build_filename(root,"right",NULL);
    g_autofree char *data=g_build_filename(root,"data",NULL);
    g_setenv("XDG_DATA_HOME",data,TRUE);
    gtk_init();
    put(left,"alpha.txt","alpha");put(left,"beta.txt","beta");put(left,"gamma.txt","gamma");
    put(left,"delta.txt","delta");put(left,"epsilon.txt","epsilon");put(left,"cancel.txt","cancel");
    put(left,"Sub/Nested/keep.txt","KEEP");put(left,"Sub/Nested/keep.txt.uaem","----rwed 2020-01-02 03:04:05.00 meta\n");put(left,"Sub/Nested/skip.bin","SKIP");
    drawer(left,"LTarget");
    drawer(right,"A-top");drawer(right,"M-middle");drawer(right,"Z-last");
    put(right,"dest.txt","dest");put(right,"reverse.txt","reverse");
    AppState s={0};
    s.window=gtk_window_new();g_object_set_data(G_OBJECT(s.window),"dopen-state",&s);
    s.left=dopen_lister_new("Left",left,FALSE,on_lister_active,&s);
    s.right=dopen_lister_new("Right",right,FALSE,on_lister_active,&s);
    s.operations=(DOpenOperationContext){.window=GTK_WINDOW(s.window),.source=s.left,.destination=s.right,.active=s.left};
    dopen_lister_set_drop_files_func(s.left,on_lister_drop_files,&s);
    dopen_lister_set_drop_files_func(s.right,on_lister_drop_files,&s);
    GtkWidget *paned=gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_start_child(GTK_PANED(paned),dopen_lister_get_widget(s.left));
    gtk_paned_set_end_child(GTK_PANED(paned),dopen_lister_get_widget(s.right));
    gtk_paned_set_position(GTK_PANED(paned),500);
    gtk_window_set_child(GTK_WINDOW(s.window),paned);
    gtk_window_set_default_size(GTK_WINDOW(s.window),1100,700);
    gtk_window_present(GTK_WINDOW(s.window));settle();on_lister_active(s.left,&s);

    drag(&s,s.left,"alpha.txt",row_point(&s,s.right,"A-top"),FALSE,FALSE);
    expect(right,"A-top/alpha.txt","alpha");expect(right,"alpha.txt",NULL);expect(left,"alpha.txt","alpha");
    drag(&s,s.left,"beta.txt",row_point(&s,s.right,"M-middle"),FALSE,FALSE);
    expect(right,"M-middle/beta.txt","beta");expect(right,"beta.txt",NULL);
    drag(&s,s.left,"gamma.txt",row_point(&s,s.right,"Z-last"),FALSE,FALSE);
    expect(right,"Z-last/gamma.txt","gamma");expect(right,"gamma.txt",NULL);
    drag(&s,s.left,"delta.txt",row_point(&s,s.right,"M-middle"),TRUE,FALSE);
    expect(right,"M-middle/delta.txt","delta");expect(left,"delta.txt",NULL);expect(right,"delta.txt",NULL);
    undo(&s);expect(left,"delta.txt","delta");expect(right,"M-middle/delta.txt",NULL);
    drag(&s,s.left,"epsilon.txt",row_point(&s,s.right,"dest.txt"),FALSE,FALSE);
    expect(right,"epsilon.txt","epsilon");expect(left,"epsilon.txt","epsilon");
    drag(&s,s.left,"alpha.txt",blank_point(&s,s.right),TRUE,FALSE);
    expect(right,"alpha.txt","alpha");expect(left,"alpha.txt",NULL);
    undo(&s);expect(left,"alpha.txt","alpha");expect(right,"alpha.txt",NULL);
    drag(&s,s.right,"reverse.txt",row_point(&s,s.left,"LTarget"),TRUE,FALSE);
    expect(left,"LTarget/reverse.txt","reverse");expect(left,"reverse.txt",NULL);expect(right,"reverse.txt",NULL);
    undo(&s);expect(right,"reverse.txt","reverse");expect(left,"LTarget/reverse.txt",NULL);
    drag(&s,s.left,"cancel.txt",row_point(&s,s.right,"A-top"),TRUE,TRUE);
    expect(left,"cancel.txt","cancel");expect(right,"A-top/cancel.txt",NULL);
    drag(&s,s.left,"cancel.txt",row_point(&s,s.left,"LTarget"),TRUE,FALSE);
    expect(left,"cancel.txt","cancel");expect(left,"LTarget/cancel.txt",NULL);
    /* Different source/destination filters with exact metadata and undo. */
    dopen_lister_set_operation_filter(s.left,"#?.txt");
    dopen_lister_set_operation_filter(s.right,"#?.bin");settle();
    drag(&s,s.left,"Sub",row_point(&s,s.right,"A-top"),FALSE,FALSE);
    expect(right,"A-top/Sub/Nested/keep.txt","KEEP");
    expect(right,"A-top/Sub/Nested/keep.txt.uaem","----rwed 2020-01-02 03:04:05.00 meta\n");
    expect(right,"A-top/Sub/Nested/skip.bin",NULL);expect(left,"Sub/Nested/skip.bin","SKIP");
    expect(right,"Sub/Nested/keep.txt",NULL);
    drag(&s,s.left,"Sub",row_point(&s,s.right,"Z-last"),TRUE,FALSE);
    expect(right,"Z-last/Sub/Nested/keep.txt","KEEP");
    expect(right,"Z-last/Sub/Nested/keep.txt.uaem","----rwed 2020-01-02 03:04:05.00 meta\n");
    expect(right,"Z-last/Sub/Nested/skip.bin",NULL);expect(left,"Sub/Nested/skip.bin","SKIP");
    expect(left,"Sub/Nested/keep.txt",NULL);expect(left,"Sub/Nested/keep.txt.uaem",NULL);
    undo(&s);expect(left,"Sub/Nested/keep.txt","KEEP");expect(left,"Sub/Nested/keep.txt.uaem","----rwed 2020-01-02 03:04:05.00 meta\n");
    expect(left,"Sub/Nested/skip.bin","SKIP");expect(right,"Z-last/Sub/Nested/keep.txt",NULL);
    dopen_lister_set_operation_filter(s.left,NULL);dopen_lister_set_operation_filter(s.right,NULL);

    /* Scroll the opposite list so the correct row is not at its unscrolled y. */
    for(int i=0;i<45;i++){g_autofree char *name=g_strdup_printf("T-%02d",i);drawer(right,name);}
    dopen_lister_refresh(s.right);settle();
    GtkWidget *scroller=find_type(dopen_lister_get_widget(s.right),GTK_TYPE_SCROLLED_WINDOW);
    GtkAdjustment *v=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
    gtk_adjustment_set_value(v,gtk_adjustment_get_upper(v)-gtk_adjustment_get_page_size(v));settle();
    g_assert_cmpfloat(gtk_adjustment_get_value(v),>,0);
    drag(&s,s.left,"beta.txt",row_point(&s,s.right,"Z-last"),FALSE,FALSE);
    expect(right,"Z-last/beta.txt","beta");expect(right,"beta.txt",NULL);
    g_print("PASS actual Ctrl/Ctrl+Shift drags: drawer rows, blank/file drops, both directions, scrolled row, source filter, companions, undo and cancellation\n");

    dopen_operation_context_clear(&s.operations);
    g_object_set_data(G_OBJECT(s.window),"dopen-state",NULL);
    gtk_window_destroy(GTK_WINDOW(s.window));
    return 0;
}
