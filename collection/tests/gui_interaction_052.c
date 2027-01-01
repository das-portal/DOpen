/*
 * Interaction regression harness. Includes the production GUI so
 * tests can observe model, task and widget state.
 * Uses actual GTK widgets and X11 mouse events; only synthetic archives.
 */
#include <gtk/gtk.h>
#include <gdk/x11/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <math.h>
static GtkFileChooserNative *observed_chooser;
static GtkFileChooserNative *observe_chooser(const char *title,GtkWindow *parent,
    GtkFileChooserAction action,const char *accept,const char *cancel){
    GtkFileChooserNative *chooser=gtk_file_chooser_native_new(title,parent,action,accept,cancel);
    observed_chooser=chooser;return chooser;
}
#define gtk_file_chooser_native_new observe_chooser
#define main original_gui_main
#include "../src/gui.c"
#undef main
#undef gtk_file_chooser_native_new

static unsigned findings,passes,skips;
static void result(gboolean ok,const char *name,const char *detail){
    g_print("%s %s: %s\n",ok?"PASS":"FINDING",name,detail);
    if(ok)passes++;else findings++;
}
static void skip(const char *name,const char *detail){g_print("SKIP %s: %s\n",name,detail);skips++;}
static void spin(unsigned millis){
    gint64 end=g_get_monotonic_time()+(gint64)millis*1000;
    do {while(g_main_context_iteration(NULL,FALSE)){}g_usleep(1000);}while(g_get_monotonic_time()<end);
}
static void idle(App *a){
    for(unsigned i=0;i<3000&&a->busy;i++)spin(20);
    g_assert_false(a->busy);spin(200);
}
static GtkWindow *dialog(App *a,const char *key,const char *title){
    GListModel *list=gtk_window_get_toplevels();
    for(guint i=0;i<g_list_model_get_n_items(list);i++){
        GtkWindow *w=g_list_model_get_item(list,i);
        if(w!=a->window&&gtk_widget_get_visible(GTK_WIDGET(w))&&
            ((key&&g_object_get_data(G_OBJECT(w),key))||(title&&!g_strcmp0(title,gtk_window_get_title(w)))))return w;
        g_object_unref(w);
    }return NULL;
}
static size_t index_for(App *a,const char *name){
    for(size_t i=0;i<a->catalogue.len;i++)if(!strcmp(a->catalogue.records[i].name,name))return i;
    g_error("Missing fixture: %s",name);return 0;
}
static char *selected_name(App *a){
    Row *r=selected_row(a);return g_strdup(r?r->record.name:"(no selection)");
}
static unsigned removed_items,added_items,model_events;
static void model_change(GListModel *m,guint position,guint removed,guint added,gpointer ptr){
    (void)m;(void)position;(void)ptr;removed_items+=removed;added_items+=added;model_events++;
}
static GtkAdjustment *scroll_adjustment(App *a){
    GtkWidget *sc=gtk_widget_get_ancestor(a->view,GTK_TYPE_SCROLLED_WINDOW);
    g_assert_nonnull(sc);return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc));
}
typedef struct {GtkWidget *label; graphene_rect_t bounds; guint fixture;} Hit;
static void visible_labels(App *a,GtkWidget *w,GArray *hits){
    if(GTK_IS_LABEL(w)&&gtk_widget_get_mapped(w)){
        const char *t=gtk_label_get_text(GTK_LABEL(w));guint n=0;
        graphene_rect_t b,v;
        if(sscanf(t,"Fixture%u",&n)==1&&
            gtk_widget_compute_bounds(w,GTK_WIDGET(a->window),&b)&&
            gtk_widget_compute_bounds(a->view,GTK_WIDGET(a->window),&v)&&
            b.origin.y>=v.origin.y+36&&b.origin.y+b.size.height<=v.origin.y+v.size.height-4&&b.size.width>60){
            Hit h={w,b,n};g_array_append_val(hits,h);}
    }
    for(GtkWidget *c=gtk_widget_get_first_child(w);c;c=gtk_widget_get_next_sibling(c))visible_labels(a,c,hits);
}
static int by_y(gconstpointer aa,gconstpointer bb){
    const Hit *a=aa,*b=bb;return (a->bounds.origin.y>b->bounds.origin.y)-(a->bounds.origin.y<b->bounds.origin.y);
}
static GArray *current_hits(App *a){GArray *hits=g_array_new(FALSE,FALSE,sizeof(Hit));visible_labels(a,a->view,hits);g_array_sort(hits,by_y);return hits;}
static unsigned first_visible(App *a){GArray *h=current_hits(a);unsigned n=h->len?g_array_index(h,Hit,0).fixture:G_MAXUINT;g_array_unref(h);return n;}
static Window xid(App *a){return gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(a->window)));}
static void mouse(App *a,int x,int y,int button){
    char *cmd=button?g_strdup_printf("xdotool mousemove --window %lu %d %d click %d",(unsigned long)xid(a),x,y,button):
        g_strdup_printf("xdotool mousemove --window %lu %d %d",(unsigned long)xid(a),x,y);
    gint status=0;GError *error=NULL;g_assert_true(g_spawn_command_line_sync(cmd,NULL,NULL,&status,&error));
    g_assert_no_error(error);g_assert_cmpint(status,==,0);g_free(cmd);spin(150);
}
static unsigned long pixel(App *a,int x,int y){
    Display *d=gdk_x11_display_get_xdisplay(gtk_widget_get_display(GTK_WIDGET(a->window)));
    XSync(d,False);XImage *i=XGetImage(d,xid(a),x,y,1,1,AllPlanes,ZPixmap);
    if(!i)return 0;unsigned long p=XGetPixel(i,0,0);XDestroyImage(i);return p;
}
static void audit_click_rows(App *a){
    GArray *hits=current_hits(a);
    g_assert_cmpuint(hits->len,>=,4);
    for(unsigned j=1;j<=4&&j<hits->len;j++){
        Hit h=g_array_index(hits,Hit,j);
        gtk_single_selection_set_selected(a->selection,GTK_INVALID_LIST_POSITION);mouse(a,20,20,0);
        int x=(int)(h.bounds.origin.x+MIN(h.bounds.size.width-5,180)),y=(int)(h.bounds.origin.y+h.bounds.size.height/2);
        unsigned long before=pixel(a,x,y);
        mouse(a,x,y,1);mouse(a,20,20,0);
        unsigned long after=pixel(a,x,y);char *want=g_strdup_printf("Fixture%04u_v1.0.lha",h.fixture),*got=selected_name(a);
        char *detail=g_strdup_printf("archive %s, selected %s, background pixels %06lx -> %06lx",want,got,before,after);
        result(!strcmp(want,got),"real pointer selects clicked row",detail);
        result(before!=after,"selected row paint changes immediately",detail);
        g_free(want);g_free(got);g_free(detail);
    }g_array_unref(hits);
}
static void periodic_probe(App *a,gboolean select){
    GtkAdjustment *v=scroll_adjustment(a);
    gtk_adjustment_set_value(v,(gtk_adjustment_get_upper(v)-gtk_adjustment_get_page_size(v))*0.61);spin(300);
    if(select){
        GArray *hits=current_hits(a);if(hits->len){Hit h=g_array_index(hits,Hit,hits->len/2);
            mouse(a,(int)(h.bounds.origin.x+20),(int)(h.bounds.origin.y+h.bounds.size.height/2),1);}
        g_array_unref(hits);
    }else gtk_single_selection_set_selected(a->selection,GTK_INVALID_LIST_POSITION);
    spin(150);
    double before=gtk_adjustment_get_value(v);unsigned anchor=first_visible(a);char *selected=selected_name(a);
    g_assert_cmpfloat(before,>,100);
    removed_items=added_items=model_events=0;
    a->dirty=TRUE;periodic_check(a);g_assert_true(a->busy);idle(a);
    double after=gtk_adjustment_get_value(v);unsigned new_anchor=first_visible(a);char *next=selected_name(a);
    char *d=g_strdup_printf("%s; scroll %.1f -> %.1f, anchor %u -> %u; source removed=%u added=%u events=%u; selected %s -> %s",
        select?"with selection":"no selected row",before,after,anchor,new_anchor,removed_items,added_items,model_events,selected,next);
    result(removed_items==0&&added_items==0,"unchanged periodic scan should not replace list items",d);
    result(fabs(before-after)<30&&anchor==new_anchor,"periodic scroll/anchor retained",d);
    result(!strcmp(selected,next),"periodic selection identity retained",d);
    g_free(d);g_free(next);g_free(selected);
}
static GtkWindow *open_editions(App *a,const char *name){
    show_editions(a,index_for(a,name));spin(250);GtkWindow *w=dialog(a,"editions",NULL);g_assert_nonnull(w);return w;
}
static void close_editions(GtkWindow *w){gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_CLOSE);g_object_unref(w);spin(100);}
static void select_edition(App *a,Editions *e,const char *name){
    for(guint i=0;i<e->indices->len;i++)if(g_array_index(e->indices,size_t,i)==index_for(a,name)){
        gtk_list_box_select_row(e->list,gtk_list_box_get_row_at_index(e->list,i));return;
    }g_error("Edition not selectable: %s",name);
}
static gboolean candidate(App *a,Editions *e,const char *name){
    size_t n=index_for(a,name);
    for(guint i=0;i<e->indices->len;i++)if(g_array_index(e->indices,size_t,i)==n)return TRUE;return FALSE;
}
static void audit_variants(App *a){
    const char *old="Swap_v1.0_1234.lha",*other="Swap_v2.0_1234.lha",*platform="Swap_v1.0_AGA_1234.lha";
    GtkWindow *w=open_editions(a,old);Editions *e=g_object_get_data(G_OBJECT(w),"editions");
    result(candidate(a,e,other),"verified same-family edition selectable","ordinary replacement option");
    select_edition(a,e,platform);
    result(candidate(a,e,platform)&&!gtk_widget_is_sensitive(gtk_dialog_get_widget_for_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY))&&!gtk_widget_is_sensitive(gtk_dialog_get_widget_for_response(GTK_DIALOG(w),GTK_RESPONSE_ACCEPT)),"distinct editions visible but protected","AGA remains separate");
    select_edition(a,e,other);
    /* The button only depends on the current file, not the selected target's health. */
    GtkWidget *apply=gtk_dialog_get_widget_for_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);
    result(gtk_widget_is_sensitive(apply),"verified original can open replacement workflow","same-family valid fixture");
    close_editions(w);
    w=open_editions(a,"Absent_v2.0_5678.lha");e=g_object_get_data(G_OBJECT(w),"editions");
    apply=gtk_dialog_get_widget_for_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);
    select_edition(a,e,"Absent_v1.0_5678.lha");
    result(gtk_widget_is_sensitive(gtk_dialog_get_widget_for_response(GTK_DIALOG(w),GTK_RESPONSE_ACCEPT))&&!gtk_widget_is_sensitive(apply),"missing preferred entry can choose installed alternative","non-destructive preference available");
    gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_ACCEPT);g_object_unref(w);spin(200);
    result(g_hash_table_contains(a->pins,"0:Absent_v1.0_5678.lha"),"installed lower edition pinned","no file deleted");
    /* Curated-list filtering and option availability. */
    g_assert_true(apply_list(a,"Swap_v1.0_1234.lha\n"));
    w=open_editions(a,old);e=g_object_get_data(G_OBJECT(w),"editions");
    select_edition(a,e,other);
    result(gtk_widget_is_sensitive(gtk_dialog_get_widget_for_response(GTK_DIALOG(w),GTK_RESPONSE_ACCEPT)),"curated list can explicitly change edition","target available outside list");
    gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_ACCEPT);g_object_unref(w);spin(150);
    result(g_hash_table_contains(a->curated,other)&&!g_hash_table_contains(a->curated,old),"curated choice updated","old entry replaced only after explicit preference");clear_list(NULL,a);
    /* Modal review blocks automatic reconciliation, and cancellation leaves files. */
    w=open_editions(a,old);a->dirty=TRUE;periodic_check(a);
    result(!a->busy,"modal review pauses periodic checks","edition dialog open");if(a->busy)idle(a);
    close_editions(w);
    /* Exercise actual confirmation and successful verified local swap. */
    w=open_editions(a,old);e=g_object_get_data(G_OBJECT(w),"editions");
    guint target=GTK_INVALID_LIST_POSITION;for(guint i=0;i<e->indices->len;i++)
        if(g_array_index(e->indices,size_t,i)==index_for(a,other))target=i;
    if(target==GTK_INVALID_LIST_POSITION){skip("verified swap","no selectable same-family target");close_editions(w);return;}
    gtk_list_box_select_row(e->list,gtk_list_box_get_row_at_index(e->list,target));gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);g_object_unref(w);spin(150);
    w=dialog(a,"transfer",NULL);g_assert_nonnull(w);gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_CANCEL);g_object_unref(w);spin(150);
    char *p=g_build_filename(a->destination,old,NULL),*q=g_build_filename(a->destination,other,NULL);
    result(g_file_test(p,G_FILE_TEST_IS_REGULAR)&&g_file_test(q,G_FILE_TEST_IS_REGULAR),"cancel replacement preserves both verified archives","confirmation cancelled");
    w=open_editions(a,old);e=g_object_get_data(G_OBJECT(w),"editions");gtk_list_box_select_row(e->list,gtk_list_box_get_row_at_index(e->list,target));
    gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);g_object_unref(w);spin(150);
    w=dialog(a,"transfer",NULL);g_assert_nonnull(w);gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);g_object_unref(w);idle(a);
    result(!g_file_test(p,G_FILE_TEST_EXISTS)&&g_file_test(q,G_FILE_TEST_IS_REGULAR)&&g_hash_table_contains(a->pins,"0:Swap_v2.0_1234.lha"),
        "explicit verified swap preserves target and pins choice","synthetic installed alternatives");
    g_free(p);g_free(q);
}
static void click_response(GtkWindow *w,int response){
    GtkWidget *b=gtk_dialog_get_widget_for_response(GTK_DIALOG(w),response);
    g_assert_nonnull(b);g_assert_true(gtk_widget_is_sensitive(b));g_signal_emit_by_name(b,"clicked");spin(250);
}
static void drive_workflow(App *a,const char *dir,gboolean existing){
    gtk_editable_set_text(GTK_EDITABLE(a->search),"Fixture0000");refilter(a);spin(150);
    build_drive(NULL,a);spin(200);
    GtkWindow *w=dialog(a,NULL,"Build / update Amiga drive");g_assert_nonnull(w);
    click_response(w,existing?GTK_RESPONSE_ACCEPT:GTK_RESPONSE_APPLY);g_object_unref(w);
    g_assert_nonnull(observed_chooser);g_assert_true(a->native_dialog==GTK_NATIVE_DIALOG(observed_chooser));
    result(!g_strcmp0(gtk_file_chooser_native_get_accept_label(observed_chooser),"Continue"),"HDF chooser Continue label","actual native chooser");
    a->dirty=TRUE;periodic_check(a);result(!a->busy,"chooser pauses automatic scan","native dialog tracked");
    char *path=g_build_filename(dir,"regression.hdf",NULL);
    GFile *f=g_file_new_for_path(existing?path:dir);
    /* X11 native-file fallback: exercise the real visible chooser button, not
       the application's response handler or the drive worker directly. */
    w=dialog(a,NULL,existing?"Select existing HDF":"Create new HDF");
    g_assert_nonnull(w);g_assert_true(GTK_IS_FILE_CHOOSER(w));
    GError *err=NULL;
    if(existing)g_assert_true(gtk_file_chooser_set_file(GTK_FILE_CHOOSER(w),f,&err));
    else {g_assert_true(gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(w),f,&err));gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(w),"regression.hdf");}
    g_assert_no_error(err);g_object_unref(f);spin(600);
    click_response(w,GTK_RESPONSE_ACCEPT);g_object_unref(w);spin(500);
    w=dialog(a,NULL,"Amiga drive — export preview");g_assert_nonnull(w);g_assert_null(a->native_dialog);
    Work *work=g_object_get_data(G_OBJECT(w),"transfer");g_assert_nonnull(work);g_assert_cmpuint(work->indices->len,==,1);
    if(existing)gtk_check_button_set_active(g_object_get_data(G_OBJECT(w),"confirm-backup"),TRUE);
    else {g_assert_false(g_file_test(path,G_FILE_TEST_EXISTS));gtk_spin_button_set_value(g_object_get_data(G_OBJECT(w),"drive-size"),64);}
    click_response(w,GTK_RESPONSE_APPLY);g_object_unref(w);idle(a);
    result(g_file_test(path,G_FILE_TEST_IS_REGULAR),"actual HDF file exists after final button",path);
    result(strstr(gtk_label_get_text(GTK_LABEL(a->status)),"Drive verified after remount")!=NULL,"drive verified by production worker",gtk_label_get_text(GTK_LABEL(a->status)));
    w=dialog(a,NULL,NULL); /* Info dialog may have no title; close visible modal below. */
    if(w)g_object_unref(w);
    GListModel *windows=gtk_window_get_toplevels();
    for(guint i=0;i<g_list_model_get_n_items(windows);i++){GtkWindow *x=g_list_model_get_item(windows,i);if(x!=a->window&&GTK_IS_MESSAGE_DIALOG(x)&&gtk_widget_get_visible(GTK_WIDGET(x)))gtk_dialog_response(GTK_DIALOG(x),GTK_RESPONSE_CLOSE);g_object_unref(x);}
    g_free(path);
}
static void close_messages(App *a){
    GListModel *windows=gtk_window_get_toplevels();
    for(guint i=0;i<g_list_model_get_n_items(windows);i++){
        GtkWindow *x=g_list_model_get_item(windows,i);
        if(x!=a->window&&GTK_IS_MESSAGE_DIALOG(x)&&gtk_widget_get_visible(GTK_WIDGET(x)))gtk_dialog_response(GTK_DIALOG(x),GTK_RESPONSE_CLOSE);
        g_object_unref(x);
    }
    spin(100);
}
static GtkMenuButton *find_menu(GtkWidget *root,const char *label){
    if(GTK_IS_MENU_BUTTON(root)&&!g_strcmp0(gtk_menu_button_get_label(GTK_MENU_BUTTON(root)),label))return GTK_MENU_BUTTON(root);
    for(GtkWidget *child=gtk_widget_get_first_child(root);child;child=gtk_widget_get_next_sibling(child)){
        GtkMenuButton *m=find_menu(child,label);if(m)return m;
    }return NULL;
}
static void menu_during_transfer(App *a){
    GtkMenuButton *m=find_menu(GTK_WIDGET(a->window),"Collection");g_assert_nonnull(m);
    gtk_menu_button_popup(m);spin(200);GtkPopover *pop=gtk_menu_button_get_popover(m);
    g_assert_nonnull(pop);GdkSurface *surface=gtk_native_get_surface(GTK_NATIVE(pop));
    g_assert_true(GDK_IS_POPUP(surface));int x=gdk_popup_get_position_x(GDK_POPUP(surface)),y=gdk_popup_get_position_y(GDK_POPUP(surface));
    spin(1300);
    result(gtk_widget_get_mapped(GTK_WIDGET(pop))&&abs(x-gdk_popup_get_position_x(GDK_POPUP(surface)))<16&&abs(y-gdk_popup_get_position_y(GDK_POPUP(surface)))<16,"collection menu remains anchored during download","live progress updates");
    gtk_menu_button_popdown(m);spin(100);
}
static void direct_download(App *a,const char *name,gboolean cancel){
    download_single(a,index_for(a,name));spin(150);
    GtkWindow *w=dialog(a,"transfer",NULL);g_assert_nonnull(w);
    click_response(w,GTK_RESPONSE_APPLY);g_object_unref(w);
    if(cancel){spin(200);g_assert_true(a->busy);menu_during_transfer(a);cancel_work(NULL,a);}
    idle(a);close_messages(a);
    start_mode(a,a->destination,TRUE,FALSE,FALSE,FALSE,FALSE);idle(a);
}
static void direct_hdf_workflow(App *a,const char *dir){
    char *path=g_build_filename(dir,"direct.hdf",NULL);
    core_clear(&a->catalogue);a->scanned=FALSE;a->cached=FALSE;rebuild(a);
    gtk_editable_set_text(GTK_EDITABLE(a->search),"");
    destination(NULL,a);spin(150);
    GtkWindow *w=dialog(a,NULL,"Choose collection destination");g_assert_nonnull(w);
    click_response(w,GTK_RESPONSE_YES);g_object_unref(w);spin(300);
    w=dialog(a,NULL,"Name new HDF");g_assert_nonnull(w);
    GFile *f=g_file_new_for_path(dir);GError *err=NULL;
    g_assert_true(gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(w),f,&err));g_assert_no_error(err);g_object_unref(f);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(w),"direct.hdf");spin(500);
    click_response(w,GTK_RESPONSE_ACCEPT);g_object_unref(w);spin(500);
    w=dialog(a,NULL,"Create Amiga HDF");g_assert_nonnull(w);
    gtk_spin_button_set_value(g_object_get_data(G_OBJECT(w),"capacity"),64);
    click_response(w,GTK_RESPONSE_APPLY);g_object_unref(w);idle(a);
    result(a->hdf&&hdf_session_check(a->hdf)&&g_file_test(path,G_FILE_TEST_IS_REGULAR),"empty HDF created and opened without a catalogue or downloads",path);
    g_assert_nonnull(a->hdf);
    char *dat=g_build_filename(dir,"direct.dat",NULL);gtk_drop_down_set_selected(GTK_DROP_DOWN(a->category),0);
    start(a,dat,FALSE);idle(a);g_free(dat);
    start_mode(a,a->destination,TRUE,FALSE,FALSE,FALSE,FALSE);idle(a);
    char *portpath=g_build_filename(dir,"port",NULL),*port=NULL;
    g_assert_true(g_file_get_contents(portpath,&port,NULL,NULL));g_free(portpath);
    g_free(a->prefs.archives[0]);a->prefs.archives[0]=g_strdup_printf("http://127.0.0.1:%s/",port);g_free(port);a->prefs.nested[0]=FALSE;
    direct_download(a,"Direct_v1.0_1234.lha",FALSE);
    result(a->catalogue.records[index_for(a,"Direct_v1.0_1234.lha")].status==VALID,"verified direct HDF download","independent collection CRC");
    direct_download(a,"Bad_v1.0.lha",FALSE);
    result(a->catalogue.records[index_for(a,"Bad_v1.0.lha")].status==MISSING,"checksum failure leaves no published file","invalid source rejected");
    direct_download(a,"Slow_v1.0.lha",TRUE);
    result(a->catalogue.records[index_for(a,"Slow_v1.0.lha")].status==MISSING,"cancelled direct HDF download leaves no published file","slow loopback stream");
    a->prefs.best_version=TRUE;rebuild(a);spin(150);
    result(a->best_hidden>0&&gtk_widget_get_visible(a->alternatives_button),"alternatives counter is clickable","catalogue alternatives, not installations");
    g_signal_emit_by_name(a->alternatives_button,"clicked");spin(150);
    result(a->alternatives_view&&g_list_model_get_n_items(G_LIST_MODEL(a->sorted))>0,"hidden editions view opens","filter selection unchanged");
    g_signal_emit_by_name(a->alternatives_button,"clicked");spin(150);
    direct_download(a,"Direct_v2.0_1234.lha",FALSE);
    result(a->catalogue.records[index_for(a,"Direct_v2.0_1234.lha")].status==VALID,"alternate edition downloaded safely","original retained until explicit removal");
    w=open_editions(a,"Direct_v1.0_1234.lha");Editions *e=g_object_get_data(G_OBJECT(w),"editions");
    select_edition(a,e,"Direct_v2.0_1234.lha");click_response(w,GTK_RESPONSE_APPLY);g_object_unref(w);spin(150);
    w=dialog(a,"transfer",NULL);g_assert_nonnull(w);click_response(w,GTK_RESPONSE_APPLY);g_object_unref(w);idle(a);close_messages(a);
    start_mode(a,a->destination,TRUE,FALSE,FALSE,FALSE,FALSE);idle(a);
    result(a->catalogue.records[index_for(a,"Direct_v1.0_1234.lha")].status==MISSING&&a->catalogue.records[index_for(a,"Direct_v2.0_1234.lha")].status==VALID,"HDF edition replacement verifies retained archive first","explicit confirmation, then original removed");
    char *mount=g_strdup(a->destination);
    start_hdf_close(a);idle(a);
    result(!a->hdf&&!a->destination&&!g_file_test(mount,G_FILE_TEST_EXISTS),"HDF closes and unmounts cleanly","private mount removed");g_free(mount);
    confirm_hdf(a,path,FALSE);spin(150);w=dialog(a,NULL,"Open Amiga HDF");g_assert_nonnull(w);
    gtk_check_button_set_active(g_object_get_data(G_OBJECT(w),"confirm-closed"),TRUE);
    click_response(w,GTK_RESPONSE_APPLY);g_object_unref(w);idle(a);
    result(a->hdf&&a->scanned&&a->catalogue.records[index_for(a,"Direct_v2.0_1234.lha")].status==VALID,"reopen HDF retains verified archive","actual remount and rescan");
    g_assert_nonnull(a->hdf);start_hdf_close(a);idle(a);g_free(path);
}
static gboolean run_audit(gpointer ptr){
    App *a=ptr;const char *dir=g_getenv("WHDGET_GUI_TEST");g_assert_nonnull(dir);
    a->destination=g_build_filename(dir,"collection",NULL);
    char *dat=g_build_filename(dir,"catalogue.dat",NULL);g_assert_cmpint(core_load_category(&a->catalogue,dat,0,NULL),==,0);g_free(dat);
    gtk_label_set_text(GTK_LABEL(a->dest_label),a->destination);
    set_exclusions(a,0);start_mode(a,a->destination,TRUE,FALSE,TRUE,FALSE,FALSE);idle(a);
    g_assert_true(a->scanned);g_assert_cmpuint(a->catalogue.len,>=,5200);
    gtk_editable_set_text(GTK_EDITABLE(a->search),"Fixture");refilter(a);spin(300);
    result(g_list_model_get_n_items(G_LIST_MODEL(a->sorted))==5200,"synthetic catalogue search","5200 fixture titles");
    audit_click_rows(a);
    g_signal_connect(a->rows,"items-changed",G_CALLBACK(model_change),NULL);
    periodic_probe(a,FALSE);periodic_probe(a,TRUE);
    char *changed=g_build_filename(a->destination,"Fixture0001_v1.0.lha",NULL);
    g_assert_true(g_file_set_contents(changed,"dummy fixture",13,NULL));
    periodic_probe(a,TRUE);
    result(a->catalogue.records[index_for(a,"Fixture0001_v1.0.lha")].status==VALID,"changed inventory reflected","new file independently checked");
    g_free(changed);
    gtk_editable_set_text(GTK_EDITABLE(a->search),"Fixture0002");gtk_drop_down_set_selected(GTK_DROP_DOWN(a->status_filter),2);refilter(a);spin(200);
    g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
    gtk_single_selection_set_selected(a->selection,0);
    changed=g_build_filename(a->destination,"Fixture0002_v1.0.lha",NULL);g_assert_true(g_file_set_contents(changed,"dummy fixture",13,NULL));
    a->dirty=TRUE;periodic_check(a);idle(a);
    result(g_list_model_get_n_items(G_LIST_MODEL(a->sorted))==0&&!selected_row(a),"filtered selected title disappears cleanly","missing title becomes verified, no spurious selection");
    g_free(changed);gtk_drop_down_set_selected(GTK_DROP_DOWN(a->status_filter),0);
    gtk_editable_set_text(GTK_EDITABLE(a->search),"");refilter(a);spin(250);
    /* Actual user-sortable version column, with numeric version ordering. */
    gtk_editable_set_text(GTK_EDITABLE(a->search),"Sort");refilter(a);spin(200);
    GListModel *columns=gtk_column_view_get_columns(GTK_COLUMN_VIEW(a->view));
    GtkColumnViewColumn *col=g_list_model_get_item(columns,1);
    gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(a->view),col,GTK_SORT_ASCENDING);g_object_unref(col);spin(200);
    if(g_list_model_get_n_items(G_LIST_MODEL(a->sorted))==2){
        GObject *first=g_list_model_get_item(G_LIST_MODEL(a->sorted),0);const char *name=row_data(first)->record.name;
        result(!strcmp(name,"Sort_v1.2_1234.lha"),"numeric version sort ascending",name);g_object_unref(first);
    }else skip("numeric version sort","unexpected Sort fixture count");
    col=g_list_model_get_item(columns,0);gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(a->view),col,GTK_SORT_ASCENDING);g_object_unref(col);
    gtk_editable_set_text(GTK_EDITABLE(a->search),"");refilter(a);spin(200);
    /* Use the real chooser callback; observe the exact native accept label. */
    GtkWidget *d=gtk_dialog_new();gtk_window_set_transient_for(GTK_WINDOW(d),a->window);
    drive_choice(GTK_DIALOG(d),GTK_RESPONSE_APPLY,a);spin(250);g_assert_nonnull(observed_chooser);
    const char *accept=gtk_file_chooser_native_get_accept_label(observed_chooser);
    result(g_strcmp0(accept,"Preview")!=0,"new HDF save chooser action wording",accept?accept:"(default)");
    gtk_native_dialog_hide(GTK_NATIVE_DIALOG(observed_chooser));
    g_signal_emit_by_name(observed_chooser,"response",GTK_RESPONSE_CANCEL);observed_chooser=NULL;spin(100);
    audit_variants(a);
    start_mode(a,a->destination,TRUE,FALSE,TRUE,FALSE,FALSE);idle(a);
    drive_workflow(a,dir,FALSE);drive_workflow(a,dir,TRUE);
    direct_hdf_workflow(a,dir);
    g_print("GUI INTERACTIONS: %u passed, %u failed, %u skipped\n",passes,findings,skips);
    g_assert_cmpuint(findings,==,0);g_assert_cmpuint(skips,==,0);
    gtk_window_destroy(a->window);return G_SOURCE_REMOVE;
}
static void audit_activate(GtkApplication *app,gpointer ptr){
    App *a=ptr;activate(app,a);
    g_assert_true(g_source_remove_by_user_data(a)); /* Remove original scripted smoke-test timer only. */
    g_idle_add(run_audit,a);
}
int main(int argc,char **argv){
    if(!g_getenv("WHDGET_GUI_TEST"))g_error("Set WHDGET_GUI_TEST to the disposable fixture dir");
    curl_global_init(CURL_GLOBAL_DEFAULT);App a={.issue_category=-1};prefs_init(&a.prefs);
    a.curated=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    a.ignored=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    a.pins=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    a.favorites=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    a.app=gtk_application_new("uk.co.dasportal.WHDGetAudit",G_APPLICATION_NON_UNIQUE);
    g_signal_connect(a.app,"activate",G_CALLBACK(audit_activate),&a);
    return g_application_run(G_APPLICATION(a.app),argc,argv);
}
