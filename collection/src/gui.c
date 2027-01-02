#define _XOPEN_SOURCE 700
#include <gtk/gtk.h>
#include <gmodule.h>
#include <stdlib.h>
#include <inttypes.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <signal.h>
#include <unistd.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <libintl.h>
#define _(s) gettext(s)
#include "core.h"
#include "filters.h"
#include "best.h"
#include "management.h"
#include "cleanup.h"
#include "prefs.h"
#include "state.h"
#include "source.h"
#include "remote.h"
#include "publish.h"
#include "hdf_session.h"
#include <curl/curl.h>

typedef struct {
    GtkApplication *app;
    GtkWindow *window;
    GtkWidget *embedded_root;
    GSimpleActionGroup *embedded_actions;
    gboolean embedded;
    GtkWidget *search,*status,*dest_label,*summary,*alternatives_button,*close_hdf_button,*detail,*progress,*cancel,*actions,*update_catalogue;
    GtkWidget *metrics[MG_COUNT],*metric_notes[MG_COUNT],*metric_buttons[MG_COUNT],*issue_label,*issue_action,*freshness,*category_summary[5],*category_counts[5][MG_COUNT],*view,*profile_label,*pin_button,*favorite_button;
    GtkNativeDialog *native_dialog;
    GtkWidget *checks[64],*category,*layout,*status_filter,*sidebar,*best_toggle;
    GListStore *rows;
    GtkCustomFilter *filter;
    GtkSortListModel *sorted;
    GtkSingleSelection *selection;
    Catalogue catalogue;
    GHashTable *curated,*pins,*favorites,*ignored;
    GFileMonitor *monitor;
    guint reconcile_timer,view_restore_tick;
    unsigned reconcile_ticks;
    gboolean dirty,cached;
    char *destination,*image_path,*partition_key,*partition_label,*source,*kind,*prefs_path;
    HdfSession *hdf;
    gboolean alternatives_view;
    Preferences prefs;
    char *username,*password;
    uint64_t excluded;
    size_t best_hidden;
    unsigned issue; int issue_category;
    unsigned *issue_flags;
    Management management;
    gboolean updating_filters;
    gboolean scanned,curated_active,closing,busy,scanning,transferring;
    unsigned test_step;
    GCancellable *cancellable;
    guint timer;
    gint progress_count;
} App;
typedef struct {
    Record record;
    uint64_t tags;
    size_t index;
    char version[32];
    gboolean scanned,preferred,cached,alternative,pinned,favorite;
} Row;
typedef struct { App *app; char *path,*kind; gboolean scan,remote,transfer,copy,cleanup,quick,restore,automatic,single,verify,replace,optimise,repair,drive,drive_existing,drive_hardware,hdf_open,hdf_close,hdf_create; HdfSession *opened; unsigned drive_mib; char *drive_volume,*partition,*partition_label; size_t old_index,new_index; Catalogue result; PathPlan plan; GArray *indices; unsigned created,skipped,failed; char first_error[2048]; } Work;
#ifdef DOPEN_COMPONENT
#define DRIVE_SCRIPT "/usr/lib/dopen/collection/drive.py"
#else
#define DRIVE_SCRIPT "/usr/lib/whdget/drive.py"
#endif
static void save_settings(App *);
static void set_preferred(App *,size_t,size_t);
static void cell_bind(GtkSignalListItemFactory *,GtkListItem *,gpointer);
static void destination(GtkButton *,App *);
static void start_hdf_close(App *);
static void watch_folder(App *);
static void remember_folder(App *,const char *);
static void destination_label(App *);
static void start_hdf(App *,const char *,gboolean,unsigned,const char *,const char *);
static const char *collection_path(App *a){return a->image_path?a->image_path:a->destination;}
static const char *collection_key(App *a){return a->partition_key?a->partition_key:collection_path(a);}
/* Profiles are no longer a user setting. Ranking favours complete releases;
 * explicit exclusions and pins determine compatibility and collection scope. */
static void neutral_preferences(App *a){a->prefs.hardware=(BestOptions){BEST_EXPANDED,2048,2097152};}
static void context_menu(GtkGestureClick *,int,double,double,gpointer);
static void manage_alternatives(GtkButton *,App *);
static const char *const layouts[]={"Flat","A–Z","Category","Category / A–Z",NULL};
static const char *const kinds[]={"Games","Demos","Beta Games","Beta Demos","Magazines",NULL};
static const char *const status_labels[]={"Missing","Installed","Wrong file size","Damaged archive","Unreadable","Duplicate"};
static const char *const status_classes[]={"missing","current","warning","warning","warning","warning"};
static void row_free(gpointer data){Row *r=data;g_free(r->record.name);g_free(r->record.remote_folder);g_free(r);}
static Row *row_data(gpointer object){return g_object_get_data(G_OBJECT(object),"row");}
static GtkWidget *button(const char *label,GCallback fn,App *a) {
    GtkWidget *b=gtk_button_new_with_label(_(label));
    g_signal_connect(b,"clicked",fn,a);return b;
}
static GtkWidget *label(const char *s) {
    GtkWidget *l=gtk_label_new(_(s));gtk_label_set_xalign(GTK_LABEL(l),0);return l;
}
static void margins(GtkWidget *w,int n) {
    gtk_widget_set_margin_start(w,n);gtk_widget_set_margin_end(w,n);
    gtk_widget_set_margin_top(w,n);gtk_widget_set_margin_bottom(w,n);
}
static void close_dialog(GtkDialog *d,int response,gpointer data) {
    (void)response;(void)data;gtk_window_destroy(GTK_WINDOW(d));
}
static void message(App *a,GtkMessageType type,const char *title,const char *detail) {
    GtkWidget *d=gtk_message_dialog_new(a->window,GTK_DIALOG_MODAL,type,GTK_BUTTONS_CLOSE,"%s",_(title));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),"%s",detail?detail:"");
    g_signal_connect(d,"response",G_CALLBACK(close_dialog),NULL);gtk_window_present(GTK_WINDOW(d));
}
static char *record_key(const Record *r){return g_strdup_printf("%u:%s",r->category,r->name);}
static bool *pin_mask(App *a){
    bool *pins=g_new0(bool,a->catalogue.len);
    for(size_t i=0;i<a->catalogue.len;i++){char *key=record_key(&a->catalogue.records[i]);pins[i]=g_hash_table_contains(a->pins,key);g_free(key);}
    return pins;
}
static void metric(App *a,unsigned i,const char *value,const char *note){
    if(!a->metrics[i])return;
    gtk_label_set_text(GTK_LABEL(a->metrics[i]),value);gtk_label_set_text(GTK_LABEL(a->metric_notes[i]),_(note));
}
static const char *const issue_names[MG_COUNT]={"","Games needing attention","Demos needing attention","Missing","Needs repair / check","Optional upgrades","Redundant editions","Catalogue changes","Verified collection size","Beta games needing attention","Beta demos needing attention","Magazines needing attention","Duplicate file copies"};
static const char *const category_display[]={"Games","Demos","Beta / unofficial games","Beta / unofficial demos","Magazines"};
static uint64_t record_tags(App *a,const Record *r){
    return filter_tags_mode(r->name,category_names[r->category],(a->catalogue.inferred_mask&(1u<<r->category))!=0||g_getenv("WHDGET_GUI_TEST")!=NULL);
}
static char *title_key(const Record *r){
    const char *end=strchr(r->name,'_');if(!end)end=strrchr(r->name,'.');
    char *title=g_strndup(r->name,end?(size_t)(end-r->name):strlen(r->name));
    char *fold=g_utf8_casefold(title,-1),*key=g_strdup_printf("%u:%s",r->category,fold);
    g_free(title);g_free(fold);return key;
}
static gboolean in_scope(App *a,const Record *r){
    char *key=title_key(r);gboolean ignored=g_hash_table_contains(a->ignored,key);g_free(key);
    return !ignored&&filter_match_scope(record_tags(a,r),a->excluded)&&(!a->curated_active||g_hash_table_contains(a->curated,r->name));
}
static void dashboard(App *a){
    if(!a->metrics[MG_MISSING])return;
    
    if(a->update_catalogue)gtk_widget_set_visible(a->update_catalogue,TRUE);
    unsigned category_n=0,language_n=0;
    GString *scope=g_string_new("");for(unsigned c=0;c<5;c++)if(!(a->excluded&(UINT64_C(1)<<c))){category_n++;if(scope->len)g_string_append(scope,", ");g_string_append(scope,category_display[c]);}
    const char *region=(a->excluded&(UINT64_C(1)<<13))?"PAL selection":(a->excluded&(UINT64_C(1)<<12))?"NTSC selection":"Worldwide";
    const uint64_t lang=(((UINT64_C(1)<<61)-1)&~((UINT64_C(1)<<46)-1))|FILTER_LANG_UNKNOWN;
    GString *languages=g_string_new("");
    if(!(a->excluded&lang))g_string_append(languages,"All languages");
    else for(size_t i=0;i<filter_count;i++)if(filters[i].group==6&&!(a->excluded&(UINT64_C(1)<<i))){language_n++;if(languages->len)g_string_append(languages,", ");g_string_append(languages,filters[i].label);}
    const char *policy=a->prefs.best_version?"Preferred editions":"Archival";
    char *langs=language_n>2?g_strdup_printf("%u languages",language_n):g_strdup(languages->len?languages->str:"No languages");
    char *cats=category_n>2?g_strdup_printf("%u categories",category_n):g_strdup(scope->len?scope->str:"No categories");
    char *p=g_strdup_printf("%s · %s · %s · %s%s",region,langs,cats,policy,a->curated_active?" · Curated list":"");g_free(langs);g_free(cats);
    gtk_label_set_text(GTK_LABEL(a->profile_label),p);g_free(p);
    GString *filter_hint=g_string_new(NULL);g_string_append_printf(filter_hint,"%s · %s · %s · %s",region,languages->len?languages->str:"No languages",scope->len?scope->str:"No categories",policy);g_string_free(scope,TRUE);g_string_free(languages,TRUE);g_string_append(filter_hint,"\nExcluded filters: ");for(size_t i=0;i<filter_count;i++)if(a->excluded&(UINT64_C(1)<<i))g_string_append_printf(filter_hint,"%s; ",filters[i].label);
    gtk_widget_set_tooltip_text(a->profile_label,filter_hint->str);g_string_free(filter_hint,TRUE);
    size_t n=a->catalogue.len;bool *eligible=g_new0(bool,n),*pins=pin_mask(a);
    for(size_t i=0;i<n;i++)eligible[i]=in_scope(a,&a->catalogue.records[i]);
    g_free(a->issue_flags);a->issue_flags=g_new0(unsigned,n);
    gboolean inventory=a->scanned||a->cached;
    management_measure_policy(&a->catalogue,eligible,&a->prefs.hardware,pins,inventory,a->prefs.best_version,a->issue_flags,&a->management);
    Management *m=&a->management;
    const unsigned columns[]={MG_MISSING,MG_REPAIR,MG_BETTER,MG_EXTRA};
    for(unsigned c=0;c<5;c++){
        unsigned id=management_category_issue(c);size_t total=m->total[c],present=m->present[c];
        gboolean selected=!(a->excluded&(UINT64_C(1)<<c)),loaded=(a->catalogue.loaded_mask&(1u<<c))!=0;
        char *v=!selected?g_strdup("Not selected"):!loaded?g_strdup("Catalogue not loaded"):!total?g_strdup("No eligible editions"):!inventory?g_strdup_printf("Unchecked · %zu required",total):g_strdup_printf("%zu / %zu",present,total);
        gtk_label_set_text(GTK_LABEL(a->metrics[id]),v);g_free(v);
        for(unsigned j=0;j<G_N_ELEMENTS(columns);j++){
            unsigned k=columns[j];char *value=selected&&loaded&&inventory?g_strdup_printf("%zu",m->by_category[c][k]):g_strdup("—");
            gtk_button_set_label(GTK_BUTTON(a->category_counts[c][k]),value);g_free(value);
        }
    }
    const unsigned global[]={MG_MISSING,MG_REPAIR,MG_BETTER,MG_EXTRA,MG_UPDATES,MG_COPIES,MG_VERIFIED};
    for(unsigned j=0;j<G_N_ELEMENTS(global);j++){
        unsigned i=global[j];char *value=i==MG_VERIFIED?(inventory?g_format_size(m->bytes):g_strdup("—")):
            inventory||i==MG_UPDATES?g_strdup_printf("%zu",m->issues[i]):g_strdup("—");
        metric(a,i,value,issue_names[i]);g_free(value);
        if(a->issue==i&&a->issue_category<0)gtk_widget_add_css_class(a->metric_buttons[i],"suggested-action");else gtk_widget_remove_css_class(a->metric_buttons[i],"suggested-action");
    }
    char *refresh=NULL;GDateTime *d=a->catalogue.refreshed_at?g_date_time_new_from_unix_local((gint64)a->catalogue.refreshed_at):NULL;
    if(d){refresh=g_date_time_format(d,"%Y-%m-%d %H:%M");g_date_time_unref(d);}
    GDateTime *sd=a->catalogue.scan_time?g_date_time_new_from_unix_local((gint64)a->catalogue.scan_time):NULL;char *scan_date=sd?g_date_time_format(sd,"%Y-%m-%d %H:%M"):g_strdup("not recorded");if(sd)g_date_time_unref(sd);
    char *fresh=g_strdup_printf("%s%s%s · Last remote refresh: %s · %s (%s) · %zu unknown files",
        a->prefs.refresh_error?"Using last catalogue — ":"",a->prefs.refresh_error?a->prefs.refresh_error:"Catalogue snapshot",a->catalogue.inferred_mask?" (inferred Retroplay/legacy defaults)":"",
        refresh?refresh:"not recorded",a->cached?"saved inventory":a->scanned?"collection checked":"collection not checked",scan_date,a->catalogue.unknown_len);g_free(scan_date);
    gtk_label_set_text(GTK_LABEL(a->freshness),fresh);gtk_widget_set_tooltip_text(a->freshness,fresh);g_free(fresh);g_free(refresh);
    if(a->issue_label){size_t total=0,present=0;gboolean unloaded=FALSE;
        for(unsigned k=0;k<CATEGORY_COUNT;k++){total+=m->total[k];present+=m->present[k];if(!(a->excluded&(UINT64_C(1)<<k))&&!(a->catalogue.loaded_mask&(1u<<k)))unloaded=TRUE;}
        const char *heading=a->issue?issue_names[a->issue]:unloaded?"Selected catalogues not all loaded — refresh or import":!total?"No eligible editions — change filters":!a->scanned?"Collection needs a live check":
            total==present&&!m->issues[MG_REPAIR]&&!m->issues[MG_COPIES]?(a->prefs.refresh_error?"Coverage complete against previous catalogue — refresh failed":"Coverage complete for selected catalogue"):"Collection needs attention";
        char *active=a->issue_category>=0&&a->issue?g_strdup_printf("%s · %s",category_display[a->issue_category],heading):!a->issue&&inventory?g_strdup_printf("%zu / %zu installed · %s",present,total,heading):g_strdup(heading);
        gtk_label_set_text(GTK_LABEL(a->issue_label),active);g_free(active);
        gtk_widget_set_visible(a->issue_action,a->issue&&a->issue!=MG_VERIFIED&&a->issue!=MG_COPIES);
        gtk_button_set_label(GTK_BUTTON(a->issue_action),a->issue==MG_EXTRA?"Review duplicate removal…":a->issue==MG_REPAIR?"Review damaged files…":"Review downloads…");}
    g_free(eligible);g_free(pins);
}
static void update_count(App *a) {
    guint shown=g_list_model_get_n_items(G_LIST_MODEL(a->sorted));
    char *s=g_strdup_printf("%u shown · %zu in catalogue%s",shown,a->catalogue.len,a->curated_active?" · Curated list":"");
    gtk_label_set_text(GTK_LABEL(a->summary),s);g_free(s);
    if(a->alternatives_button){
        char *alt=a->alternatives_view?g_strdup("Back to preferred editions"):g_strdup_printf("%zu alternatives hidden",a->best_hidden);
        gtk_button_set_label(GTK_BUTTON(a->alternatives_button),alt);g_free(alt);
        gtk_widget_set_visible(a->alternatives_button,a->alternatives_view||(a->prefs.best_version&&a->best_hidden));
    }
}
static void refilter(App *);
static void toggle_alternatives(GtkButton *b,App *a){
    (void)b;if(a->busy)return;
    a->alternatives_view=!a->alternatives_view;a->issue=0;a->issue_category=-1;
    refilter(a);
}
static gboolean base_matches(App *a,Row *r) {
    if(!in_scope(a,&r->record))return FALSE;
    if(a->curated_active&&!g_hash_table_contains(a->curated,r->record.name))return FALSE;
    guint status=gtk_drop_down_get_selected(GTK_DROP_DOWN(a->status_filter));
    if(status==1&&r->scanned)return FALSE;
    if(status>=2&&status<=7&&(!r->scanned||(guint)r->record.status!=status-2))return FALSE;
    if(status==8&&!r->record.dat_changed&&!r->record.dat_new)return FALSE;
    if(status==9&&!r->favorite)return FALSE;
    if(status==10&&!r->alternative)return FALSE;
    const char *query=gtk_editable_get_text(GTK_EDITABLE(a->search));
    if(!*query)return TRUE;
    char *n=g_utf8_casefold(r->record.name,-1),*q=g_utf8_casefold(query,-1);
    gboolean ok=strstr(n,q)!=NULL;g_free(n);g_free(q);return ok;
}
static gboolean matches(gpointer item,gpointer data){
    App *a=data;Row *r=row_data(item);
    guint status=gtk_drop_down_get_selected(GTK_DROP_DOWN(a->status_filter));
    if(a->alternatives_view)return !r->preferred&&base_matches(a,r);
    if(a->issue)return a->issue_flags&&r->index<a->catalogue.len&&(a->issue_flags[r->index]&MG_BIT(a->issue))&&(a->issue_category<0||(unsigned)a->issue_category==r->record.category);
    return (!a->prefs.best_version||status==9||status==10||r->preferred)&&base_matches(a,r);
}
/* Compute representatives from the same eligibility predicate as the list,
   before applying the GTK filter. This means exclusions, search, status,
   curated lists and a catalogue refresh can never strand an eligible family. */
static void select_best(App *a,gpointer *items,size_t n){
    a->best_hidden=0;
    if(!a->prefs.best_version||!n)return;
    bool *eligible=g_new0(bool,n),*keep=g_new0(bool,n);
    for(size_t i=0;i<n;i++)eligible[i]=base_matches(a,row_data(items[i]));
    bool *pins=pin_mask(a);a->best_hidden=best_select_profile(a->catalogue.records,n,eligible,keep,&a->prefs.hardware,pins);g_free(pins);
    for(size_t i=0;i<n;i++)row_data(items[i])->preferred=keep[i];
    g_free(eligible);g_free(keep);
}
static void refilter(App *a) {
    if(a->view_restore_tick){gtk_widget_remove_tick_callback(a->view,a->view_restore_tick);a->view_restore_tick=0;}
    dashboard(a);
    if(a->prefs.best_version){
        guint n=g_list_model_get_n_items(G_LIST_MODEL(a->rows));
        gpointer *items=g_new0(gpointer,n);
        for(guint i=0;i<n;i++)items[i]=g_list_model_get_item(G_LIST_MODEL(a->rows),i);
        select_best(a,items,n);
        for(guint i=0;i<n;i++)g_object_unref(items[i]);
        g_free(items);
    }else a->best_hidden=0;
    gtk_filter_changed(GTK_FILTER(a->filter),GTK_FILTER_CHANGE_DIFFERENT);update_count(a);
}
static void best_changed(GtkCheckButton *b,App *a){
    a->prefs.best_version=gtk_check_button_get_active(b);a->alternatives_view=FALSE;refilter(a);
}
static void search_changed(GtkSearchEntry *w,App *a){(void)w;if(*gtk_editable_get_text(GTK_EDITABLE(a->search))){a->issue=0;a->issue_category=-1;}refilter(a);}
static void status_changed(GObject *w,GParamSpec *p,App *a){(void)w;(void)p;if(gtk_drop_down_get_selected(GTK_DROP_DOWN(a->status_filter))){a->issue=0;a->issue_category=-1;}refilter(a);}
static void exclusion_visual(GtkCheckButton *b){
    GtkWidget *indicator=g_object_get_data(G_OBJECT(b),"indicator");
    if(!indicator)return;
    gboolean excluded=gtk_check_button_get_active(b);
    gtk_label_set_text(GTK_LABEL(indicator),excluded?"×":"✓");
    if(excluded)gtk_widget_add_css_class(indicator,"excluded");else gtk_widget_remove_css_class(indicator,"excluded");
    const char *name=g_object_get_data(G_OBJECT(b),"filter-name");
    char *desc=g_strdup_printf("%s — %s",name,excluded?"excluded":"included");
    gtk_accessible_update_property(GTK_ACCESSIBLE(b),GTK_ACCESSIBLE_PROPERTY_LABEL,desc,-1);g_free(desc);
}
static void filter_changed(GtkCheckButton *b,App *a) {
    exclusion_visual(b);
    if(a->updating_filters)return;
    unsigned i=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b),"index"));
    if(gtk_check_button_get_active(b))a->excluded|=UINT64_C(1)<<i;
    else a->excluded&=~(UINT64_C(1)<<i);
    refilter(a);
}
static void set_exclusions(App *a,uint64_t mask){
    /* Batch checkbox changes to avoid refiltering the full catalogue 61 times. */
    a->updating_filters=TRUE;a->excluded=mask&filter_all_mask();
    for(size_t i=0;i<filter_count;i++)
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->checks[i]),(a->excluded&(UINT64_C(1)<<i))!=0);
    a->updating_filters=FALSE;refilter(a);
}
static void exclude_all(GtkButton *b,App *a){(void)b;set_exclusions(a,filter_all_mask());}
static void show_all(GtkButton *b,App *a){(void)b;set_exclusions(a,0);}
static void pal_scope(GtkButton *b,App *a){
    (void)b;set_exclusions(a,(a->excluded&~(UINT64_C(1)<<12))|(UINT64_C(1)<<13)|FILTER_TV_UNKNOWN);
}
static void issue_clicked(GtkButton *b,App *a){
    a->alternatives_view=FALSE;
    unsigned issue=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b),"issue"));
    gtk_editable_set_text(GTK_EDITABLE(a->search),"");gtk_drop_down_set_selected(GTK_DROP_DOWN(a->status_filter),0);
    int category=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b),"category-scope"))-1;
    if(a->issue==issue&&a->issue_category==category){a->issue=0;a->issue_category=-1;}else{a->issue=issue;a->issue_category=category;}refilter(a);
}
static void selection_changed(GObject *o,GParamSpec *p,App *a) {
    (void)o;(void)p;
    gpointer item=gtk_single_selection_get_selected_item(a->selection);
    if(!item){gtk_label_set_text(GTK_LABEL(a->detail),"Select a title, or right-click for collection actions.");
        gtk_widget_set_sensitive(a->pin_button,FALSE);gtk_widget_set_sensitive(a->favorite_button,FALSE);return;}
    gtk_widget_set_sensitive(a->pin_button,TRUE);gtk_widget_set_sensitive(a->favorite_button,TRUE);
    Row *r=row_data(item);
    char observed[24]="Not calculated";
    if(r->record.has_observed_crc)g_snprintf(observed,sizeof observed,"%08"PRIx32,r->record.observed_crc);
    char *s=g_strdup_printf("%s  ·  %s  ·  %"PRIu64" bytes  ·  DAT CRC %08"PRIx32"  ·  Calculated CRC %s",
        r->record.name,category_names[r->record.category],r->record.size,r->record.crc,observed);
    char *detail=g_strdup_printf("%s · %s",category_display[r->record.category],best_reason(&r->record,&a->prefs.hardware));
    gtk_label_set_text(GTK_LABEL(a->detail),detail);gtk_widget_set_tooltip_text(a->detail,s);g_free(detail);g_free(s);
    gtk_button_set_label(GTK_BUTTON(a->pin_button),r->pinned?"Unpin preferred":"Pin preferred");
    gtk_button_set_label(GTK_BUTTON(a->favorite_button),r->favorite?"Unfavourite":"Favourite");
}
/* Keep the model identities on inventory-only changes. GtkColumnView recycles
 * cells, so an unchanged scan must not emit items-changed or reset its focus. */
static gboolean row_equal(const Row *a,const Row *b){
    const Record *x=&a->record,*y=&b->record;
    return a->index==b->index&&a->tags==b->tags&&a->scanned==b->scanned&&
        a->cached==b->cached&&a->preferred==b->preferred&&a->alternative==b->alternative&&
        a->pinned==b->pinned&&a->favorite==b->favorite&&x->size==y->size&&
        x->crc==y->crc&&x->status==y->status&&x->matches==y->matches&&
        x->observed_crc==y->observed_crc&&x->has_observed_crc==y->has_observed_crc&&
        x->dat_changed==y->dat_changed&&x->dat_new==y->dat_new&&
        !g_strcmp0(x->remote_folder,y->remote_folder);
}
static void repaint_cells(GtkWidget *w){
    GtkListItem *i=g_object_get_data(G_OBJECT(w),"catalogue-list-item");
    if(i&&gtk_list_item_get_item(i))cell_bind(NULL,i,g_object_get_data(G_OBJECT(w),"catalogue-column"));
    for(GtkWidget *c=gtk_widget_get_first_child(w);c;c=gtk_widget_get_next_sibling(c))repaint_cells(c);
}
static guint find_visible(App *a,const char *key){
    if(!key)return GTK_INVALID_LIST_POSITION;
    for(guint i=0;i<g_list_model_get_n_items(G_LIST_MODEL(a->sorted));i++){
        GObject *o=g_list_model_get_item(G_LIST_MODEL(a->sorted),i);
        char *k=record_key(&row_data(o)->record);gboolean found=!strcmp(k,key);
        g_free(k);g_object_unref(o);if(found)return i;
    }return GTK_INVALID_LIST_POSITION;
}
typedef struct {App *a;char *selected;double scroll;unsigned frames;} ViewRestore;
static void view_restore_free(gpointer p){ViewRestore *r=p;g_free(r->selected);g_free(r);}
static gboolean restore_view(GtkWidget *w,GdkFrameClock *clock,gpointer p){
    (void)clock;ViewRestore *r=p;App *a=r->a;
    GtkWidget *sc=gtk_widget_get_ancestor(w,GTK_TYPE_SCROLLED_WINDOW);
    if(!sc){a->view_restore_tick=0;return G_SOURCE_REMOVE;}
    gtk_single_selection_set_selected(a->selection,find_visible(a,r->selected));
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)),r->scroll);
    if(++r->frames<2)return G_SOURCE_CONTINUE;
    a->view_restore_tick=0;return G_SOURCE_REMOVE;
}
static gboolean cancel_view_restore(GtkEventControllerLegacy *c,GdkEvent *event,App *a){
    (void)c;GdkEventType type=gdk_event_get_event_type(event);
    if(a->view_restore_tick&&(type==GDK_BUTTON_PRESS||type==GDK_SCROLL||type==GDK_KEY_PRESS||type==GDK_TOUCH_BEGIN)){
        gtk_widget_remove_tick_callback(a->view,a->view_restore_tick);a->view_restore_tick=0;
    }return FALSE;
}
static void viewport_anchor(GtkWidget *w,App *a,double *top,guint *pos,char **key){
    GtkListItem *i=g_object_get_data(G_OBJECT(w),"catalogue-list-item");
    if(i&&gtk_list_item_get_item(i)&&gtk_widget_get_mapped(w)){
        graphene_rect_t b;
        if(gtk_widget_compute_bounds(w,a->view,&b)&&b.origin.y>=0&&b.origin.y<*top&&b.origin.y<gtk_widget_get_height(a->view)){
            *top=b.origin.y;*pos=gtk_list_item_get_position(i);g_free(*key);*key=record_key(&row_data(gtk_list_item_get_item(i))->record);
        }
    }
    for(GtkWidget *c=gtk_widget_get_first_child(w);c;c=gtk_widget_get_next_sibling(c))viewport_anchor(c,a,top,pos,key);
}
static void rebuild(App *a) {
    gpointer item=gtk_single_selection_get_selected_item(a->selection);
    char *selected=item?record_key(&row_data(item)->record):NULL;
    GtkWidget *sc=gtk_widget_get_ancestor(a->view,GTK_TYPE_SCROLLED_WINDOW);
    GtkAdjustment *adj=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc));
    double scroll=gtk_adjustment_get_value(adj);
    guint old_count=g_list_model_get_n_items(G_LIST_MODEL(a->rows));
    guint visible=g_list_model_get_n_items(G_LIST_MODEL(a->sorted));
    char *anchor=NULL;double top=G_MAXDOUBLE;guint old_pos=0;viewport_anchor(a->view,a,&top,&old_pos,&anchor);
    double pitch=visible?gtk_adjustment_get_upper(adj)/visible:0;
    GHashTable *old_visible=g_hash_table_new(g_direct_hash,g_direct_equal);
    for(guint i=0;i<visible;i++){
        GObject *o=g_list_model_get_item(G_LIST_MODEL(a->sorted),i);
        g_hash_table_add(old_visible,o);g_object_unref(o);
    }
    gboolean stable=old_count==a->catalogue.len,changed=FALSE,filter_dirty=FALSE,sort_dirty=FALSE;
    gpointer *items=g_new0(gpointer,a->catalogue.len);
    size_t *winner=g_new(size_t,a->catalogue.len);
    bool *pins=pin_mask(a);
    best_cleanup_profile(a->catalogue.records,a->catalogue.len,winner,NULL,NULL,&a->prefs.hardware,pins);
    for(size_t i=0;i<a->catalogue.len;i++){
        const Record *r=&a->catalogue.records[i];
        Row *row=g_new0(Row,1);row->record=*r;row->record.name=g_strdup(r->name);row->record.local_path=NULL;row->record.remote_folder=g_strdup(r->remote_folder);row->index=i;
        row->scanned=a->scanned||a->cached;row->cached=a->cached;row->alternative=winner[i]!=SIZE_MAX;row->pinned=pins[i];
        char *key=record_key(r);row->favorite=g_hash_table_contains(a->favorites,key);g_free(key);
        row->tags=record_tags(a,r);
        filter_version(r->name,row->version,sizeof row->version);
        GtkStringObject *obj=gtk_string_object_new(r->name);
        g_object_set_data_full(G_OBJECT(obj),"row",row,row_free);
        items[i]=obj;
    }
    g_free(winner);g_free(pins);dashboard(a);select_best(a,items,a->catalogue.len);
    if(stable)for(guint i=0;i<old_count;i++){
        GObject *o=g_list_model_get_item(G_LIST_MODEL(a->rows),i);
        Row *old=row_data(o),*next=row_data(items[i]);
        stable=old->record.category==next->record.category&&!strcmp(old->record.name,next->record.name);
        g_object_unref(o);if(!stable)break;
    }
    if(stable){
        for(guint i=0;i<old_count;i++){
            GObject *o=g_list_model_get_item(G_LIST_MODEL(a->rows),i);
            if(!row_equal(row_data(o),row_data(items[i]))){
                g_object_set_data_full(o,"row",g_object_steal_data(items[i],"row"),row_free);
                changed=TRUE;
            }
            if(matches(o,a)!=g_hash_table_contains(old_visible,o))filter_dirty=TRUE;
            g_object_unref(o);
        }
        GtkSorter *sorter=gtk_sort_list_model_get_sorter(a->sorted);
        if(changed&&sorter){
            GObject *prev=NULL;
            for(guint i=0;i<visible;i++){
                GObject *o=g_list_model_get_item(G_LIST_MODEL(a->sorted),i);
                if(prev&&gtk_sorter_compare(sorter,prev,o)==GTK_ORDERING_LARGER)sort_dirty=TRUE;
                g_clear_object(&prev);prev=o;if(sort_dirty)break;
            }g_clear_object(&prev);
        }
    }
    if(!stable||filter_dirty||sort_dirty){
        GtkWidget *focus=gtk_window_get_focus(a->window);
        if(focus&&gtk_widget_is_ancestor(focus,a->view))gtk_widget_grab_focus(a->search);
        if(!stable)g_list_store_splice(a->rows,0,old_count,items,(guint)a->catalogue.len);
        if(filter_dirty)gtk_filter_changed(GTK_FILTER(a->filter),GTK_FILTER_CHANGE_DIFFERENT);
        if(sort_dirty)gtk_sorter_changed(gtk_sort_list_model_get_sorter(a->sorted),GTK_SORTER_CHANGE_DIFFERENT);
        gtk_single_selection_set_selected(a->selection,find_visible(a,selected));
        guint new_pos=find_visible(a,anchor);
        if(new_pos!=GTK_INVALID_LIST_POSITION)scroll+=((double)new_pos-old_pos)*pitch;
        gtk_adjustment_set_value(adj,scroll);
        if(a->view_restore_tick)gtk_widget_remove_tick_callback(a->view,a->view_restore_tick);
        if(gtk_widget_get_mapped(a->view)){
            ViewRestore *restore=g_new0(ViewRestore,1);restore->a=a;restore->selected=g_strdup(selected);restore->scroll=scroll;
            a->view_restore_tick=gtk_widget_add_tick_callback(a->view,restore_view,restore,view_restore_free);
        }else a->view_restore_tick=0;
    }
    if(changed)repaint_cells(a->view);
    for(size_t i=0;i<a->catalogue.len;i++)g_object_unref(items[i]);
    g_free(items);g_hash_table_unref(old_visible);g_free(selected);g_free(anchor);
    update_count(a);selection_changed(NULL,NULL,a);
}
static char *display_name(const char *name){
    const char *end=strchr(name,'_');if(!end)end=strrchr(name,'.');if(!end)end=name+strlen(name);
    GString *s=g_string_new("");
    for(const char *p=name;p<end;p++){
        if(p>name&&g_ascii_isupper(*p)&&(g_ascii_islower(p[-1])||(p+1<end&&g_ascii_isupper(p[-1])&&g_ascii_islower(p[1]))))g_string_append_c(s,' ');
        g_string_append_c(s,*p);
    }
    return g_string_free(s,FALSE);
}
static void cell_setup(GtkSignalListItemFactory *f,GtkListItem *i,gpointer data) {
    (void)f;GtkWidget *l=label("");gtk_label_set_ellipsize(GTK_LABEL(l),PANGO_ELLIPSIZE_END);
    gtk_widget_set_margin_start(l,10);gtk_widget_set_margin_end(l,10);
    gtk_widget_set_margin_top(l,0);gtk_widget_set_margin_bottom(l,0);gtk_widget_add_css_class(l,"catalogue-cell");gtk_list_item_set_child(i,l);g_object_set_data(G_OBJECT(l),"catalogue-list-item",i);
    GtkGesture *gesture=gtk_gesture_click_new();gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture),GDK_BUTTON_SECONDARY);
    g_object_set_data(G_OBJECT(gesture),"list-item",i);g_signal_connect(gesture,"pressed",G_CALLBACK(context_menu),data);
    gtk_widget_add_controller(l,GTK_EVENT_CONTROLLER(gesture));
}
static const char *row_status(Row *r){
    if(r->record.dat_changed){
        if(!r->scanned)return "DAT changed — rescan";
        if(r->record.status==WRONG_CRC||r->record.status==WRONG_SIZE)return "DAT changed / mismatch";
    }
    if(r->cached)return r->record.status==VALID?"Saved / verified":r->record.status==MISSING?"Saved / missing":"Saved / review";
    if(r->record.dat_new&&r->record.status==MISSING)return "New in DAT";
    return r->scanned?status_labels[r->record.status]:"Not scanned";
}
static void cell_bind(GtkSignalListItemFactory *f,GtkListItem *i,gpointer data) {
    (void)f;Row *r=row_data(gtk_list_item_get_item(i));GtkWidget *l=gtk_list_item_get_child(i);
    g_object_set_data(G_OBJECT(l),"catalogue-column",data);
    for(size_t k=0;k<G_N_ELEMENTS(status_classes);k++)gtk_widget_remove_css_class(l,status_classes[k]);
    char *size=NULL,*name=NULL;const char *s="";
    switch(GPOINTER_TO_UINT(data)){
    case 0:name=display_name(r->record.name);s=name;break;
    case 1:s=*r->version?r->version:"—";break;
    case 2:s=filter_platform(r->tags);break;
    case 3:size=g_format_size(r->record.size);s=size;gtk_label_set_xalign(GTK_LABEL(l),1);break;
    case 5:s=category_display[r->record.category];break;
    case 4:s=row_status(r);if(r->scanned)gtk_widget_add_css_class(l,status_classes[r->record.status]);break;
    }
    gtk_label_set_text(GTK_LABEL(l),s);gtk_widget_set_tooltip_text(l,GPOINTER_TO_UINT(data)==0?r->record.name:s);g_free(size);g_free(name);
}
static gint compare(gconstpointer aa,gconstpointer bb,gpointer data) {
    Row *a=row_data((gpointer)aa),*b=row_data((gpointer)bb);
    switch(GPOINTER_TO_UINT(data)) {
    case 1:return best_version_compare(a->version,b->version);
    case 2:return g_strcmp0(filter_platform(a->tags),filter_platform(b->tags));
    case 3:return (a->record.size>b->record.size)-(a->record.size<b->record.size);
    case 4:return g_strcmp0(row_status(a),row_status(b));
    case 5:return (a->record.category>b->record.category)-(a->record.category<b->record.category);
    default:return g_ascii_strcasecmp(a->record.name,b->record.name);
    }
}
static void work_free(gpointer data){Work *w=data;core_clear(&w->result);layout_clear(&w->plan);if(w->indices)g_array_unref(w->indices);g_free(w->path);g_free(w->kind);g_free(w->drive_volume);g_free(w->partition);g_free(w->partition_label);hdf_session_free(w->opened);g_free(w);}
static bool is_cancelled(void *d){Work *w=d;return g_cancellable_is_cancelled(w->app->cancellable);}
static void on_progress(size_t n,void *d){Work *w=d;g_atomic_int_set(&w->app->progress_count,(gint)n);}
static const char *repair_path(const Catalogue *c,size_t i,const char *root){
    const Record *r=&c->records[i];size_t n=strlen(root);while(n>1&&root[n-1]=='/')n--;
    if((r->status!=WRONG_CRC&&r->status!=WRONG_SIZE)||r->matches!=1||!r->local_path||
       (i&&!strcmp(r->name,c->records[i-1].name))||(i+1<c->len&&!strcmp(r->name,c->records[i+1].name))||
       strncmp(r->local_path,root,n)||r->local_path[n]!='/')return NULL;
    return r->local_path+n+1;
}
static void drive_cancel(GCancellable *c,gpointer data){(void)c;g_subprocess_send_signal(G_SUBPROCESS(data),SIGTERM);}
static void drive_worker(Work *w,GCancellable *cancel){
    GError *err=NULL;char *manifest=NULL;int fd=g_file_open_tmp("whdget-drive-XXXXXX",&manifest,&err);
    GString *contents=g_string_new(NULL);GSubprocess *proc=NULL;GDataInputStream *stream=NULL;gulong hook=0;
    char *script=NULL,*mib=NULL,*line=NULL;gboolean ready=FALSE;
    if(fd<0)goto done;
    close(fd);
    for(guint i=0;i<w->indices->len;i++){
        size_t index=g_array_index(w->indices,size_t,i);Record *r=&w->app->catalogue.records[index];
        g_string_append_len(contents,r->local_path,(gssize)strlen(r->local_path)+1);
        g_string_append_len(contents,w->plan.paths[index],(gssize)strlen(w->plan.paths[index])+1);
        g_string_append_printf(contents,"%" PRIu64,r->size);g_string_append_c(contents,'\0');
        g_string_append_printf(contents,"%08" PRIx32,r->crc);g_string_append_c(contents,'\0');
    }
    if(!g_file_set_contents(manifest,contents->str,(gssize)contents->len,&err))goto done;
    script=g_strdup(DRIVE_SCRIPT);
    if(!g_file_test(script,G_FILE_TEST_IS_REGULAR)){
        char *exe=g_file_read_link("/proc/self/exe",&err);if(!exe)goto done;
        char *dir=g_path_get_dirname(exe);g_free(script);script=g_build_filename(dir,"tools","drive.py",NULL);g_free(dir);g_free(exe);
    }
    mib=g_strdup_printf("%u",w->drive_mib);
    const char *args[15]={"/usr/bin/python3",script,w->path,manifest,"--volume",w->drive_volume,"--mib",mib,NULL};
    unsigned pos=8;if(w->drive_existing)args[pos++]="--existing";if(w->drive_hardware)args[pos++]="--hardware";if(w->partition){args[pos++]="--partition";args[pos++]=w->partition;}args[pos]=NULL;
    if(g_cancellable_is_cancelled(cancel))goto done;
    proc=g_subprocess_newv(args,G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_MERGE,&err);if(!proc)goto done;
    hook=g_cancellable_connect(cancel,G_CALLBACK(drive_cancel),proc,NULL);
    stream=g_data_input_stream_new(g_subprocess_get_stdout_pipe(proc));
    while((line=g_data_input_stream_read_line(stream,NULL,NULL,&err))){
        if(g_str_has_prefix(line,"PROGRESS ")){if(g_str_has_suffix(line,"created"))w->created++;else w->skipped++;on_progress(w->created+w->skipped,w);}
        else if(g_str_has_prefix(line,"READY "))ready=TRUE;
        else if(g_str_has_prefix(line,"ERROR "))g_strlcpy(w->first_error,line+6,sizeof w->first_error);
        g_free(line);
    }
    if(!g_subprocess_wait_check(proc,NULL,err?NULL:&err))ready=FALSE;
done:
    if(hook)g_cancellable_disconnect(cancel,hook);
    if(!ready){w->failed++;if(!*w->first_error)g_strlcpy(w->first_error,err?err->message:"Cancelled or drive qualification incomplete — do not attach until checked",sizeof w->first_error);}
    g_clear_error(&err);g_clear_object(&stream);g_clear_object(&proc);if(manifest)g_unlink(manifest);
    g_free(manifest);g_free(script);g_free(mib);g_string_free(contents,TRUE);
}
static char *drive_script(void){
    if(g_file_test(DRIVE_SCRIPT,G_FILE_TEST_IS_REGULAR))return g_strdup(DRIVE_SCRIPT);
    char *exe=g_file_read_link("/proc/self/exe",NULL);if(!exe)return NULL;
    char *dir=g_path_get_dirname(exe),*script=g_build_filename(dir,"tools","drive.py",NULL);g_free(dir);g_free(exe);return script;
}
static int download_record(App *a,const char *root,const char *rel,const Record *r,const RemoteLogin *login,const CoreJob *job,char *err,size_t n,gboolean repair){
    if(a->hdf){
        if(!hdf_session_check(a->hdf)){g_strlcpy(err,"HDF mount lost; close the drive and reopen it",n);return PUBLISH_FAILED;}
        char *parent=g_path_get_dirname(a->hdf->image);struct statvfs fs;
        gboolean enough=statvfs(parent,&fs)==0&&(uint64_t)fs.f_bavail*fs.f_frsize>=UINT64_C(16)*1024*1024&&r->size<=(uint64_t)fs.f_bavail*fs.f_frsize-UINT64_C(16)*1024*1024&&r->size<UINT64_C(2147483648);
        g_free(parent);if(!enough){g_strlcpy(err,"Not enough free space on the Linux disk for this archive and safety reserve",n);return PUBLISH_FAILED;}
        int rc=remote_download_mounted(a->hdf->fd,a->hdf->mount_id,rel,r,a->prefs.archives[r->category],a->prefs.nested[r->category],login,job,err,n,repair);
        if(!hdf_session_check(a->hdf)){g_strlcpy(err,"HDF mount lost during download; do not attach until checked",n);return PUBLISH_FAILED;}return rc;
    }
    return repair?remote_repair(root,rel,r,a->prefs.archives[r->category],a->prefs.nested[r->category],login,job,err,n):
        remote_download(root,rel,r,a->prefs.archives[r->category],a->prefs.nested[r->category],login,job,err,n);
}
static int remove_single(App *a,const Catalogue *c,size_t ix,bool remove,const CoreJob *job,char *err,size_t n){
    return a->hdf?cleanup_single_mounted(a->hdf->fd,a->hdf->mount_id,c,ix,remove,job,err,n):cleanup_single(c,ix,remove,job,err,n);
}
static int remove_pair(App *a,const char *root,const Record *r,const Record *keep,const CoreJob *job,char *err,size_t n){
    return a->hdf?cleanup_remove_mounted(a->hdf->fd,a->hdf->mount_id,root,r,keep,job,err,n):cleanup_remove(root,r,keep,job,err,n);
}
static void worker(GTask *task,gpointer source,gpointer data,GCancellable *cancel) {
    (void)source;(void)cancel;Work *w=data;CoreJob job={is_cancelled,on_progress,w};
    int rc;char error[256]="";
    if(w->hdf_open){
        GError *e=NULL;char *script=drive_script();
        if(script)w->opened=hdf_session_open(script,w->path,w->partition,w->hdf_create,w->drive_mib,cancel,&e);
        g_free(script);if(w->opened)g_task_return_boolean(task,TRUE);
        else if(e)g_task_return_error(task,e);
        else g_task_return_new_error(task,G_IO_ERROR,G_IO_ERROR_FAILED,"Cannot find the HDF helper");
        return;
    }
    if(w->hdf_close){
        GError *e=NULL;gboolean ok=hdf_session_close(w->app->hdf,&e);
        if(ok)g_task_return_boolean(task,TRUE);else if(e)g_task_return_error(task,e);else g_task_return_new_error(task,G_IO_ERROR,G_IO_ERROR_FAILED,"HDF close failed");
        return;
    }
    if(w->app->hdf&&!hdf_session_check(w->app->hdf)){
        if(w->transfer){w->failed++;g_strlcpy(w->first_error,"HDF mount lost; no files changed",sizeof w->first_error);g_task_return_boolean(task,TRUE);}
        else g_task_return_new_error(task,G_IO_ERROR,G_IO_ERROR_FAILED,"HDF mount lost; close and reopen the drive");
        return;
    }
    if(w->drive){drive_worker(w,cancel);g_task_return_boolean(task,TRUE);return;}
    if(w->transfer){
        RemoteLogin login={w->app->username,w->app->password};
        if(!w->copy){struct stat st;Catalogue *c=&w->app->catalogue;
            if(!c->scan_root||strcmp(w->path,c->scan_root)||lstat(w->path,&st)<0||!S_ISDIR(st.st_mode)||
                c->root_dev!=(uint64_t)st.st_dev||c->root_ino!=(uint64_t)st.st_ino){
                w->failed++;g_strlcpy(w->first_error,"Collection folder changed; check it again before continuing",sizeof w->first_error);g_task_return_boolean(task,TRUE);return;
            }
        }
        if(w->single||w->replace){
            Catalogue *c=&w->app->catalogue;
            if(w->single){
                if(remove_single(w->app,c,w->old_index,!w->verify,&job,error,sizeof error)==0)w->created++;
                else if(!is_cancelled(w)){w->failed++;g_strlcpy(w->first_error,error,sizeof w->first_error);}
            }else{
                const Record *target=&c->records[w->new_index];
                Catalogue fresh={0};
                /* Reconcile the original volume before publishing anything. */
                if(core_clone(&fresh,c)<0||core_scan_quick(&fresh,w->path,&job)<0)g_strlcpy(error,core_error(),sizeof error);
                else {
                    int result=PUBLISH_ALREADY_VALID;
                    if(fresh.records[w->new_index].status!=VALID)
                        result=download_record(w->app,w->path,w->plan.paths[w->new_index],target,&login,&job,error,sizeof error,FALSE);
                    if(result>=0&&!is_cancelled(w)&&core_scan_quick(&fresh,w->path,&job)==0){
                        /* Verify both from the live volume; failed verification leaves both files. */
                        if(remove_single(w->app,&fresh,w->new_index,false,&job,error,sizeof error)==0&&
                           remove_single(w->app,&fresh,w->old_index,false,&job,error,sizeof error)==0&&
                           remove_pair(w->app,w->path,&fresh.records[w->old_index],&fresh.records[w->new_index],&job,error,sizeof error)==0)w->created++;
                    }else if(result>=0&&!is_cancelled(w))g_strlcpy(error,core_error(),sizeof error);
                }
                core_clear(&fresh);
                if(!w->created&&!is_cancelled(w)){w->failed++;g_strlcpy(w->first_error,*error?error:"Replacement could not be verified; old file retained",sizeof w->first_error);}
            }
            g_task_return_boolean(task,TRUE);return;
        }
        for(guint i=0;i<w->indices->len;i++){
            if(is_cancelled(w))break;
            if(w->app->hdf&&!hdf_session_check(w->app->hdf)){w->failed++;g_strlcpy(w->first_error,"HDF mount lost; stopped without writing to the host",sizeof w->first_error);break;}
            if(w->cleanup){
                CleanupPair pair=g_array_index(w->indices,CleanupPair,i);
                Record *r=&w->app->catalogue.records[pair.candidate];
                if(remove_pair(w->app,w->path,r,&w->app->catalogue.records[pair.preferred],&job,error,sizeof error)==0)w->created++;
                else if(!is_cancelled(w)){w->failed++;if(!*w->first_error)g_snprintf(w->first_error,sizeof w->first_error,"%s: %s",r->name,error);}
                on_progress(i+1,w);continue;
            }
            size_t index=g_array_index(w->indices,size_t,i);Record *r=&w->app->catalogue.records[index];
            const char *repair=w->repair?repair_path(&w->app->catalogue,index,w->path):NULL;
            int result=w->copy?copy_archive(w->path,w->plan.paths[index],r,&job,error,sizeof error):download_record(w->app,w->path,repair?repair:w->plan.paths[index],r,&login,&job,error,sizeof error,repair!=NULL);
            if(result==PUBLISH_CREATED)w->created++;else if(result==PUBLISH_ALREADY_VALID)w->skipped++;
            else if(!is_cancelled(w)){w->failed++;if(!*w->first_error)g_snprintf(w->first_error,sizeof w->first_error,"%s: %s",r->name,error);}
            on_progress(i+1,w);
        }
        g_task_return_boolean(task,TRUE);return;
    }
    if(w->restore){rc=w->app->hdf?state_load_hdf(&w->result,collection_key(w->app),w->path,&job):state_load(&w->result,w->path,&job);}
    else if(w->remote){
        const char *urls[CATEGORY_COUNT];for(unsigned i=0;i<CATEGORY_COUNT;i++)urls[i]=w->app->prefs.dat[i];
        RemoteLogin login={w->app->username,w->app->password};
        rc=core_clone(&w->result,&w->app->catalogue);
        if(rc==0)rc=remote_refresh(&w->result,urls,&login,&job,error,sizeof error);
    }
    else if(w->scan){rc=core_clone(&w->result,&w->app->catalogue);if(rc==0){gboolean quick=w->quick;
        if(w->app->hdf&&w->result.scan_root&&(w->result.root_dev!=w->app->hdf->dev||w->result.root_ino!=w->app->hdf->ino))quick=FALSE;
        rc=quick?core_scan_quick(&w->result,w->path,&job):core_scan(&w->result,w->path,&job);}}
    else {rc=core_clone(&w->result,&w->app->catalogue);if(rc==0)rc=core_load_category(&w->result,w->path,(unsigned)layout_category(w->kind),&job);}
    if(rc==0&&w->app->hdf&&!hdf_session_check(w->app->hdf)){rc=-1;g_strlcpy(error,"HDF mount changed during the operation",sizeof error);}
    if(rc<0&&w->restore&&!w->app->catalogue.len&&w->path){core_clear(&w->result);rc=state_load(&w->result,NULL,&job);}
    if(rc==0&&!w->restore&&!is_cancelled(w)&&!g_getenv("WHDGET_GUI_TEST")){
        if(!w->scan){Catalogue metadata={0};if(core_clone(&metadata,&w->result)==0){core_forget_inventory(&metadata);state_save(&metadata,NULL);core_clear(&metadata);}}
        if(collection_path(w->app)&&state_save(&w->result,collection_key(w->app))<0)g_strlcpy(w->first_error,"Could not save the collection cache",sizeof w->first_error);
    }
    if(rc<0)g_task_return_new_error(task,G_IO_ERROR,G_IO_ERROR_FAILED,"%s",*error?error:core_error());
    else g_task_return_boolean(task,TRUE);
}
static gboolean tick(gpointer data) {
    App *a=data;gtk_progress_bar_pulse(GTK_PROGRESS_BAR(a->progress));
    int n=g_atomic_int_get(&a->progress_count);
    if(n){char *s=g_strdup_printf(a->transferring?"Transfer · %d archives processed":a->scanning?"Scanning collection · %d matched":"Loading catalogue · %d entries",n);if(g_strcmp0(gtk_label_get_text(GTK_LABEL(a->status)),s))gtk_label_set_text(GTK_LABEL(a->status),s);g_free(s);}
    return G_SOURCE_CONTINUE;
}
static void start_mode(App *,const char *,gboolean,gboolean,gboolean,gboolean,gboolean);
static void finished(GObject *source,GAsyncResult *res,gpointer data) {
    (void)source;App *a=data;GTask *task=G_TASK(res);Work *w=g_task_get_task_data(task);
    GError *error=NULL;gboolean ok=g_task_propagate_boolean(task,&error);
    gboolean cancelled=g_cancellable_is_cancelled(a->cancellable);
    gboolean reconcile=FALSE;
    if(w->hdf_open||w->hdf_close){
        if(w->hdf_open&&ok&&!cancelled&&w->opened){
            if(!g_getenv("WHDGET_GUI_TEST"))state_save_choices(collection_key(a),&a->catalogue,&a->prefs.hardware,a->pins,a->favorites,a->ignored);
            g_free(a->destination);g_free(a->image_path);a->hdf=w->opened;w->opened=NULL;
            a->destination=g_strdup(a->hdf->mount);a->image_path=g_strdup(a->hdf->image);
            g_free(a->partition_key);a->partition_key=g_strcmp0(a->hdf->partition,"1")==0?NULL:g_strdup_printf("%s\npartition=%s",a->image_path,a->hdf->partition);
            g_free(a->partition_label);a->partition_label=g_strdup(w->partition_label?w->partition_label:"Partition 1");
            core_forget_inventory(&a->catalogue);a->scanned=a->cached=FALSE;
            state_load_choices(collection_key(a),&a->prefs.hardware,a->pins,a->favorites,a->ignored);neutral_preferences(a);
            remember_folder(a,a->image_path);destination_label(a);watch_folder(a);rebuild(a);save_settings(a);
            gtk_label_set_text(GTK_LABEL(a->status),"HDF open — check or download your collection");
        }else if(w->hdf_close){
            hdf_session_free(a->hdf);a->hdf=NULL;g_clear_pointer(&a->destination,g_free);
            core_forget_inventory(&a->catalogue);a->scanned=a->cached=FALSE;watch_folder(a);destination_label(a);rebuild(a);save_settings(a);
            gtk_label_set_text(GTK_LABEL(a->status),ok?"HDF safely closed — ready for your Amiga or emulator":"HDF close failed — do not use the image until checked");
            if(!ok){a->closing=FALSE;message(a,GTK_MESSAGE_ERROR,"HDF did not close safely",error?error->message:"Check the image before using it.");}
        }else if(!a->closing)message(a,GTK_MESSAGE_ERROR,"Could not open HDF",cancelled?"Cancelled":error?error->message:"Unknown error");
        g_clear_error(&error);g_clear_object(&a->cancellable);if(a->timer)g_source_remove(a->timer);a->timer=0;
        a->busy=FALSE;gtk_widget_set_sensitive(a->actions,TRUE);gtk_widget_set_visible(a->cancel,FALSE);gtk_widget_set_visible(a->progress,FALSE);
        if(a->closing){if(a->hdf)start_hdf_close(a);else gtk_window_destroy(a->window);}
        else if(w->hdf_open&&ok&&!cancelled&&a->hdf){
            /* Restore the image's saved catalogue, then reconcile the real mount. */
            if(g_getenv("WHDGET_GUI_TEST")){if(a->catalogue.len)start_mode(a,a->destination,TRUE,FALSE,FALSE,FALSE,FALSE);}
            else start_mode(a,a->destination,FALSE,FALSE,FALSE,TRUE,TRUE);
        }
        return;
    }
    if(w->transfer){
        if(w->replace&&w->created){
            set_preferred(a,w->old_index,w->new_index);save_settings(a);
        }
        if(!w->drive&&(!w->copy||w->failed)){a->cached=a->catalogue.scan_root!=NULL;a->scanned=FALSE;rebuild(a);}
        reconcile=!w->copy;
        char *summary=w->drive?g_strdup_printf("%s — %u copied, %u already valid",w->failed?"Drive not qualified":"Drive verified after remount",w->created,w->skipped):w->single?g_strdup(w->created?(w->verify?"Archive verified":"Archive removed"):cancelled?"Cancelled":"Archive unchanged"):
            w->replace?g_strdup(w->created?"Edition replaced and preference saved":cancelled?"Cancelled — original retained":"Replacement incomplete — original retained"):w->cleanup?g_strdup_printf("%s — %u removed, %u protected.",cancelled?"Cleanup cancelled":"Cleanup complete",w->created,w->failed):g_strdup_printf("%s — %u created, %u already valid, %u failed.",cancelled?"Cancelled":w->copy?"Copy complete":"Download complete",w->created,w->skipped,w->failed);
        gtk_label_set_text(GTK_LABEL(a->status),summary);
        if(!a->closing&&w->failed)message(a,GTK_MESSAGE_WARNING,w->drive?"Drive export incomplete — do not attach until checked":w->cleanup?"Some alternatives were retained":"Some archives were not published",w->first_error);
        if(w->drive&&!w->failed&&!a->closing)message(a,GTK_MESSAGE_INFO,"Drive verified","The archive-storage HDF was cleanly unmounted and verified after remount. Attach it as a non-bootable data drive in your emulator. No OS or games were unpacked.");
        g_free(summary);
    }else if(ok&&!cancelled){
        core_clear(&a->catalogue);a->catalogue=w->result;w->result=(Catalogue){0};
        if(w->remote){g_clear_pointer(&a->prefs.refresh_error,g_free);save_settings(a);}
        a->scanned=w->scan;a->cached=!w->scan&&a->catalogue.scan_root!=NULL;
        if(!w->scan&&!w->remote&&!w->restore){g_free(a->source);a->source=g_strdup(w->path);g_free(a->kind);a->kind=g_strdup(w->kind);}
        rebuild(a);reconcile=!w->scan&&a->destination!=NULL;
        char *summary=w->scan?g_strdup_printf("Collection checked · %zu CRC checks · %zu cached",a->catalogue.checked,a->catalogue.reused):
            g_strdup(w->restore?"Saved catalogue restored":"Catalogue loaded");
        if(*w->first_error){char *with=g_strdup_printf("%s · %s",summary,w->first_error);g_free(summary);summary=with;}
        gtk_label_set_text(GTK_LABEL(a->status),summary);g_free(summary);
    }else if(w->restore&&!cancelled){
        gtk_label_set_text(GTK_LABEL(a->status),a->catalogue.len?"No saved inventory for this folder":"Update catalogue to load the title list, or import local metadata.");reconcile=a->catalogue.len&&a->destination;
    }else{
        if(w->remote){g_free(a->prefs.refresh_error);a->prefs.refresh_error=g_strdup(cancelled?"Refresh cancelled":error?error->message:"Refresh failed");save_settings(a);dashboard(a);}
        if(w->scan&&!cancelled){a->cached=a->catalogue.scan_root!=NULL;a->scanned=FALSE;rebuild(a);}
        gtk_label_set_text(GTK_LABEL(a->status),cancelled?"Cancelled — previous catalogue retained":w->scan?"Collection unavailable or changed — saved inventory retained":"Operation failed — previous catalogue retained");
        if(!cancelled&&!a->closing&&!w->automatic)message(a,GTK_MESSAGE_ERROR,w->scan?"Scan failed":w->remote?"Catalogue refresh failed":"Catalogue import failed",error?error->message:"Unknown error");
    }
    g_clear_error(&error);g_clear_object(&a->cancellable);if(a->timer)g_source_remove(a->timer);a->timer=0;
    a->busy=FALSE;a->transferring=FALSE;gtk_widget_set_sensitive(a->actions,TRUE);gtk_widget_set_visible(a->cancel,FALSE);gtk_widget_set_visible(a->progress,FALSE);
    if(a->closing){if(a->hdf)start_hdf_close(a);else gtk_window_destroy(a->window);}
    else if(reconcile&&a->destination&&!g_getenv("WHDGET_GUI_TEST"))start_mode(a,a->destination,TRUE,FALSE,TRUE,FALSE,TRUE);

}
static void start_mode(App *a,const char *path,gboolean scan,gboolean remote,gboolean quick,gboolean restore,gboolean automatic) {
    if(a->busy)return;
    a->busy=TRUE;a->scanning=scan;a->cancellable=g_cancellable_new();g_atomic_int_set(&a->progress_count,0);
    Work *w=g_new0(Work,1);w->app=a;w->path=g_strdup(path);w->scan=scan;w->remote=remote;w->quick=quick;w->restore=restore;w->automatic=automatic;
    w->kind=g_strdup(kinds[gtk_drop_down_get_selected(GTK_DROP_DOWN(a->category))]);
    gtk_widget_set_sensitive(a->actions,FALSE);
    if(!(automatic&&scan)){gtk_widget_set_visible(a->cancel,TRUE);gtk_widget_set_visible(a->progress,TRUE);
    gtk_label_set_text(GTK_LABEL(a->status),restore?"Restoring saved catalogue…":scan?(quick?"Checking changed files…":"Verifying all archives…"):remote?"Refreshing catalogues…":"Loading catalogue…");
    a->timer=g_timeout_add(100,tick,a);}
    GTask *t=g_task_new(NULL,a->cancellable,finished,a);g_task_set_task_data(t,w,work_free);
    g_task_run_in_thread(t,worker);g_object_unref(t);
}
static void start(App *a,const char *path,gboolean scan){start_mode(a,path,scan,FALSE,FALSE,FALSE,FALSE);}
static void refresh(GtkButton *b,App *a){
    (void)b;if(a->busy)return;
    gboolean configured=FALSE;
    for(unsigned i=0;i<CATEGORY_COUNT;i++)if(a->prefs.dat[i]&&*a->prefs.dat[i])configured=TRUE;
    if(!configured){message(a,GTK_MESSAGE_INFO,"Configure DAT sources","Open Settings and enter an authorized catalogue URL for each desired category.");return;}
    start_mode(a,NULL,FALSE,TRUE,FALSE,FALSE,FALSE);
}
static void start_transfer(App *a,Work *w){
    if(a->busy){work_free(w);return;}a->busy=TRUE;a->scanning=FALSE;a->transferring=TRUE;
    a->cancellable=g_cancellable_new();g_atomic_int_set(&a->progress_count,0);
    gtk_widget_set_sensitive(a->actions,FALSE);gtk_widget_set_visible(a->cancel,TRUE);gtk_widget_set_visible(a->progress,TRUE);
    gtk_label_set_text(GTK_LABEL(a->status),w->cleanup?"Rechecking and removing approved alternatives…":"Verifying and transferring archives…");
    a->timer=g_timeout_add(100,tick,a);
    GTask *t=g_task_new(NULL,a->cancellable,finished,a);g_task_set_task_data(t,w,work_free);
    g_task_run_in_thread(t,worker);g_object_unref(t);
}
static void cancel_work(GtkButton *b,App *a){(void)b;if(a->cancellable)g_cancellable_cancel(a->cancellable);}
static void save_settings(App *a) {
    if(!a->prefs_path||g_getenv("WHDGET_GUI_TEST"))return;
    g_free(a->prefs.destination);a->prefs.destination=g_strdup(collection_path(a));a->prefs.destination_hdf=a->image_path!=NULL;
    g_free(a->prefs.search);a->prefs.search=g_strdup(gtk_editable_get_text(GTK_EDITABLE(a->search)));
    g_strfreev(a->prefs.curated);a->prefs.curated=g_new0(char*,g_hash_table_size(a->curated)+1);
    GHashTableIter it;gpointer key;size_t ix=0;g_hash_table_iter_init(&it,a->curated);while(g_hash_table_iter_next(&it,&key,NULL))a->prefs.curated[ix++]=g_strdup(key);
    a->prefs.curated_active=a->curated_active;
    a->prefs.filters=a->excluded;a->prefs.status=gtk_drop_down_get_selected(GTK_DROP_DOWN(a->status_filter));
    a->prefs.category=gtk_drop_down_get_selected(GTK_DROP_DOWN(a->category));
    a->prefs.layout.mode=gtk_drop_down_get_selected(GTK_DROP_DOWN(a->layout));
    state_save_choices(collection_key(a),&a->catalogue,&a->prefs.hardware,a->pins,a->favorites,a->ignored);
    GError *error=NULL;if(!prefs_save(&a->prefs,a->prefs_path,&error)){g_warning("Preferences: %s",error->message);g_clear_error(&error);}
}
static void show_native(App *a,GtkFileChooserNative *d,GCallback response){
    a->native_dialog=GTK_NATIVE_DIALOG(d);
    gtk_native_dialog_set_modal(a->native_dialog,TRUE);
    g_signal_connect(d,"response",response,a);gtk_native_dialog_show(a->native_dialog);
}
static void native_finished(App *a,GtkNativeDialog *d){
    if(a->native_dialog==d)a->native_dialog=NULL;
    g_object_unref(d);
}
static gboolean popover_open(GtkWidget *w){
    if(GTK_IS_POPOVER(w)&&gtk_widget_get_mapped(w))return TRUE;
    for(GtkWidget *c=gtk_widget_get_first_child(w);c;c=gtk_widget_get_next_sibling(c))
        if(popover_open(c))return TRUE;
    return FALSE;
}
static gboolean close_request(GtkWindow *w,App *a){(void)w;save_settings(a);if(a->native_dialog){GtkNativeDialog *d=a->native_dialog;g_signal_handlers_disconnect_by_data(d,a);gtk_native_dialog_hide(d);native_finished(a,d);}if(!a->busy&&!a->hdf)return FALSE;a->closing=TRUE;if(a->busy)cancel_work(NULL,a);else start_hdf_close(a);return TRUE;}
static void scan(GtkButton *b,App *a) {
    (void)b;if(!a->catalogue.len||!a->destination){message(a,GTK_MESSAGE_INFO,"Choose a catalogue and destination","Import a local DAT or ZIP and select the collection folder first.");return;}
    start(a,a->destination,TRUE);
}
static void folder_changed(GFileMonitor *m,GFile *f,GFile *other,GFileMonitorEvent event,App *a){
    (void)m;(void)f;(void)other;(void)event;a->dirty=TRUE;
}
static void watch_folder(App *a){
    if(a->monitor){g_file_monitor_cancel(a->monitor);g_clear_object(&a->monitor);}
    if(!a->destination)return;
    GFile *f=g_file_new_for_path(a->destination);
    a->monitor=g_file_monitor_directory(f,G_FILE_MONITOR_NONE,NULL,NULL);g_object_unref(f);
    if(a->monitor)g_signal_connect(a->monitor,"changed",G_CALLBACK(folder_changed),a);
}
static gboolean periodic_check(gpointer data){
    App *a=data;if((a->embedded&&!gtk_widget_get_mapped(a->embedded_root))||a->prefs.manual_checks||a->busy||a->closing||a->native_dialog||!a->destination||!a->catalogue.len||popover_open(GTK_WIDGET(a->window)))return G_SOURCE_CONTINUE;
    if(a->hdf&&!hdf_session_check(a->hdf)){if(a->scanned){a->scanned=FALSE;a->cached=a->catalogue.scan_root!=NULL;rebuild(a);}gtk_label_set_text(GTK_LABEL(a->status),"HDF mount lost — close and reopen the drive");return G_SOURCE_CONTINUE;}
    if(++a->reconcile_ticks<6&&!a->dirty)return G_SOURCE_CONTINUE;
    /* Never race a modal review or confirmation. */
    GListModel *windows=gtk_window_get_toplevels();
    for(guint i=0;i<g_list_model_get_n_items(windows);i++){
        GtkWindow *w=g_list_model_get_item(windows,i);gboolean modal=w!=a->window&&gtk_widget_get_visible(GTK_WIDGET(w));g_object_unref(w);
        if(modal)return G_SOURCE_CONTINUE;
    }
    a->reconcile_ticks=0;a->dirty=FALSE;start_mode(a,a->destination,TRUE,FALSE,TRUE,FALSE,TRUE);
    return G_SOURCE_CONTINUE;
}
static void start_hdf_task(App *a,Work *w,const char *status,gboolean cancellable){
    a->busy=TRUE;a->scanning=FALSE;a->transferring=FALSE;a->cancellable=g_cancellable_new();g_atomic_int_set(&a->progress_count,0);
    gtk_widget_set_sensitive(a->actions,FALSE);gtk_widget_set_visible(a->cancel,cancellable);gtk_widget_set_visible(a->progress,TRUE);
    gtk_label_set_text(GTK_LABEL(a->status),status);a->timer=g_timeout_add(100,tick,a);
    GTask *t=g_task_new(NULL,a->cancellable,finished,a);if(w->hdf_close)g_task_set_check_cancellable(t,FALSE);g_task_set_task_data(t,w,work_free);g_task_run_in_thread(t,worker);g_object_unref(t);
}
static void start_hdf(App *a,const char *path,gboolean create,unsigned mib,const char *part,const char *part_label){
    if(a->busy||a->hdf)return;
    if(access("/dev/fuse",R_OK|W_OK)!=0){message(a,GTK_MESSAGE_ERROR,"HDF support unavailable","Linux FUSE is unavailable. No image was changed.");return;}
    Work *w=g_new0(Work,1);w->app=a;w->hdf_open=TRUE;w->hdf_create=create;w->path=g_strdup(path);w->drive_mib=mib;w->partition=g_strdup(part);w->partition_label=g_strdup(part_label);
    start_hdf_task(a,w,create?"Creating sparse Amiga drive…":"Opening Amiga drive…",TRUE);
}
static void start_hdf_close(App *a){
    if(a->busy||!a->hdf)return;
    save_settings(a);
    if(a->monitor){g_file_monitor_cancel(a->monitor);g_clear_object(&a->monitor);}
    Work *w=g_new0(Work,1);w->app=a;w->hdf_close=TRUE;
    start_hdf_task(a,w,"Closing and checking HDF — please wait…",FALSE);
}
static void close_hdf(GtkButton *b,App *a){(void)b;start_hdf_close(a);}
static void destination_label(App *a){
    const char *path=collection_path(a);
    char *label=a->image_path?g_strdup_printf("%s%s%s%s",a->image_path,a->partition_label?" · ":"",a->partition_label?a->partition_label:"",a->hdf?" · HDF open":" · HDF closed"):g_strdup(path?path:"Choose a folder or HDF");
    gtk_label_set_text(GTK_LABEL(a->dest_label),label);gtk_widget_set_tooltip_text(a->dest_label,label);g_free(label);
    if(a->close_hdf_button)gtk_widget_set_visible(a->close_hdf_button,a->hdf!=NULL);
}
static void remember_folder(App *a,const char *folder){
    GPtrArray *v=g_ptr_array_new_with_free_func(g_free);g_ptr_array_add(v,g_strdup(folder));
    if(a->prefs.recent)for(size_t i=0;a->prefs.recent[i]&&v->len<20;i++)if(strcmp(a->prefs.recent[i],folder))g_ptr_array_add(v,g_strdup(a->prefs.recent[i]));
    g_ptr_array_add(v,NULL);g_strfreev(a->prefs.recent);a->prefs.recent=(char**)g_ptr_array_free(v,FALSE);
}
static gboolean dopen_managed_folder(const char *folder){
    if(!folder)return FALSE;
    const char *runtime=g_get_user_runtime_dir();
    g_autofree char *base=g_build_filename(runtime?runtime:g_get_user_cache_dir(),"dopen","pfs3-mounts",NULL);
    g_autofree char *physical=realpath(base,NULL),*target=realpath(folder,NULL);
    const char *prefix=physical?physical:base;
    const char *path=target?target:folder;
    gsize n=strlen(prefix);
    return g_str_has_prefix(path,prefix)&&(path[n]=='/'||path[n]=='\0');
}
static void switch_folder(App *a,const char *folder){
    if(a->embedded&&dopen_managed_folder(folder)){
        message(a,GTK_MESSAGE_WARNING,"Choose the HDF image itself","Eject the drive in Files, then select the HDF as the WHDGet destination. The destination must remain identity-checked during transfers.");
        return;
    }
    if(a->busy||a->hdf||!folder||folder[0]!='/'||!strcmp(folder,"/"))return;
    if(a->destination&&!strcmp(a->destination,folder))return;
    if(!g_getenv("WHDGET_GUI_TEST"))state_save_choices(collection_key(a),&a->catalogue,&a->prefs.hardware,a->pins,a->favorites,a->ignored);
    g_clear_pointer(&a->image_path,g_free);g_clear_pointer(&a->partition_key,g_free);g_clear_pointer(&a->partition_label,g_free);g_free(a->destination);a->destination=g_strdup(folder);a->scanned=a->cached=FALSE;
    core_forget_inventory(&a->catalogue);
    state_load_choices(folder,&a->prefs.hardware,a->pins,a->favorites,a->ignored);neutral_preferences(a);remember_folder(a,folder);
    destination_label(a);rebuild(a);save_settings(a);watch_folder(a);
    start_mode(a,folder,FALSE,FALSE,FALSE,TRUE,TRUE);
}
static void hdf_path_response(GtkNativeDialog *,int,App *);
static void select_hdf(App *a,gboolean create){
    GtkFileChooserNative *d=gtk_file_chooser_native_new(create?"Name new HDF":"Open existing HDF",a->window,
        create?GTK_FILE_CHOOSER_ACTION_SAVE:GTK_FILE_CHOOSER_ACTION_OPEN,create?"Continue":"Open","Cancel");
    if(create)gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d),"WHDLoad.hdf");
    else {GtkFileFilter *f=gtk_file_filter_new();gtk_file_filter_set_name(f,"Amiga hard drive images");gtk_file_filter_add_pattern(f,"*.[hH][dD][fF]");gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d),f);g_object_unref(f);}
    g_object_set_data(G_OBJECT(d),"new-hdf",GINT_TO_POINTER(create));show_native(a,d,G_CALLBACK(hdf_path_response));
}
/* Inspect before opening and make the selected device/volume explicit.
 * No default choice for multi-partition images. The backend revalidates on open. */
static GtkWidget *partition_options(App *a,const char *path,const char *preferred){
    g_autofree char *script=drive_script(),*out=NULL,*err=NULL;
    g_autoptr(GError) error=NULL;
    if(!script)return NULL;
    g_autoptr(GSubprocess) p=g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_PIPE,&error,
        "/usr/bin/python3",script,path,"--list-partitions",NULL);
    if(!p||!g_subprocess_communicate_utf8(p,NULL,NULL,&out,&err,&error)||!g_subprocess_get_successful(p)){
        message(a,GTK_MESSAGE_ERROR,"Cannot inspect Amiga drive",
            error?error->message:(err&&*err?err:"Eject the drive in Files or close it in Games & demos, then try again."));
        return NULL;
    }
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    GtkCheckButton *first=NULL;unsigned count=0;
    g_auto(GStrv) lines=g_strsplit(out,"\n",-1);
    for(unsigned i=0;lines[i]&&*lines[i];i++){
        char *tab=strchr(lines[i],'\t');if(!tab)continue;*tab='\0';
        GtkWidget *b=gtk_check_button_new_with_label(tab+1);
        if(first)gtk_check_button_set_group(GTK_CHECK_BUTTON(b),first);else first=GTK_CHECK_BUTTON(b);
        g_object_set_data_full(G_OBJECT(b),"partition",g_strdup(lines[i]),g_free);
        gtk_box_append(GTK_BOX(box),b);count++;
        if(preferred&&!strcmp(preferred,lines[i]))gtk_check_button_set_active(GTK_CHECK_BUTTON(b),TRUE);
    }
    if(!count){g_object_ref_sink(box);g_object_unref(box);message(a,GTK_MESSAGE_ERROR,"No supported PFS volume","Choose a supported Amiga HDF.");return NULL;}
    if(count==1)gtk_check_button_set_active(first,TRUE);
    return box;
}
static GtkCheckButton *selected_partition(GtkWidget *box){
    if(!box)return NULL;
    for(GtkWidget *b=gtk_widget_get_first_child(box);b;b=gtk_widget_get_next_sibling(b))
        if(gtk_check_button_get_active(GTK_CHECK_BUTTON(b)))return GTK_CHECK_BUTTON(b);
    return NULL;
}
static void set_capacity(GtkButton *button,GtkSpinButton *spin){
    gtk_spin_button_set_value(spin,GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button),"capacity-mib")));
}
static GtkWidget *capacity_presets(GtkSpinButton *spin){
    GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    for(unsigned gib=4;gib<=64;gib*=2){
        g_autofree char *title=g_strdup_printf("%u GiB",gib);
        GtkWidget *b=gtk_button_new_with_label(title);
        g_object_set_data(G_OBJECT(b),"capacity-mib",GUINT_TO_POINTER(gib*1024-1));
        g_signal_connect(b,"clicked",G_CALLBACK(set_capacity),spin);
        gtk_box_append(GTK_BOX(row),b);
    }
    return row;
}
static void hdf_confirm(GtkDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_APPLY){
        const char *path=g_object_get_data(G_OBJECT(d),"image-path");
        GtkWidget *spin=g_object_get_data(G_OBJECT(d),"capacity");
        gboolean create=spin!=NULL;
        if(!create&&!gtk_check_button_get_active(g_object_get_data(G_OBJECT(d),"confirm-closed"))){message(a,GTK_MESSAGE_INFO,"Close other users of this image","Close the emulator and other mounts before opening this HDF.");return;}
        GtkCheckButton *part=create?NULL:selected_partition(g_object_get_data(G_OBJECT(d),"partitions"));
        if(!create&&!part){message(a,GTK_MESSAGE_INFO,"Choose a partition","Select the device and volume to use for games and demos.");return;}
        start_hdf(a,path,create,create?(unsigned)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin)):0,
            create?"1":g_object_get_data(G_OBJECT(part),"partition"),create?"WHDLoad":gtk_check_button_get_label(part));
    }
    gtk_window_destroy(GTK_WINDOW(d));
}
static unsigned recommended_mib(App *a){
    if(!a->catalogue.len)return 32768;
    bool *eligible=g_new0(bool,a->catalogue.len),*keep=g_new0(bool,a->catalogue.len);
    for(size_t i=0;i<a->catalogue.len;i++)eligible[i]=in_scope(a,&a->catalogue.records[i]);
    if(a->prefs.best_version){bool *pins=pin_mask(a);best_select_profile(a->catalogue.records,a->catalogue.len,eligible,keep,&a->prefs.hardware,pins);g_free(pins);}
    else memcpy(keep,eligible,a->catalogue.len*sizeof(bool));
    uint64_t total=0;for(size_t i=0;i<a->catalogue.len;i++)if(keep[i]){
        if(UINT64_MAX-total<a->catalogue.records[i].size){total=UINT64_MAX;break;}total+=a->catalogue.records[i].size;
    }g_free(keep);g_free(eligible);
    double needed=(double)total/(1024.0*1024.0)*1.30+64;
    unsigned mib=512;while(mib<needed&&mib<32768)mib*=2;
    if(mib<needed)mib=65535;return mib;
}
static void confirm_hdf_selected(App *a,const char *path,gboolean create,const char *preferred){
    GtkWidget *parts=create?NULL:partition_options(a,path,preferred);
    if(!create&&!parts)return;
    GtkWidget *d=gtk_dialog_new_with_buttons(create?"Create Amiga HDF":"Open Amiga HDF",a->window,GTK_DIALOG_MODAL,"Cancel",GTK_RESPONSE_CANCEL,create?"Create and open":"Open HDF",GTK_RESPONSE_APPLY,NULL);
    GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(d));margins(box,16);gtk_box_set_spacing(GTK_BOX(box),8);
    GtkWidget *name=label(path);gtk_label_set_wrap(GTK_LABEL(name),TRUE);gtk_label_set_wrap_mode(GTK_LABEL(name),PANGO_WRAP_WORD_CHAR);gtk_label_set_max_width_chars(GTK_LABEL(name),65);gtk_box_append(GTK_BOX(box),name);
    g_object_set_data_full(G_OBJECT(d),"image-path",g_strdup(path),g_free);
    GtkWidget *hint=label(create?"Create an empty sparse Amiga data drive. Download straight to it after selecting your games. It occupies only the space used by files and filesystem metadata.":"Keep a backup of important images. Close any emulator or other mount using this HDF before opening it here.");
    gtk_label_set_wrap(GTK_LABEL(hint),TRUE);gtk_label_set_max_width_chars(GTK_LABEL(hint),60);gtk_box_append(GTK_BOX(box),hint);
    if(create){
        GtkWidget *advanced=gtk_expander_new("Advanced: drive capacity");GtkWidget *row=gtk_box_new(GTK_ORIENTATION_VERTICAL,6);
        GtkWidget *limit=label("Virtual partition capacity (MiB). Sparse files grow on the Linux disk up to this limit. Use at most 4095 MiB if your original hardware requires a 4 GiB limit.");
        gtk_label_set_wrap(GTK_LABEL(limit),TRUE);gtk_label_set_max_width_chars(GTK_LABEL(limit),60);gtk_box_append(GTK_BOX(row),limit);
        GtkWidget *spin=gtk_spin_button_new_with_range(8,65535,1);gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin),recommended_mib(a));gtk_box_append(GTK_BOX(row),spin);gtk_box_append(GTK_BOX(row),capacity_presets(GTK_SPIN_BUTTON(spin)));gtk_expander_set_child(GTK_EXPANDER(advanced),row);gtk_box_append(GTK_BOX(box),advanced);
        g_object_set_data(G_OBJECT(d),"capacity",spin);
    }else{
        gtk_box_append(GTK_BOX(box),label("Choose the partition to use for games and demos"));
        gtk_box_append(GTK_BOX(box),parts);g_object_set_data(G_OBJECT(d),"partitions",parts);
        GtkWidget *check=gtk_check_button_new_with_label("I have closed other mounts and emulators");gtk_box_append(GTK_BOX(box),check);g_object_set_data(G_OBJECT(d),"confirm-closed",check);
    }
    g_signal_connect(d,"response",G_CALLBACK(hdf_confirm),a);gtk_window_present(GTK_WINDOW(d));
}
static void confirm_hdf(App *a,const char *path,gboolean create){confirm_hdf_selected(a,path,create,NULL);}
static void hdf_path_response(GtkNativeDialog *d,int response,App *a){
    gboolean create=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(d),"new-hdf"));
    if(response==GTK_RESPONSE_ACCEPT&&!a->busy){
        GFile *f=gtk_file_chooser_get_file(GTK_FILE_CHOOSER(d));char *path=f?g_file_get_path(f):NULL;
        if(path)confirm_hdf(a,path,create);else message(a,GTK_MESSAGE_ERROR,"Choose a local HDF file","A normal Linux file path is required.");
        g_free(path);g_clear_object(&f);
    }native_finished(a,d);
}
static void choose(App *,gboolean);
static void recent_open(GtkButton *b,App *a){
    char *path=g_strdup(g_object_get_data(G_OBJECT(b),"path"));GtkWidget *dialog=gtk_widget_get_ancestor(GTK_WIDGET(b),GTK_TYPE_DIALOG);
    if(dialog)gtk_window_destroy(GTK_WINDOW(dialog));
    if(g_file_test(path,G_FILE_TEST_IS_DIR))switch_folder(a,path);
    else if(g_file_test(path,G_FILE_TEST_IS_REGULAR))confirm_hdf(a,path,FALSE);
    else message(a,GTK_MESSAGE_ERROR,"Destination unavailable","The previous folder or HDF cannot be found. It may be on a disconnected drive.");
    g_free(path);
}
static void destination_response(GtkDialog *d,int response,App *a){
    gtk_window_destroy(GTK_WINDOW(d));if(response==GTK_RESPONSE_APPLY)choose(a,TRUE);
    else if(response==GTK_RESPONSE_ACCEPT)select_hdf(a,FALSE);
    else if(response==GTK_RESPONSE_YES)select_hdf(a,TRUE);
}
static void destination(GtkButton *b,App *a){
    (void)b;if(a->busy||a->native_dialog)return;
    if(a->hdf){message(a,GTK_MESSAGE_INFO,"Close HDF before changing destination","Use Close HDF to safely finish and detach the image, then choose another destination.");return;}
    GtkWidget *d=gtk_dialog_new_with_buttons("Choose collection destination",a->window,GTK_DIALOG_MODAL,"Cancel",GTK_RESPONSE_CANCEL,
        "Linux folder…",GTK_RESPONSE_APPLY,"Open HDF…",GTK_RESPONSE_ACCEPT,"Create HDF…",GTK_RESPONSE_YES,NULL);
    gtk_window_set_default_size(GTK_WINDOW(d),550,260);
    GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(d));margins(box,14);gtk_box_set_spacing(GTK_BOX(box),6);
    GtkWidget *hint=label("Choose where your games and demos will be stored. Download will save directly to this destination.");gtk_label_set_wrap(GTK_LABEL(hint),TRUE);gtk_label_set_max_width_chars(GTK_LABEL(hint),65);gtk_box_append(GTK_BOX(box),hint);
    if(a->image_path){GtkWidget *reopen=button("Reopen current HDF",G_CALLBACK(recent_open),a);g_object_set_data_full(G_OBJECT(reopen),"path",g_strdup(a->image_path),g_free);gtk_box_append(GTK_BOX(box),reopen);}
    GtkWidget *recent=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);unsigned count=0;
    for(size_t i=0;a->prefs.recent&&a->prefs.recent[i];i++){
        const char *path=a->prefs.recent[i];if(!g_strcmp0(path,collection_path(a)))continue;
        GtkWidget *item=button(path,G_CALLBACK(recent_open),a);GtkWidget *l=gtk_button_get_child(GTK_BUTTON(item));if(GTK_IS_LABEL(l)){gtk_label_set_ellipsize(GTK_LABEL(l),PANGO_ELLIPSIZE_MIDDLE);gtk_label_set_xalign(GTK_LABEL(l),0);}
        g_object_set_data_full(G_OBJECT(item),"path",g_strdup(path),g_free);gtk_box_append(GTK_BOX(recent),item);count++;
    }
    if(count){gtk_box_append(GTK_BOX(box),label("Previous destinations"));GtkWidget *scroll=gtk_scrolled_window_new();gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll),100);gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),recent);gtk_box_append(GTK_BOX(box),scroll);}else{g_object_ref_sink(recent);g_object_unref(recent);}
    g_signal_connect(d,"response",G_CALLBACK(destination_response),a);gtk_window_present(GTK_WINDOW(d));
}
static void full_verify(GtkButton *b,App *a){scan(b,a);}
static void quick_check(GtkButton *b,App *a){(void)b;if(!a->destination||!a->catalogue.len){scan(NULL,a);return;}start_mode(a,a->destination,TRUE,FALSE,TRUE,FALSE,FALSE);}
static void choose_response(GtkNativeDialog *d,int response,App *a) {
    if(response==GTK_RESPONSE_ACCEPT&&a->busy)message(a,GTK_MESSAGE_WARNING,"Collection is being checked","Wait for the current operation to finish, then try again.");
    else if(response==GTK_RESPONSE_ACCEPT){
        GFile *f=gtk_file_chooser_get_file(GTK_FILE_CHOOSER(d));char *path=f?g_file_get_path(f):NULL;
        if(!path)message(a,GTK_MESSAGE_ERROR,"Local folder or file required","Choose an ordinary Linux filesystem path.");
        else if(gtk_file_chooser_get_action(GTK_FILE_CHOOSER(d))==GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER){
            if(!strcmp(path,"/"))message(a,GTK_MESSAGE_ERROR,"Choose a collection folder","The filesystem root is not an appropriate collection.");
            else switch_folder(a,path);
        }else start(a,path,FALSE);
        g_free(path);g_clear_object(&f);
    }
    native_finished(a,d);
}
static void choose(App *a,gboolean folder) {
    if(a->busy||a->native_dialog)return;
    GtkFileChooserNative *d=gtk_file_chooser_native_new(folder?"Choose collection folder":"Import DAT / ZIP",a->window,
        folder?GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER:GTK_FILE_CHOOSER_ACTION_OPEN,"Choose","Cancel");
    if(!folder){GtkFileFilter *f=gtk_file_filter_new();gtk_file_filter_set_name(f,"DAT, XML or ZIP");gtk_file_filter_add_pattern(f,"*.[dD][aA][tT]");gtk_file_filter_add_pattern(f,"*.[xX][mM][lL]");gtk_file_filter_add_pattern(f,"*.[zZ][iI][pP]");gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d),f);g_object_unref(f);}
    show_native(a,d,G_CALLBACK(choose_response));
}
static void import_category_response(GtkDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_APPLY){GtkDropDown *drop=g_object_get_data(G_OBJECT(d),"category");gtk_drop_down_set_selected(GTK_DROP_DOWN(a->category),gtk_drop_down_get_selected(drop));}
    gtk_window_destroy(GTK_WINDOW(d));if(response==GTK_RESPONSE_APPLY)choose(a,FALSE);
}
static void import(GtkButton *b,App *a){
    (void)b;if(a->busy)return;
    GtkWidget *d=gtk_dialog_new_with_buttons("Import local catalogue",a->window,GTK_DIALOG_MODAL,"Cancel",GTK_RESPONSE_CANCEL,"Choose DAT / XML / ZIP…",GTK_RESPONSE_APPLY,NULL);
    GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(d));margins(box,14);gtk_box_set_spacing(GTK_BOX(box),8);
    GtkWidget *hint=label("Choose the category described by this catalogue file. Only metadata is imported, not games; other categories and installed files are retained.");
    gtk_label_set_wrap(GTK_LABEL(hint),TRUE);gtk_label_set_max_width_chars(GTK_LABEL(hint),55);gtk_box_append(GTK_BOX(box),hint);
    GtkWidget *drop=gtk_drop_down_new_from_strings(kinds);gtk_drop_down_set_selected(GTK_DROP_DOWN(drop),gtk_drop_down_get_selected(GTK_DROP_DOWN(a->category)));gtk_box_append(GTK_BOX(box),drop);
    g_object_set_data(G_OBJECT(d),"category",drop);g_signal_connect(d,"response",G_CALLBACK(import_category_response),a);gtk_window_present(GTK_WINDOW(d));
}
static GtkWidget *text_dialog(App *a,const char *title,const char *content,gboolean edit) {
    GtkWidget *d=gtk_dialog_new_with_buttons(title,a->window,GTK_DIALOG_MODAL,"Close",GTK_RESPONSE_CLOSE,NULL);
    gtk_window_set_default_size(GTK_WINDOW(d),700,480);
    GtkWidget *scroll=gtk_scrolled_window_new();gtk_widget_set_vexpand(scroll,TRUE);margins(scroll,12);
    GtkWidget *view=gtk_text_view_new();gtk_text_view_set_editable(GTK_TEXT_VIEW(view),edit);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view),TRUE);gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)),content,-1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),view);gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(d))),scroll);
    g_object_set_data(G_OBJECT(d),"view",view);return d;
}
static gboolean make_plan(App *a,PathPlan *plan) {
    char err[256];a->prefs.layout.mode=gtk_drop_down_get_selected(GTK_DROP_DOWN(a->layout));
    if(layout_build(plan,&a->catalogue,&a->prefs.layout,err,sizeof err)<0){message(a,GTK_MESSAGE_ERROR,"Layout error",err);return FALSE;}
    return TRUE;
}
static void preview_response(GtkDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_APPLY){
        Work *w=g_object_steal_data(G_OBJECT(d),"transfer");
        if(w)start_transfer(a,w);

    }
    gtk_window_destroy(GTK_WINDOW(d));
}
static void preview(GtkButton *b,App *a) {
    gboolean optimise=b&&GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b),"optimise"));
    if(a->busy)return;
    if(!a->destination){destination(NULL,a);return;}
    if(!a->catalogue.len){message(a,GTK_MESSAGE_INFO,"Update catalogue first","Load the list of available titles using Update catalogue, or import a local DAT file.");return;}
    if(!a->scanned){message(a,GTK_MESSAGE_INFO,"Check collection first","Check the destination to find which archives are missing.");return;}
    PathPlan plan={0};if(!make_plan(a,&plan))return;
    Work *work=g_new0(Work,1);work->app=a;work->transfer=TRUE;work->path=g_strdup(a->destination);work->plan=plan;work->optimise=FALSE;work->repair=!optimise&&a->issue==MG_REPAIR;work->indices=g_array_new(FALSE,FALSE,sizeof(size_t));
    gboolean sources=TRUE;
    GString *s=g_string_new("");g_string_append_printf(s,"Destination: %s%s%s\n\n",collection_path(a),a->partition_label?" · ":"",a->partition_label?a->partition_label:"");
    guint count=0;uint64_t total=0;gboolean overflow=FALSE;
    GListModel *model=optimise?G_LIST_MODEL(a->rows):G_LIST_MODEL(a->sorted);
    for(guint i=0;i<g_list_model_get_n_items(model);i++){
        GObject *o=g_list_model_get_item(model,i);Row *r=row_data(o);
        if(optimise&&!(a->issue_flags[r->index]&(MG_BIT(MG_MISSING)))){g_object_unref(o);continue;}
        if(r->record.status!=VALID&&r->record.status!=DUPLICATE&&r->record.status!=UNREADABLE){
            const char *repair=work->repair?repair_path(&a->catalogue,r->index,a->destination):NULL;
            if((work->repair||a->issue==MG_BETTER||a->issue==MG_UPDATES||optimise)&&r->record.status!=MISSING&&!repair){g_object_unref(o);continue;}
            g_string_append_printf(s,"%s\t%s%s\n",repair?repair:plan.paths[r->index],row_status(r),repair?" · preserve old file as .damaged":"");count++;
            size_t ix=r->index;g_array_append_val(work->indices,ix);
            char *url=remote_record_url(a->prefs.archives[r->record.category],&r->record,a->prefs.nested[r->record.category]);
            if(!url)sources=FALSE;
            free(url);
            if(UINT64_MAX-total<r->record.size)overflow=TRUE;else total+=r->record.size;
        }g_object_unref(o);
    }
    g_string_append_printf(s,"\n%u archives · ",count);
    if(overflow)g_string_append(s,"total exceeds 64-bit size");else{char *size=g_format_size(total);g_string_append(s,size);g_free(size);}
    g_string_append(s,work->repair?"\nOnly verified downloads will be published. Valid files are never replaced.\n":"\nOnly verified downloads will be published. Existing files are never replaced.\n");
    if(work->repair)g_string_append(s,"\nRepair uses a verified new archive and atomic exchange. The old file remains as a hidden .damaged backup in its original folder. If the filesystem cannot exchange files safely, the original is retained. Unreadable or ambiguous files need manual review.\n");
    if(optimise){
        g_string_append_printf(s,"\nOptional upgrades, damaged files (%zu) and redundant editions are reviewed separately.\n",a->management.issues[MG_REPAIR]);
        for(unsigned c=0;c<5;c++)if(!(a->excluded&(UINT64_C(1)<<c))&&!(a->catalogue.loaded_mask&(1u<<c)))g_string_append_printf(s,"%s: catalogue not loaded; this preview cannot assess it.\n",category_display[c]);
    }
    if(!sources)g_string_append(s,"Check archive base URLs and DAT folder names for all listed categories before downloading.");
    GtkWidget *d=text_dialog(a,optimise?"Download missing archives":"Folder layout preview",s->str,FALSE);g_string_free(s,TRUE);
    if(count&&sources&&!overflow){
        gtk_dialog_add_button(GTK_DIALOG(d),work->repair?"Download / repair listed files":"Download listed archives",GTK_RESPONSE_APPLY);
        g_object_set_data_full(G_OBJECT(d),"transfer",work,work_free);
    }else{
        work_free(work);

    }
    g_signal_connect(d,"response",G_CALLBACK(preview_response),a);gtk_window_present(GTK_WINDOW(d));
}
static void layout_preview(GtkButton *b,App *a){
    (void)b;if(a->busy)return;PathPlan plan={0};if(!make_plan(a,&plan))return;
    GString *s=g_string_new("Planned archive locations (existing files are not moved):\n\n");
    for(guint i=0;i<g_list_model_get_n_items(G_LIST_MODEL(a->sorted));i++){
        GObject *o=g_list_model_get_item(G_LIST_MODEL(a->sorted),i);Row *r=row_data(o);g_string_append_printf(s,"%s\n",plan.paths[r->index]);g_object_unref(o);
    }
    GtkWidget *d=text_dialog(a,"Folder layout preview",s->str,FALSE);g_string_free(s,TRUE);layout_clear(&plan);g_signal_connect(d,"response",G_CALLBACK(close_dialog),NULL);gtk_window_present(GTK_WINDOW(d));
}
static gboolean independent_folder(const char *source,const char *target){
    char *a=realpath(source,NULL),*b=realpath(target,NULL);gboolean ok=FALSE;
    if(a&&b&&strcmp(b,"/")){
        size_t n=strlen(a),m=strlen(b);
        ok=strcmp(a,b)&&!(m>n&&!strncmp(a,b,n)&&b[n]=='/')&&!(n>m&&!strncmp(a,b,m)&&a[m]=='/');
    }
    free(a);free(b);return ok;
}
static void copy_chooser_response(GtkNativeDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_ACCEPT&&a->busy)message(a,GTK_MESSAGE_WARNING,"Collection is being checked","Wait for the current operation to finish, then try again.");
    else if(response==GTK_RESPONSE_ACCEPT){
        GFile *f=gtk_file_chooser_get_file(GTK_FILE_CHOOSER(d));char *folder=f?g_file_get_path(f):NULL;
        if(!folder||!independent_folder(a->destination,folder)){
            message(a,GTK_MESSAGE_ERROR,"Choose a separate output folder","The output must be outside the source collection and not its parent.");goto done;
        }
        PathPlan plan={0};if(!make_plan(a,&plan))goto done;
        Work *w=g_new0(Work,1);w->app=a;w->transfer=TRUE;w->copy=TRUE;w->path=g_strdup(folder);w->plan=plan;w->indices=g_array_new(FALSE,FALSE,sizeof(size_t));
        GString *text=g_string_new("");g_string_append_printf(text,"Copy to: %s\n\n",folder);
        uint64_t total=0;gboolean overflow=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(G_LIST_MODEL(a->sorted));i++){
            GObject *o=g_list_model_get_item(G_LIST_MODEL(a->sorted),i);Row *r=row_data(o);
            if(r->record.status==VALID){
                size_t index=r->index;g_array_append_val(w->indices,index);
                g_string_append_printf(text,"%s\n",plan.paths[index]);
                if(UINT64_MAX-total<r->record.size)overflow=TRUE;else total+=r->record.size;
            }g_object_unref(o);
        }
        char *size=overflow?g_strdup("Size overflow"):g_format_size(total);
        g_string_append_printf(text,"\n%u verified archives · %s\nOriginals and existing destination files are preserved.",w->indices->len,size);g_free(size);
        GtkWidget *dialog=text_dialog(a,"Make Folder — copy preview",text->str,FALSE);g_string_free(text,TRUE);
        if(w->indices->len&&!overflow){gtk_dialog_add_button(GTK_DIALOG(dialog),"Copy verified files",GTK_RESPONSE_APPLY);g_object_set_data_full(G_OBJECT(dialog),"transfer",w,work_free);}
        else work_free(w);
        g_signal_connect(dialog,"response",G_CALLBACK(preview_response),a);gtk_window_present(GTK_WINDOW(dialog));
done:   g_free(folder);g_clear_object(&f);
    }native_finished(a,d);
}
static void drive_hardware_changed(GtkCheckButton *check,GtkSpinButton *size){
    gtk_spin_button_set_range(size,8,gtk_check_button_get_active(check)?4095:65535);
}
static void drive_preview_response(GtkDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_APPLY&&a->busy){message(a,GTK_MESSAGE_INFO,"Collection is busy","Wait for the current operation to finish.");return;}
    if(response==GTK_RESPONSE_APPLY){
        Work *w=g_object_get_data(G_OBJECT(d),"transfer");
        if(w->drive_existing){
            GtkCheckButton *part=selected_partition(g_object_get_data(G_OBJECT(d),"partitions"));
            if(!part){message(a,GTK_MESSAGE_INFO,"Choose a partition","Select the destination volume explicitly.");return;}
            g_free(w->partition);w->partition=g_strdup(g_object_get_data(G_OBJECT(part),"partition"));
            GtkCheckButton *confirm=g_object_get_data(G_OBJECT(d),"confirm-backup");
            if(!gtk_check_button_get_active(confirm)){message(a,GTK_MESSAGE_WARNING,"Confirm the backup","Close all emulators and other mounts. Keep a separate backup of the image before modifying it.");return;}
        }else{
            GtkSpinButton *size=g_object_get_data(G_OBJECT(d),"drive-size");
            GtkEditable *volume=g_object_get_data(G_OBJECT(d),"drive-volume");
            w->drive_mib=(unsigned)gtk_spin_button_get_value_as_int(size);
            g_free(w->drive_volume);w->drive_volume=g_strdup(gtk_editable_get_text(volume));
            w->drive_hardware=gtk_check_button_get_active(g_object_get_data(G_OBJECT(d),"drive-hardware"));
            guint64 *required=g_object_get_data(G_OBJECT(d),"drive-required");
            if(required&&(guint64)w->drive_mib*1024*1024<*required){message(a,GTK_MESSAGE_WARNING,"Capacity too small","Increase the capacity to allow the selected verified archives and safety reserve, or export a smaller selection.");return;}
        }
        w=g_object_steal_data(G_OBJECT(d),"transfer");start_transfer(a,w);
    }gtk_window_destroy(GTK_WINDOW(d));
}
static void drive_chooser_response(GtkNativeDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_ACCEPT&&a->busy)message(a,GTK_MESSAGE_WARNING,"Collection is being checked","Wait for the current operation to finish, then try again.");
    else if(response==GTK_RESPONSE_ACCEPT){
        GFile *f=gtk_file_chooser_get_file(GTK_FILE_CHOOSER(d));char *path=f?g_file_get_path(f):NULL;
        gboolean existing=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(d),"existing"));
        if(!path){message(a,GTK_MESSAGE_ERROR,"Local image required","Choose a Linux filesystem path.");goto done;}
        if(!a->scanned||!a->destination){message(a,GTK_MESSAGE_WARNING,"Check collection first","The collection must be checked before exporting a drive.");goto done;}
        PathPlan plan={0};if(!make_plan(a,&plan))goto done;
        Work *w=g_new0(Work,1);w->app=a;w->transfer=TRUE;w->copy=TRUE;w->drive=TRUE;w->drive_existing=existing;w->path=g_strdup(path);w->drive_volume=g_strdup("WHDLoad");w->plan=plan;w->indices=g_array_new(FALSE,FALSE,sizeof(size_t));
        GString *text=g_string_new("");g_string_append_printf(text,"%s: %s\nScope: %s\n\nArchive storage only; host collection remains authoritative.\nExisting files are never overwritten or deleted. Conflicts require manual review.\n\n",existing?"Update":"Create",path,gtk_label_get_text(GTK_LABEL(a->profile_label)));
        uint64_t total=0;gboolean overflow=FALSE;unsigned missing=0,invalid=0;
        for(guint i=0;i<g_list_model_get_n_items(G_LIST_MODEL(a->sorted));i++){
            GObject *o=g_list_model_get_item(G_LIST_MODEL(a->sorted),i);Row *r=row_data(o);
            if(r->record.status==VALID&&r->record.matches==1){size_t index=r->index;g_array_append_val(w->indices,index);
                g_string_append_printf(text,"%s\n",plan.paths[index]);if(UINT64_MAX-total<r->record.size)overflow=TRUE;else total+=r->record.size;
            }else if(r->record.status==MISSING)missing++;else invalid++;
            g_object_unref(o);
        }
        char *bytes=g_format_size(total);
        uint64_t reserve=MAX(UINT64_C(16)*1024*1024,total/10),required=UINT64_MAX-total<reserve?UINT64_MAX:total+reserve;
        char *estimated=g_format_size(required);
        char *summary=g_strdup_printf("%u verified archives · %s\nExcluded in current view: %u missing, %u damaged/ambiguous/unreadable.\n%zu unknown local files are not exported; hidden records are outside this export.\nEstimated full-export payload + safety reserve: %s. Sparse host allocation grows with data.\nExisting valid targets are skipped after preflight.\n\n",w->indices->len,bytes,missing,invalid,a->catalogue.unknown_len,estimated);g_string_prepend(text,summary);g_free(summary);
        g_free(bytes);g_free(estimated);
        struct statvfs hostfs;char *parent=g_path_get_dirname(path);
        if(!statvfs(parent,&hostfs)){char *free_space=g_format_size((guint64)hostfs.f_bavail*hostfs.f_frsize);g_string_append_printf(text,"\nHost filesystem currently free: %s (rechecked during export).",free_space);g_free(free_space);}g_free(parent);
        GtkWidget *dialog=text_dialog(a,"Amiga drive — export preview",text->str,FALSE);g_string_free(text,TRUE);
        if(w->indices->len&&!overflow){
            GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
            if(existing){
                GtkWidget *parts=partition_options(a,path,NULL);
                if(!parts){gtk_window_destroy(GTK_WINDOW(dialog));work_free(w);goto done;}
                gtk_box_append(GTK_BOX(box),parts);g_object_set_data(G_OBJECT(dialog),"partitions",parts);
                GtkWidget *check=gtk_check_button_new_with_label("I have a backup and have closed all mounts and emulators using this image.");
                gtk_box_append(GTK_BOX(box),check);g_object_set_data(G_OBJECT(dialog),"confirm-backup",check);
            }else{
                GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);gtk_box_append(GTK_BOX(box),row);
                GtkWidget *volume=gtk_entry_new();gtk_editable_set_text(GTK_EDITABLE(volume),"WHDLoad");gtk_box_append(GTK_BOX(row),label("Volume name"));gtk_box_append(GTK_BOX(row),volume);g_object_set_data(G_OBJECT(dialog),"drive-volume",volume);
                GtkWidget *size=gtk_spin_button_new_with_range(8,65535,1);double suggested=(double)total/(1024.0*1024.0)*1.25+64;gtk_spin_button_set_value(GTK_SPIN_BUTTON(size),suggested>65535?65535:suggested);gtk_box_append(GTK_BOX(row),label("Partition MiB (+1 MiB RDB)"));gtk_box_append(GTK_BOX(row),size);g_object_set_data(G_OBJECT(dialog),"drive-size",size);gtk_box_append(GTK_BOX(box),capacity_presets(GTK_SPIN_BUTTON(size)));
                GtkWidget *hardware=gtk_check_button_new_with_label("Real Amiga profile (4 GiB maximum; otherwise 64 GiB emulator profile)");
                gtk_box_append(GTK_BOX(box),hardware);g_object_set_data(G_OBJECT(dialog),"drive-hardware",hardware);g_signal_connect(hardware,"toggled",G_CALLBACK(drive_hardware_changed),size);
                guint64 *need=g_new(guint64,1);*need=required;g_object_set_data_full(G_OBJECT(dialog),"drive-required",need,g_free);
            }
            gtk_dialog_add_button(GTK_DIALOG(dialog),existing?"Update verified archives":"Create verified drive",GTK_RESPONSE_APPLY);g_object_set_data_full(G_OBJECT(dialog),"transfer",w,work_free);
        }else{gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))),label("No uniquely verified archives in this view. Check the collection or change the filters before creating a drive."));work_free(w);}
        g_signal_connect(dialog,"response",G_CALLBACK(drive_preview_response),a);gtk_window_present(GTK_WINDOW(dialog));
done:   g_free(path);g_clear_object(&f);
    }native_finished(a,d);
}
static void drive_choice(GtkDialog *d,int response,App *a){
    gtk_window_destroy(GTK_WINDOW(d));if(response!=GTK_RESPONSE_APPLY&&response!=GTK_RESPONSE_ACCEPT)return;
    if(a->busy||a->native_dialog){message(a,GTK_MESSAGE_INFO,"Collection is busy","Wait for the current action to finish and try again.");return;}
    gboolean existing=response==GTK_RESPONSE_ACCEPT;
    GtkFileChooserNative *chooser=gtk_file_chooser_native_new(existing?"Select existing HDF":"Create new HDF",a->window,existing?GTK_FILE_CHOOSER_ACTION_OPEN:GTK_FILE_CHOOSER_ACTION_SAVE,"Continue","Cancel");
    if(!existing)gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(chooser),"WHDLoad.hdf");
    g_object_set_data(G_OBJECT(chooser),"existing",GINT_TO_POINTER(existing));
    show_native(a,chooser,G_CALLBACK(drive_chooser_response));
}
static void build_drive(GtkButton *b,App *a){
    (void)b;if(a->busy)return;
    if(!a->scanned||!a->destination){message(a,GTK_MESSAGE_INFO,"Check the host collection first","The drive builder copies only verified archives from your current visible collection.");return;}
    if(access("/dev/fuse",R_OK|W_OK)!=0){message(a,GTK_MESSAGE_WARNING,"FUSE unavailable","The Linux FUSE device is unavailable. No image was changed.");return;}
    GtkWidget *d=gtk_dialog_new_with_buttons("Build / update Amiga drive",a->window,GTK_DIALOG_MODAL,"Cancel",GTK_RESPONSE_CANCEL,"Create new HDF…",GTK_RESPONSE_APPLY,"Update existing HDF…",GTK_RESPONSE_ACCEPT,NULL);
    GtkWidget *l=label("Classic PFS1 · one non-bootable data partition · verified archive storage.\nNo ROMs, OS, extraction or automatic removal. Existing images must be backed up.");margins(l,12);gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(d))),l);
    g_signal_connect(d,"response",G_CALLBACK(drive_choice),a);gtk_window_present(GTK_WINDOW(d));
}
static void make_folder(GtkButton *b,App *a){
    (void)b;if(a->busy)return;
    if(!a->scanned||!a->destination){message(a,GTK_MESSAGE_INFO,"Scan source collection first","Make Folder copies only verified visible archives.");return;}
    GtkFileChooserNative *d=gtk_file_chooser_native_new("Choose separate output folder",a->window,GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,"Preview","Cancel");
    show_native(a,d,G_CALLBACK(copy_chooser_response));
}
static void cleanup_preview(GtkButton *b,App *a){
    (void)b;if(a->busy)return;
    if(!a->scanned){message(a,GTK_MESSAGE_INFO,"Scan the collection first","The cleanup report needs a current inventory.");return;}
    GString *s=g_string_new("Review only — all files remain untouched. Unknown archives may be custom or from another catalogue.\n\n");
    unsigned count=0;
    for(size_t i=0;i<a->catalogue.len;i++){
        Record *r=&a->catalogue.records[i];if(r->status==VALID||r->status==MISSING)continue;
        g_string_append_printf(s,"%s — %s%s%s\n",r->local_path?r->local_path:r->name,core_status(r->status),r->status==DUPLICATE?" (multiple copies; ":"",r->status==DUPLICATE?"review manually)":"");count++;
    }
    for(size_t i=0;i<a->catalogue.unknown_len;i++)g_string_append_printf(s,"%s — not in current catalogue; preserve\n",a->catalogue.unknown[i]);
    g_string_append_printf(s,"\n%u known issues, %zu unknown LHA/LZX archives. Nothing will be deleted.",count,a->catalogue.unknown_len);
    GtkWidget *d=text_dialog(a,"Collection cleanup preview",s->str,FALSE);g_string_free(s,TRUE);
    g_signal_connect(d,"response",G_CALLBACK(close_dialog),NULL);gtk_window_present(GTK_WINDOW(d));
}
typedef struct {
    App *app;
    GtkWidget *dialog,*summary;
    CleanupPair *pairs;
    GtkCheckButton **checks;
    size_t count;
} CleanupUI;
static void cleanup_ui_free(gpointer data){
    CleanupUI *u=data;g_free(u->pairs);g_free(u->checks);g_free(u);
}
static void cleanup_selection(GtkCheckButton *check,CleanupUI *u){
    (void)check;size_t n=0,disks=0;uint64_t bytes=0;
    for(size_t i=0;i<u->count;i++)if(gtk_check_button_get_active(u->checks[i])){
        n++;if(u->pairs[i].disk_review||u->pairs[i].memory_review)disks++;uint64_t size=u->app->catalogue.records[u->pairs[i].candidate].size;
        bytes=UINT64_MAX-bytes<size?UINT64_MAX:bytes+size;
    }
    char *size=g_format_size(bytes),*s=g_strdup_printf("%zu selected (%zu disk / memory variants) · %s recoverable",n,disks,size);
    gtk_label_set_text(GTK_LABEL(u->summary),s);g_free(size);g_free(s);
    gtk_dialog_set_response_sensitive(GTK_DIALOG(u->dialog),GTK_RESPONSE_APPLY,n>0);
}
static void cleanup_all(GtkButton *b,CleanupUI *u){
    gboolean clear=g_strcmp0(gtk_button_get_label(b),"Clear selection")==0;
    gboolean disks=g_strcmp0(gtk_button_get_label(b),"Select disk / memory variants")==0;
    /* Avoid quadratic selection notifications on large catalogues. */
    for(size_t i=0;i<u->count;i++){
        if(!clear&&(u->pairs[i].disk_review||u->pairs[i].memory_review)!=(bool)disks)continue;
        g_signal_handlers_block_by_func(u->checks[i],G_CALLBACK(cleanup_selection),u);
        gtk_check_button_set_active(u->checks[i],!clear);
        g_signal_handlers_unblock_by_func(u->checks[i],G_CALLBACK(cleanup_selection),u);
    }
    cleanup_selection(NULL,u);
}
static void cleanup_confirm(GtkDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_APPLY){
        Work *w=g_object_steal_data(G_OBJECT(d),"transfer");
        if(w)start_transfer(a,w);
    }
    gtk_window_destroy(GTK_WINDOW(d));
}
static void cleanup_review_response(GtkDialog *d,int response,CleanupUI *u){
    App *a=u->app;
    if(response==GTK_RESPONSE_APPLY&&!a->busy&&a->scanned){
        Work *w=g_new0(Work,1);w->app=a;w->transfer=TRUE;w->cleanup=TRUE;
        w->path=g_strdup(a->destination);w->indices=g_array_new(FALSE,FALSE,sizeof(CleanupPair));
        size_t disks=0;
        for(size_t i=0;i<u->count;i++)if(gtk_check_button_get_active(u->checks[i])){
            g_array_append_val(w->indices,u->pairs[i]);if(u->pairs[i].disk_review||u->pairs[i].memory_review)disks++;
        }
        if(w->indices->len){
            GtkWidget *confirm=gtk_message_dialog_new(a->window,GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,
                "Permanently remove %u selected alternatives?",w->indices->len);
            gtk_window_set_title(GTK_WINDOW(confirm),"Confirm duplicate cleanup");
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),
                "%sEach preferred archive and alternative will be checked again against the DAT. Failed checks retain the alternative. Removal cannot be undone. Do not modify the collection during cleanup.",
                disks?"Selected disk or memory variants may differ in content or compatibility; DAT checks verify archive identity, not equivalence. ":"");
            gtk_dialog_add_button(GTK_DIALOG(confirm),"Cancel",GTK_RESPONSE_CANCEL);
            GtkWidget *remove=gtk_dialog_add_button(GTK_DIALOG(confirm),"Remove selected files",GTK_RESPONSE_APPLY);
            gtk_widget_add_css_class(remove,"destructive-action");
            gtk_dialog_set_default_response(GTK_DIALOG(confirm),GTK_RESPONSE_CANCEL);
            g_object_set_data_full(G_OBJECT(confirm),"transfer",w,work_free);
            g_signal_connect(confirm,"response",G_CALLBACK(cleanup_confirm),a);
            gtk_window_present(GTK_WINDOW(confirm));
        }else work_free(w);
    }
    gtk_window_destroy(GTK_WINDOW(d));
}
static void manage_alternatives(GtkButton *b,App *a){
    if(a->busy)return;
    gboolean scoped=!b&&a->issue==MG_EXTRA;
    if(!a->scanned||!a->destination){message(a,GTK_MESSAGE_INFO,"Scan the collection first","Duplicate cleanup requires a current verified scan.");return;}
    CleanupUI *u=g_new0(CleanupUI,1);u->app=a;
    u->pairs=g_new(CleanupPair,a->catalogue.len);bool *pins=pin_mask(a);bool *scope=NULL;if(scoped){scope=g_new0(bool,a->catalogue.len);for(size_t i=0;i<a->catalogue.len;i++)scope[i]=in_scope(a,&a->catalogue.records[i])&&(a->issue_category<0||(unsigned)a->issue_category==a->catalogue.records[i].category);}
    u->count=cleanup_plan_scope(&a->catalogue,u->pairs,&a->prefs.hardware,pins,scope);g_free(scope);g_free(pins);
    if(!u->count){cleanup_ui_free(u);message(a,GTK_MESSAGE_INFO,"No verified alternatives to remove","Only uniquely matched, verified alternatives with a verified preferred archive qualify. Ambiguous disk families and distinct releases are retained.");return;}
    u->checks=g_new0(GtkCheckButton*,u->count);
    GtkWidget *d=gtk_dialog_new_with_buttons("Manage alternative versions",a->window,GTK_DIALOG_MODAL,
        "Cancel",GTK_RESPONSE_CANCEL,"Review removal…",GTK_RESPONSE_APPLY,NULL);
    u->dialog=d;gtk_window_set_default_size(GTK_WINDOW(d),850,550);
    gtk_dialog_set_default_response(GTK_DIALOG(d),GTK_RESPONSE_CANCEL);
    GtkWidget *content=gtk_dialog_get_content_area(GTK_DIALOG(d));margins(content,12);
    gtk_box_set_spacing(GTK_BOX(content),8);
    GtkWidget *hint=label(scoped?"Selected collection scope only. Only verified alternatives with a verified retained edition qualify. Disk and memory variants require separate review; semantic equivalence is not proven. Nothing selected by default.":"Catalogue-wide review (independent of collection filters). Only verified alternatives with a verified retained edition qualify. Disk and memory variants require separate review; semantic equivalence is not proven. Nothing selected by default.");
    gtk_label_set_wrap(GTK_LABEL(hint),TRUE);gtk_box_append(GTK_BOX(content),hint);
    GtkWidget *s=gtk_scrolled_window_new();gtk_widget_set_vexpand(s,TRUE);
    GtkWidget *rows=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s),rows);gtk_box_append(GTK_BOX(content),s);
    for(size_t i=0;i<u->count;i++){
        Record *r=&a->catalogue.records[u->pairs[i].candidate],*p=&a->catalogue.records[u->pairs[i].preferred];
        char *size=g_format_size(r->size),*title=g_strdup_printf("%sRemove %s (%s)\nKeep %s",u->pairs[i].disk_review?"Disk variant — review content\n":u->pairs[i].memory_review?"Memory variant — review compatibility\n":"",r->local_path,size,p->local_path);
        GtkWidget *c=gtk_check_button_new_with_label(title);u->checks[i]=GTK_CHECK_BUTTON(c);
        gtk_widget_set_tooltip_text(c,title);gtk_box_append(GTK_BOX(rows),c);g_free(title);g_free(size);
        g_signal_connect(c,"toggled",G_CALLBACK(cleanup_selection),u);
    }
    GtkWidget *bar=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    GtkWidget *all=gtk_button_new_with_label("Select version alternatives"),*disks=gtk_button_new_with_label("Select disk / memory variants"),*none=gtk_button_new_with_label("Clear selection");
    g_signal_connect(all,"clicked",G_CALLBACK(cleanup_all),u);g_signal_connect(disks,"clicked",G_CALLBACK(cleanup_all),u);g_signal_connect(none,"clicked",G_CALLBACK(cleanup_all),u);
    gtk_box_append(GTK_BOX(bar),all);gtk_box_append(GTK_BOX(bar),disks);gtk_box_append(GTK_BOX(bar),none);
    u->summary=label("");gtk_box_append(GTK_BOX(content),bar);gtk_box_append(GTK_BOX(content),u->summary);
    cleanup_selection(NULL,u);g_object_set_data_full(G_OBJECT(d),"cleanup-ui",u,cleanup_ui_free);
    g_signal_connect(d,"response",G_CALLBACK(cleanup_review_response),u);gtk_window_present(GTK_WINDOW(d));
}
static void fix_issues(GtkButton *b,App *a){
    (void)b;if(a->busy)return;
    if(a->issue==MG_EXTRA){manage_alternatives(NULL,a);return;}
    
    preview(NULL,a);
}
static gboolean apply_list(App *a,const char *text) {
    char **lines=g_strsplit(text,"\n",-1);GHashTable *set=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    for(size_t i=0;lines[i];i++){
        size_t n=strlen(lines[i]);if(n&&lines[i][n-1]=='\r')lines[i][--n]=0;
        if(!n)continue;
        if(n>255||!g_utf8_validate(lines[i],-1,NULL)||strpbrk(lines[i],"/\\:\t")||!strcmp(lines[i],".")||!strcmp(lines[i],"..")){
            g_strfreev(lines);g_hash_table_unref(set);message(a,GTK_MESSAGE_ERROR,"Invalid archive list","Use one exact archive filename per line.");return FALSE;}
        g_hash_table_add(set,g_strdup(lines[i]));
    }
    g_strfreev(lines);g_hash_table_unref(a->curated);a->curated=set;a->curated_active=TRUE;refilter(a);
    guint found=0;for(size_t i=0;i<a->catalogue.len;i++)if(g_hash_table_contains(set,a->catalogue.records[i].name))found++;
    char *s=g_strdup_printf("Curated list: %u matched, %u not in catalogue",found,g_hash_table_size(set)-found);
    gtk_label_set_text(GTK_LABEL(a->status),s);g_free(s);return TRUE;
}
static char *list_text(App *a) {
    GList *keys=g_hash_table_get_keys(a->curated);keys=g_list_sort(keys,(GCompareFunc)g_strcmp0);
    GString *s=g_string_new("");for(GList *p=keys;p;p=p->next)g_string_append_printf(s,"%s\n",(char*)p->data);
    g_list_free(keys);return g_string_free(s,FALSE);
}
static void list_response(GtkDialog *d,int response,App *a) {
    if(response==GTK_RESPONSE_APPLY){GtkTextView *v=g_object_get_data(G_OBJECT(d),"view");GtkTextBuffer *buf=gtk_text_view_get_buffer(v);GtkTextIter start,end;
        gtk_text_buffer_get_bounds(buf,&start,&end);char *s=gtk_text_buffer_get_text(buf,&start,&end,FALSE);
        gboolean ok=apply_list(a,s);g_free(s);if(!ok)return;
    }gtk_window_destroy(GTK_WINDOW(d));
}
static void edit_list(GtkButton *b,App *a) {
    (void)b;char *s=list_text(a);GtkWidget *d=text_dialog(a,"Edit curated list — one archive name per line",s,TRUE);g_free(s);
    gtk_dialog_add_button(GTK_DIALOG(d),"Apply",GTK_RESPONSE_APPLY);g_signal_connect(d,"response",G_CALLBACK(list_response),a);gtk_window_present(GTK_WINDOW(d));
}
static void list_file_response(GtkNativeDialog *d,int response,App *a) {
    if(response==GTK_RESPONSE_ACCEPT){
        GFile *f=gtk_file_chooser_get_file(GTK_FILE_CHOOSER(d));GError *e=NULL;
        if(f&&gtk_file_chooser_get_action(GTK_FILE_CHOOSER(d))==GTK_FILE_CHOOSER_ACTION_SAVE){
            char *s=list_text(a);g_file_replace_contents(f,s,strlen(s),NULL,FALSE,G_FILE_CREATE_NONE,NULL,NULL,&e);g_free(s);
        }else if(f){
            GFileInfo *info=g_file_query_info(f,G_FILE_ATTRIBUTE_STANDARD_SIZE,G_FILE_QUERY_INFO_NONE,NULL,&e);
            if(info){if(g_file_info_get_size(info)>8*1024*1024)message(a,GTK_MESSAGE_ERROR,"List is too large","The maximum list size is 8 MiB.");
                else {char *s=NULL;gsize n=0;if(g_file_load_contents(f,NULL,&s,&n,NULL,&e)){
                    if(n>8*1024*1024||memchr(s,0,n))message(a,GTK_MESSAGE_ERROR,"Invalid list","Use a text .lst file.");else apply_list(a,s);g_free(s);}}
                g_object_unref(info);}
        }
        if(e){message(a,GTK_MESSAGE_ERROR,"List operation failed",e->message);g_error_free(e);}g_clear_object(&f);
    }native_finished(a,d);
}
static void list_file(App *a,gboolean save) {
    if(a->busy||a->native_dialog)return;
    GtkFileChooserNative *d=gtk_file_chooser_native_new(save?"Save curated list":"Load curated list",a->window,
        save?GTK_FILE_CHOOSER_ACTION_SAVE:GTK_FILE_CHOOSER_ACTION_OPEN,save?"Save":"Open","Cancel");
    if(save)gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d),"collection.lst");
    show_native(a,d,G_CALLBACK(list_file_response));
}
static void load_list(GtkButton *b,App *a){(void)b;list_file(a,FALSE);}
static void save_list(GtkButton *b,App *a){(void)b;list_file(a,TRUE);}
static void clear_list(GtkButton *b,App *a){(void)b;a->curated_active=FALSE;refilter(a);}
static void choice_toggle(GtkButton *b,App *a){
    if(a->busy)return;
    gpointer item=gtk_single_selection_get_selected_item(a->selection);if(!item)return;
    char *key=record_key(&row_data(item)->record);
    GHashTable *set=GTK_WIDGET(b)==a->pin_button?a->pins:a->favorites;
    if(g_hash_table_contains(set,key)){g_hash_table_remove(set,key);g_free(key);}else if(set==a->pins){g_free(key);set_preferred(a,row_data(item)->index,row_data(item)->index);}else g_hash_table_add(set,key);
    save_settings(a);rebuild(a);
}
static Row *selected_row(App *a){
    GObject *o=gtk_single_selection_get_selected_item(a->selection);return o?row_data(o):NULL;
}
static void single_response(GtkDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_APPLY){
        Work *w=g_object_steal_data(G_OBJECT(d),"transfer");if(w)start_transfer(a,w);
    }
    gtk_window_destroy(GTK_WINDOW(d));
}
static Work *single_work(App *a,size_t index){
    Work *w=g_new0(Work,1);w->app=a;w->transfer=TRUE;w->path=g_strdup(a->destination);w->old_index=index;return w;
}
static void remove_or_verify(App *a,size_t index,gboolean verify){
    if(a->busy)return;
    if(!a->scanned||!a->destination||index>=a->catalogue.len){message(a,GTK_MESSAGE_INFO,"Check collection first","A live check is required before managing files.");return;}
    Record *r=&a->catalogue.records[index];
    if(r->matches!=1||!r->local_path){message(a,GTK_MESSAGE_INFO,"No unique local archive","Missing or ambiguous files cannot be removed or verified individually.");return;}
    Work *w=single_work(a,index);w->single=TRUE;w->verify=verify;
    if(verify){start_transfer(a,w);return;}
    GtkWidget *d=gtk_message_dialog_new(a->window,GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,"Remove this installed file?");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),"%s\n\nThe file will be checked against its DAT before permanent removal. This title may become missing. To stop it counting as missing, exclude the title separately.",r->local_path);
    gtk_dialog_add_button(GTK_DIALOG(d),"Cancel",GTK_RESPONSE_CANCEL);
    gtk_widget_add_css_class(gtk_dialog_add_button(GTK_DIALOG(d),"Remove file",GTK_RESPONSE_APPLY),"destructive-action");
    gtk_dialog_set_default_response(GTK_DIALOG(d),GTK_RESPONSE_CANCEL);
    g_object_set_data_full(G_OBJECT(d),"transfer",w,work_free);g_signal_connect(d,"response",G_CALLBACK(single_response),a);gtk_window_present(GTK_WINDOW(d));
}
static void exclude_response(GtkDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_APPLY){
        const char *key=g_object_get_data(G_OBJECT(d),"title-key");g_hash_table_add(a->ignored,g_strdup(key));save_settings(a);rebuild(a);
    }
    gtk_window_destroy(GTK_WINDOW(d));
}
static void reset_excluded_response(GtkDialog *d,int response,App *a){
    if(response==GTK_RESPONSE_APPLY){g_hash_table_remove_all(a->ignored);save_settings(a);rebuild(a);}
    gtk_window_destroy(GTK_WINDOW(d));
}
static void excluded_titles(GtkButton *b,App *a){
    (void)b;if(a->busy)return;
    GString *text=g_string_new("Excluded titles are not deleted and do not count toward collection completion.\n\n");
    GHashTableIter it;gpointer key;g_hash_table_iter_init(&it,a->ignored);
    while(g_hash_table_iter_next(&it,&key,NULL)){
        char *end;unsigned long cat=strtoul(key,&end,10);
        g_string_append_printf(text,"%s · %s\n",cat<CATEGORY_COUNT?category_names[cat]:"Other",*end==':'?end+1:(char*)key);
    }
    GtkWidget *d=text_dialog(a,"Excluded titles",text->str,FALSE);g_string_free(text,TRUE);
    if(g_hash_table_size(a->ignored))gtk_dialog_add_button(GTK_DIALOG(d),"Restore all titles",GTK_RESPONSE_APPLY);
    g_signal_connect(d,"response",G_CALLBACK(reset_excluded_response),a);gtk_window_present(GTK_WINDOW(d));
}
/* A pin is a choice within one confidently identified family. Distinct
 * releases are never merged or removed as a side effect of the choice. */
static void set_preferred(App *a,size_t old,size_t target){
    size_t *family=g_new(size_t,a->catalogue.len);
    best_family_map(a->catalogue.records,a->catalogue.len,NULL,family,NULL,NULL,&a->prefs.hardware,NULL);
    size_t id=family[target]==SIZE_MAX?target:family[target];
    for(size_t i=0;i<a->catalogue.len;i++)if((family[i]==SIZE_MAX?i:family[i])==id){
        char *k=record_key(&a->catalogue.records[i]);g_hash_table_remove(a->pins,k);g_free(k);
    }g_free(family);
    g_hash_table_add(a->pins,record_key(&a->catalogue.records[target]));
    if(a->curated_active&&g_hash_table_contains(a->curated,a->catalogue.records[old].name)){
        g_hash_table_remove(a->curated,a->catalogue.records[old].name);
        g_hash_table_add(a->curated,g_strdup(a->catalogue.records[target].name));
    }
}
typedef struct {size_t old;GArray *indices,*allowed;GtkListBox *list;GtkDialog *dialog;App *app;GtkWidget *hint;} Editions;
static void editions_free(gpointer data){Editions *e=data;g_array_unref(e->indices);g_array_unref(e->allowed);g_free(e);}
static void edition_selected(GtkListBox *list,GtkListBoxRow *row,Editions *e){
    (void)list;App *a=e->app;gboolean allowed=FALSE,replace=FALSE;const char *hint="Select an edition.";
    if(row){
        guint i=gtk_list_box_row_get_index(row);
        allowed=g_array_index(e->allowed,gboolean,i);
        Record *old=&a->catalogue.records[e->old],*target=&a->catalogue.records[g_array_index(e->indices,size_t,i)];
        replace=allowed&&a->scanned&&a->destination&&old->status==VALID&&old->matches==1&&old->local_path&&
            (target->status==MISSING||(target->status==VALID&&target->matches==1));
        hint=!allowed?"This edition is a separate release, uncertain match or excluded by the active filters. It will be kept independently.":
            replace?"Choose without modifying files, or verify the replacement before removing the original.":
            "Set the preferred edition without deleting files. File replacement requires a verified original and a missing or verified target.";
        if(allowed&&a->curated_active&&!g_hash_table_contains(a->curated,target->name))
            hint="Choosing this edition also changes the active curated list. No files are removed unless you confirm replacement.";
    }
    gtk_dialog_set_response_sensitive(e->dialog,GTK_RESPONSE_ACCEPT,allowed);
    gtk_dialog_set_response_sensitive(e->dialog,GTK_RESPONSE_APPLY,replace);
    gtk_label_set_text(GTK_LABEL(e->hint),hint);
}
static void editions_response(GtkDialog *d,int response,App *a){
    Editions *e=g_object_get_data(G_OBJECT(d),"editions");
    GtkListBoxRow *row=gtk_list_box_get_selected_row(e->list);
    guint choice=row?(guint)gtk_list_box_row_get_index(row):GTK_INVALID_LIST_POSITION;
    if((response==GTK_RESPONSE_ACCEPT||response==GTK_RESPONSE_APPLY)&&a->busy){message(a,GTK_MESSAGE_INFO,"Collection is busy","Wait for the current operation to finish.");return;}
    if(response==GTK_RESPONSE_ACCEPT&&choice<e->indices->len&&g_array_index(e->allowed,gboolean,choice)){
        set_preferred(a,e->old,g_array_index(e->indices,size_t,choice));save_settings(a);rebuild(a);
    }
    if(response==GTK_RESPONSE_APPLY&&choice<e->indices->len&&g_array_index(e->allowed,gboolean,choice)&&!a->busy){
        size_t target=g_array_index(e->indices,size_t,choice),old=e->old;
        if(target!=old&&a->scanned&&a->destination){
            Work *w=single_work(a,old);w->replace=TRUE;w->new_index=target;
            if(make_plan(a,&w->plan)){
                Record *r=&a->catalogue.records[old],*t=&a->catalogue.records[target];
                if(r->status!=VALID||r->matches!=1||!r->local_path||
                    (t->status!=VALID&&t->status!=MISSING)){
                    message(a,GTK_MESSAGE_INFO,"Replacement not ready","The original must be uniquely verified, and the chosen edition must be missing or verified. Damaged/ambiguous files are left untouched.");work_free(w);
                }else{
                    GtkWidget *confirm=gtk_message_dialog_new(a->window,GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,"Replace this installed edition?");
                    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),"Remove: %s\nKeep: %s\n\nThe chosen edition will be downloaded if necessary and independently verified before the original is removed. The original is retained if verification fails. Your preferred edition and active curated list will be updated on success.",r->name,t->name);
                    gtk_dialog_add_button(GTK_DIALOG(confirm),"Cancel",GTK_RESPONSE_CANCEL);
                    gtk_dialog_add_button(GTK_DIALOG(confirm),"Verify and replace",GTK_RESPONSE_APPLY);
                    gtk_dialog_set_default_response(GTK_DIALOG(confirm),GTK_RESPONSE_CANCEL);
                    g_object_set_data_full(G_OBJECT(confirm),"transfer",w,work_free);g_signal_connect(confirm,"response",G_CALLBACK(single_response),a);gtk_window_present(GTK_WINDOW(confirm));
                }
            }else work_free(w);
        }else if(target!=old)message(a,GTK_MESSAGE_INFO,"Check collection first","A live check is required before replacing files.");
    }
    gtk_window_destroy(GTK_WINDOW(d));
}
static void show_editions(App *a,size_t index){
    if(a->busy||index>=a->catalogue.len)return;
    Record *old=&a->catalogue.records[index];
    char *key=title_key(old),*name=display_name(old->name),*title=g_strdup_printf("Available editions — %s",name);g_free(name);
    GtkWidget *d=gtk_dialog_new_with_buttons(title,a->window,GTK_DIALOG_MODAL,"Close",GTK_RESPONSE_CLOSE,
        "Use as preferred",GTK_RESPONSE_ACCEPT,"Verify and replace…",GTK_RESPONSE_APPLY,NULL);g_free(title);
    gtk_window_set_default_size(GTK_WINDOW(d),760,460);
    GtkWidget *content=gtk_dialog_get_content_area(GTK_DIALOG(d));margins(content,12);gtk_box_set_spacing(GTK_BOX(content),8);
    char *current=g_strdup_printf("Selected: %s",old->name);gtk_box_append(GTK_BOX(content),label(current));g_free(current);
    Editions *e=g_new0(Editions,1);e->old=index;e->app=a;e->dialog=GTK_DIALOG(d);
    e->indices=g_array_new(FALSE,FALSE,sizeof(size_t));e->allowed=g_array_new(FALSE,FALSE,sizeof(gboolean));
    e->list=GTK_LIST_BOX(gtk_list_box_new());gtk_list_box_set_selection_mode(e->list,GTK_SELECTION_SINGLE);
    size_t *family=g_new(size_t,a->catalogue.len);
    best_family_map(a->catalogue.records,a->catalogue.len,NULL,family,NULL,NULL,&a->prefs.hardware,NULL);
    size_t old_family=family[index]==SIZE_MAX?index:family[index];GtkListBoxRow *first=NULL;
    for(size_t i=0;i<a->catalogue.len;i++){
        if(i==index)continue;
        Record *r=&a->catalogue.records[i];char *other=title_key(r);gboolean same=!strcmp(key,other);g_free(other);if(!same)continue;
        uint64_t tags=record_tags(a,r);
        gboolean same_family=(family[i]==SIZE_MAX?i:family[i])==old_family;
        gboolean allowed=same_family&&filter_match_scope(tags,a->excluded)&&
            (!a->curated_active||g_hash_table_contains(a->curated,old->name)||g_hash_table_contains(a->curated,r->name));
        char *line=g_strdup_printf("%s · %s · %s",r->name,filter_platform(tags),(a->scanned||a->cached)?status_labels[r->status]:"Not checked");
        GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);margins(box,8);
        GtkWidget *top=label(line);gtk_label_set_wrap(GTK_LABEL(top),TRUE);gtk_box_append(GTK_BOX(box),top);g_free(line);
        char *reason=g_strdup_printf("%s · %s",!same_family?"Separate or uncertain release — preserved":!allowed?"Excluded by current collection scope":"Recognised alternative",best_reason(r,&a->prefs.hardware));
        GtkWidget *desc=label(reason);gtk_label_set_wrap(GTK_LABEL(desc),TRUE);gtk_box_append(GTK_BOX(box),desc);g_free(reason);
        GtkWidget *row=gtk_list_box_row_new();gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row),box);
        gtk_list_box_append(e->list,row);
        g_array_append_val(e->indices,i);g_array_append_val(e->allowed,allowed);
        if(allowed&&!first)first=GTK_LIST_BOX_ROW(row);
    }
    g_free(family);g_free(key);
    GtkWidget *scroll=gtk_scrolled_window_new();gtk_widget_set_vexpand(scroll,TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),GTK_WIDGET(e->list));gtk_box_append(GTK_BOX(content),scroll);
    e->hint=label("Select an edition.");gtk_label_set_wrap(GTK_LABEL(e->hint),TRUE);gtk_box_append(GTK_BOX(content),e->hint);
    g_object_set_data_full(G_OBJECT(d),"editions",e,editions_free);
    g_signal_connect(e->list,"row-selected",G_CALLBACK(edition_selected),e);
    if(first)gtk_list_box_select_row(e->list,first);else edition_selected(e->list,NULL,e);
    gtk_dialog_set_default_response(GTK_DIALOG(d),GTK_RESPONSE_CLOSE);
    g_signal_connect(d,"response",G_CALLBACK(editions_response),a);gtk_window_present(GTK_WINDOW(d));
}
static void download_single(App *a,size_t i){
    if(!a->destination||!a->scanned){message(a,GTK_MESSAGE_INFO,"Check collection first","Open your destination and check it before downloading an archive.");return;}
    Record *r=&a->catalogue.records[i];if(r->status!=MISSING){message(a,GTK_MESSAGE_INFO,"Archive is not missing","Already installed or needs a separate repair review.");return;}
    char *url=remote_record_url(a->prefs.archives[r->category],r,a->prefs.nested[r->category]);if(!url){message(a,GTK_MESSAGE_ERROR,"Archive source not configured","Review the archive source in Settings.");return;}free(url);
    Work *w=single_work(a,i);w->single=FALSE;w->indices=g_array_new(FALSE,FALSE,sizeof(size_t));g_array_append_val(w->indices,i);
    if(!make_plan(a,&w->plan)){work_free(w);return;}
    GtkWidget *d=gtk_message_dialog_new(a->window,GTK_DIALOG_MODAL,GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"Download this archive?");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),"%s\nTo: %s\nOnly a checksum-verified archive will be published. Other editions will be retained.",r->name,collection_path(a));
    gtk_dialog_add_button(GTK_DIALOG(d),"Cancel",GTK_RESPONSE_CANCEL);gtk_dialog_add_button(GTK_DIALOG(d),"Download",GTK_RESPONSE_APPLY);
    g_object_set_data_full(G_OBJECT(d),"transfer",w,work_free);g_signal_connect(d,"response",G_CALLBACK(single_response),a);gtk_window_present(GTK_WINDOW(d));
}
static void context_action(GtkButton *b,App *a){
    unsigned action=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b),"action"));
    char *target=g_strdup(g_object_get_data(G_OBJECT(b),"archive-key"));
    GtkWidget *pop=gtk_widget_get_ancestor(GTK_WIDGET(b),GTK_TYPE_POPOVER);if(pop)gtk_popover_popdown(GTK_POPOVER(pop));
    if(a->busy){g_free(target);return;}
    guint pos=find_visible(a,target);g_free(target);if(pos==GTK_INVALID_LIST_POSITION){message(a,GTK_MESSAGE_INFO,"Title no longer visible","Select the title again.");return;}
    gtk_single_selection_set_selected(a->selection,pos);
    Row *row=selected_row(a);if(!row||row->index>=a->catalogue.len)return;
    size_t i=row->index;Record *r=&a->catalogue.records[i];
    switch(action){
    case 0:case 1:show_editions(a,i);break;
    case 9:download_single(a,i);break;
    case 2:choice_toggle(GTK_BUTTON(a->pin_button),a);break;
    case 3:remove_or_verify(a,i,TRUE);break;
    case 4:{
        if(!r->local_path){message(a,GTK_MESSAGE_INFO,"File not found","There is no installed file to locate.");break;}
        char *path=g_path_get_dirname(r->local_path),*uri=g_filename_to_uri(path,NULL,NULL);GError *error=NULL;
        if(!uri||!g_app_info_launch_default_for_uri(uri,NULL,&error))message(a,GTK_MESSAGE_WARNING,"Cannot open folder",error?error->message:path);
        g_clear_error(&error);g_free(path);g_free(uri);break;}
    case 5:{
        char *size=g_format_size(r->size), observed[24]="Not calculated";if(r->has_observed_crc)g_snprintf(observed,sizeof observed,"%08"PRIx32,r->observed_crc);
        char *info=g_strdup_printf("%s\n%s · %s · %s\nExpected DAT CRC: %08"PRIx32"\nCalculated CRC: %s\nLocal file: %s\n\n%s",r->name,category_names[r->category],filter_platform(row->tags),size,r->crc,observed,r->local_path?r->local_path:"Not installed",best_reason(r,&a->prefs.hardware));
        message(a,GTK_MESSAGE_INFO,"Archive information",info);g_free(info);g_free(size);break;}
    case 6:{
        GtkWidget *d=gtk_message_dialog_new(a->window,GTK_DIALOG_MODAL,GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"Exclude this title from the collection?");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),"All editions of this title in %s will be omitted from completion and downloads. No files will be removed. Restore from Collection → Excluded titles.",category_names[r->category]);
        gtk_dialog_add_button(GTK_DIALOG(d),"Cancel",GTK_RESPONSE_CANCEL);gtk_dialog_add_button(GTK_DIALOG(d),"Exclude title",GTK_RESPONSE_APPLY);
        gtk_dialog_set_default_response(GTK_DIALOG(d),GTK_RESPONSE_CANCEL);g_object_set_data_full(G_OBJECT(d),"title-key",title_key(r),g_free);
        g_signal_connect(d,"response",G_CALLBACK(exclude_response),a);gtk_window_present(GTK_WINDOW(d));break;}
    case 7:remove_or_verify(a,i,FALSE);break;
    case 8:{
        if(!a->scanned||!a->destination||!repair_path(&a->catalogue,i,a->destination)){message(a,GTK_MESSAGE_INFO,"Cannot repair this file","Check the collection first. Only uniquely matched damaged files can be repaired.");break;}
        Work *w=single_work(a,i);w->repair=TRUE;w->indices=g_array_new(FALSE,FALSE,sizeof(size_t));g_array_append_val(w->indices,i);
        if(!make_plan(a,&w->plan)){work_free(w);break;}
        GtkWidget *d=gtk_message_dialog_new(a->window,GTK_DIALOG_MODAL,GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,"Repair this damaged archive?");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),"%s\nA replacement is downloaded and verified first. The old file is retained as a hidden .damaged backup. If safe atomic exchange is unavailable, no file is replaced.",r->local_path);
        gtk_dialog_add_button(GTK_DIALOG(d),"Cancel",GTK_RESPONSE_CANCEL);gtk_dialog_add_button(GTK_DIALOG(d),"Download and repair",GTK_RESPONSE_APPLY);
        gtk_dialog_set_default_response(GTK_DIALOG(d),GTK_RESPONSE_CANCEL);g_object_set_data_full(G_OBJECT(d),"transfer",w,work_free);
        g_signal_connect(d,"response",G_CALLBACK(single_response),a);gtk_window_present(GTK_WINDOW(d));break;}

    }
}
static void context_closed(GtkPopover *p,gpointer data){(void)data;gtk_widget_unparent(GTK_WIDGET(p));}
static void context_menu(GtkGestureClick *gesture,int presses,double x,double y,gpointer data){
    (void)presses;App *a=data;if(a->busy)return;
    GtkListItem *item=g_object_get_data(G_OBJECT(gesture),"list-item");
    if(!gtk_list_item_get_item(item))return;
    gtk_single_selection_set_selected(a->selection,gtk_list_item_get_position(item));
    GtkWidget *parent=gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    GtkWidget *pop=gtk_popover_new(),*box=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);margins(box,5);
    const char *names[]={"View all editions…","Replace with another edition…","Toggle preferred edition","Verify archive","Open containing folder","Archive information…","Exclude from my collection…","Remove installed file…","Repair damaged archive…","Download this archive…"};
    for(unsigned j=0;j<G_N_ELEMENTS(names);j++){
        GtkWidget *b=button(names[j],G_CALLBACK(context_action),a);gtk_widget_add_css_class(b,"flat");g_object_set_data(G_OBJECT(b),"action",GUINT_TO_POINTER(j));g_object_set_data_full(G_OBJECT(b),"archive-key",record_key(&row_data(gtk_list_item_get_item(item))->record),g_free);gtk_box_append(GTK_BOX(box),b);
    }
    gtk_popover_set_child(GTK_POPOVER(pop),box);gtk_widget_set_parent(pop,parent);
    GdkRectangle rect={(int)x,(int)y,1,1};gtk_popover_set_pointing_to(GTK_POPOVER(pop),&rect);
    g_signal_connect(pop,"closed",G_CALLBACK(context_closed),NULL);gtk_popover_popup(GTK_POPOVER(pop));
    gtk_gesture_set_state(GTK_GESTURE(gesture),GTK_EVENT_SEQUENCE_CLAIMED);
}
typedef struct {GtkWidget *cap,*languages,*mode,*comfortable,*automatic,*folders[CATEGORY_COUNT],*dat[CATEGORY_COUNT],*archives[CATEGORY_COUNT],*nested[CATEGORY_COUNT],*user,*password;} SettingsUI;
static void restore_sources(GtkButton *button,SettingsUI *ui){
    (void)button;
    for(unsigned i=0;i<CATEGORY_COUNT;i++){
        gtk_editable_set_text(GTK_EDITABLE(ui->dat[i]),WHDGET_DEFAULT_DAT);
        gtk_editable_set_text(GTK_EDITABLE(ui->archives[i]),whdget_default_archives(i));
        gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->nested[i]),TRUE);
    }
}
static void settings_response(GtkDialog *d,int response,App *a){
    SettingsUI *ui=g_object_get_data(G_OBJECT(d),"settings");
    if(response==GTK_RESPONSE_APPLY){
        for(unsigned i=0;i<CATEGORY_COUNT;i++){const char *folder=gtk_editable_get_text(GTK_EDITABLE(ui->folders[i]));
            if(!layout_component(folder)||strlen(folder)>=sizeof a->prefs.layout.folders[i]){message(a,GTK_MESSAGE_ERROR,"Invalid folder name","Use one short folder name, without path separators.");return;}}
        for(unsigned i=0;i<CATEGORY_COUNT;i++){
            const char *dat=gtk_editable_get_text(GTK_EDITABLE(ui->dat[i])),*archives=gtk_editable_get_text(GTK_EDITABLE(ui->archives[i]));
            if((*dat&&!remote_url_valid(dat))||(*archives&&(!remote_url_valid(archives)||archives[strlen(archives)-1]!='/'))){
                message(a,GTK_MESSAGE_ERROR,"Invalid source URL","Use HTTP(S) or FTP(S), without embedded credentials, query or fragment. Archive base URLs must end with /.");return;
            }
        }
        for(unsigned i=0;i<CATEGORY_COUNT;i++){
            g_free(a->prefs.dat[i]);a->prefs.dat[i]=g_strdup(gtk_editable_get_text(GTK_EDITABLE(ui->dat[i])));
            g_free(a->prefs.archives[i]);a->prefs.archives[i]=g_strdup(gtk_editable_get_text(GTK_EDITABLE(ui->archives[i])));
            a->prefs.nested[i]=gtk_check_button_get_active(GTK_CHECK_BUTTON(ui->nested[i]));
            g_strlcpy(a->prefs.layout.folders[i],gtk_editable_get_text(GTK_EDITABLE(ui->folders[i])),sizeof a->prefs.layout.folders[i]);
        }
        g_free(a->username);a->username=g_strdup(gtk_editable_get_text(GTK_EDITABLE(ui->user)));
        g_free(a->password);a->password=g_strdup(gtk_editable_get_text(GTK_EDITABLE(ui->password)));
        a->prefs.layout.folder_cap=gtk_check_button_get_active(GTK_CHECK_BUTTON(ui->cap))?254:0;
        a->prefs.layout.split_languages=gtk_check_button_get_active(GTK_CHECK_BUTTON(ui->languages));
        a->prefs.manual_checks=!gtk_check_button_get_active(GTK_CHECK_BUTTON(ui->automatic));
        gtk_drop_down_set_selected(GTK_DROP_DOWN(a->layout),gtk_drop_down_get_selected(GTK_DROP_DOWN(ui->mode)));
        neutral_preferences(a);
        a->prefs.comfortable=gtk_check_button_get_active(GTK_CHECK_BUTTON(ui->comfortable));
        if(a->prefs.comfortable)gtk_widget_add_css_class(a->view,"comfortable");else gtk_widget_remove_css_class(a->view,"comfortable");
        save_settings(a);rebuild(a);
    }
    gtk_window_destroy(GTK_WINDOW(d));
}
static GtkWidget *settings_page(GtkNotebook *notebook,const char *title){
    GtkWidget *scroll=gtk_scrolled_window_new();gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,10);margins(box,16);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),box);gtk_notebook_append_page(notebook,scroll,gtk_label_new(title));return box;
}
static GtkWidget *wrapped_label(const char *text){
    GtkWidget *l=label(text);gtk_label_set_wrap(GTK_LABEL(l),TRUE);gtk_label_set_wrap_mode(GTK_LABEL(l),PANGO_WRAP_WORD_CHAR);gtk_label_set_max_width_chars(GTK_LABEL(l),64);return l;
}
static void preferences(GtkButton *b,App *a) {
    (void)b;if(a->busy)return;
    GtkWidget *d=gtk_dialog_new_with_buttons("Settings",a->window,GTK_DIALOG_MODAL,"Cancel",GTK_RESPONSE_CANCEL,"Apply",GTK_RESPONSE_APPLY,NULL);
    GtkWidget *area=gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_window_set_default_size(GTK_WINDOW(d),690,550);GtkWidget *notebook=gtk_notebook_new();gtk_widget_set_vexpand(notebook,TRUE);gtk_box_append(GTK_BOX(area),notebook);
    SettingsUI *ui=g_new0(SettingsUI,1);g_object_set_data_full(G_OBJECT(d),"settings",ui,g_free);
    GtkWidget *general=settings_page(GTK_NOTEBOOK(notebook),"General");
    ui->comfortable=gtk_check_button_new_with_label("Larger catalogue rows");gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->comfortable),a->prefs.comfortable);gtk_box_append(GTK_BOX(general),ui->comfortable);
    ui->automatic=gtk_check_button_new_with_label("Automatically check for collection changes");gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->automatic),!a->prefs.manual_checks);gtk_box_append(GTK_BOX(general),ui->automatic);
    gtk_box_append(GTK_BOX(general),wrapped_label("Your exclusions and preferred editions are remembered. Change what to collect using Filters on the main screen."));
    GtkWidget *outer=settings_page(GTK_NOTEBOOK(notebook),"Folder layout");
    gtk_box_append(GTK_BOX(outer),wrapped_label("Choose how new archives are organised. Changing the layout does not move or delete existing files."));
    ui->mode=gtk_drop_down_new_from_strings(layouts);gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->mode),gtk_drop_down_get_selected(GTK_DROP_DOWN(a->layout)));gtk_box_append(GTK_BOX(outer),ui->mode);
    ui->cap=gtk_check_button_new_with_label("Limit folders to groups of 254 archives");gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->cap),a->prefs.layout.folder_cap>0);gtk_box_append(GTK_BOX(outer),ui->cap);
    ui->languages=gtk_check_button_new_with_label("Separate non-English language folders");gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->languages),a->prefs.layout.split_languages);gtk_box_append(GTK_BOX(outer),ui->languages);
    gtk_box_append(GTK_BOX(outer),label("Category folder names"));
    GtkWidget *grid=gtk_grid_new();gtk_grid_set_row_spacing(GTK_GRID(grid),8);gtk_grid_set_column_spacing(GTK_GRID(grid),12);gtk_box_append(GTK_BOX(outer),grid);
    for(unsigned i=0;i<CATEGORY_COUNT;i++){gtk_grid_attach(GTK_GRID(grid),label(category_names[i]),0,(int)i,1,1);ui->folders[i]=gtk_entry_new();gtk_widget_set_hexpand(ui->folders[i],TRUE);gtk_editable_set_text(GTK_EDITABLE(ui->folders[i]),a->prefs.layout.folders[i]);gtk_grid_attach(GTK_GRID(grid),ui->folders[i],1,(int)i,1,1);}
    GtkWidget *server=settings_page(GTK_NOTEBOOK(notebook),"Servers");
    GtkWidget *restore=gtk_button_new_with_label("Restore default servers");gtk_widget_set_halign(restore,GTK_ALIGN_START);gtk_box_append(GTK_BOX(server),restore);g_signal_connect(restore,"clicked",G_CALLBACK(restore_sources),ui);
    gtk_box_append(GTK_BOX(server),wrapped_label("Catalogue URL provides the list of archive names and checksums. Archive URL is the folder containing the actual downloads."));
    for(unsigned i=0;i<CATEGORY_COUNT;i++){
        GtkWidget *expander=gtk_expander_new(category_display[i]),*group=gtk_box_new(GTK_ORIENTATION_VERTICAL,6);
        gtk_expander_set_child(GTK_EXPANDER(expander),group);gtk_box_append(GTK_BOX(server),expander);
        gtk_box_append(GTK_BOX(group),label("Catalogue URL"));ui->dat[i]=gtk_entry_new();gtk_widget_set_hexpand(ui->dat[i],TRUE);gtk_editable_set_text(GTK_EDITABLE(ui->dat[i]),a->prefs.dat[i]?a->prefs.dat[i]:"");gtk_box_append(GTK_BOX(group),ui->dat[i]);
        gtk_box_append(GTK_BOX(group),label("Archive folder URL"));ui->archives[i]=gtk_entry_new();gtk_widget_set_hexpand(ui->archives[i],TRUE);gtk_editable_set_text(GTK_EDITABLE(ui->archives[i]),a->prefs.archives[i]?a->prefs.archives[i]:"");gtk_box_append(GTK_BOX(group),ui->archives[i]);
        ui->nested[i]=gtk_check_button_new_with_label("Use catalogue subfolder names on server");gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->nested[i]),a->prefs.nested[i]);gtk_box_append(GTK_BOX(group),ui->nested[i]);
    }
    gtk_box_append(GTK_BOX(server),wrapped_label("Optional login (session only; plain FTP is not encrypted)"));
    ui->user=gtk_entry_new();gtk_entry_set_placeholder_text(GTK_ENTRY(ui->user),"Username");gtk_editable_set_text(GTK_EDITABLE(ui->user),a->username?a->username:"");gtk_box_append(GTK_BOX(server),ui->user);
    ui->password=gtk_password_entry_new();gtk_editable_set_text(GTK_EDITABLE(ui->password),a->password?a->password:"");gtk_box_append(GTK_BOX(server),ui->password);
    g_signal_connect(d,"response",G_CALLBACK(settings_response),a);gtk_window_present(GTK_WINDOW(d));
}
static void sidebar(GtkToggleButton *b,App *a){a->prefs.sidebar_visible=gtk_toggle_button_get_active(b);gtk_widget_set_visible(a->sidebar,a->prefs.sidebar_visible);}
static gboolean key(GtkEventControllerKey *c,guint val,guint code,GdkModifierType mods,App *a) {
    (void)c;(void)code;
    if(val==GDK_KEY_Escape&&a->busy){cancel_work(NULL,a);return TRUE;}
    if(val==GDK_KEY_F5&&!a->busy){scan(NULL,a);return TRUE;}
    if(!a->busy&&val==GDK_KEY_Delete&&gtk_widget_has_focus(a->view)){Row *r=selected_row(a);if(r){remove_or_verify(a,r->index,FALSE);return TRUE;}}
    if(!a->busy&&val==GDK_KEY_Menu){Row *r=selected_row(a);if(r){show_editions(a,r->index);return TRUE;}}
    if(val==GDK_KEY_f&&(mods&GDK_CONTROL_MASK)){gtk_widget_grab_focus(a->search);return TRUE;}
    return FALSE;
}
/* Opt-in smoke test using a caller-owned synthetic fixture directory. It drives
 * the same actions, GTask callbacks and model as the normal window. */
static void assert_preview(App *a,guint expected,const char *first){
    preview(NULL,a);
    GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
    for(guint i=0;i<g_list_model_get_n_items(windows);i++){
        GtkWindow *w=g_list_model_get_item(windows,i);
        if(g_strcmp0(gtk_window_get_title(w),"Folder layout preview")==0){
            GtkWidget *apply=gtk_dialog_get_widget_for_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);
            Work *transfer=g_object_get_data(G_OBJECT(w),"transfer");
            if(expected){
                g_assert_nonnull(apply);g_assert_nonnull(transfer);
                g_assert_cmpuint(transfer->indices->len,==,expected);
                if(first)g_assert_cmpstr(a->catalogue.records[g_array_index(transfer->indices,size_t,0)].name,==,first);
            }else{g_assert_null(apply);g_assert_null(transfer);}
            gtk_window_destroy(w);found=TRUE;g_object_unref(w);break;
        }
        g_object_unref(w);
    }
    g_assert_true(found);
}
static gboolean gui_test(gpointer data) {
    App *a=data;
    if(a->busy)return G_SOURCE_CONTINUE;
    const char *dir=g_getenv("WHDGET_GUI_TEST");
    char *good=g_build_filename(dir,"good.dat",NULL),*bad=g_build_filename(dir,"bad.dat",NULL);
    switch(a->test_step++) {
    case 0:
        g_assert_true(gtk_widget_get_visible(a->update_catalogue));
        {GtkWidget *check=gtk_check_button_new();GtkWidget *size=gtk_spin_button_new_with_range(8,65535,1);g_object_ref_sink(check);g_object_ref_sink(size);gtk_spin_button_set_value(GTK_SPIN_BUTTON(size),65000);gtk_check_button_set_active(GTK_CHECK_BUTTON(check),TRUE);drive_hardware_changed(GTK_CHECK_BUTTON(check),GTK_SPIN_BUTTON(size));g_assert_cmpint(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(size)),==,4095);g_object_unref(size);g_object_unref(check);}
        start(a,good,FALSE);break;
    case 1:
        g_assert_true(gtk_widget_get_visible(a->update_catalogue));
        g_assert_cmpuint(a->catalogue.len,==,2);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,0);
        g_assert_true(a->excluded==filter_all_mask());
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->checks[0]),FALSE);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,0);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->checks[5]),FALSE);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->checks[11]),FALSE);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->checks[12]),FALSE);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->checks[53]),FALSE);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
        GObject *pal_item=g_list_model_get_item(G_LIST_MODEL(a->sorted),0);
        g_assert_cmpstr(row_data(pal_item)->record.name,==,"Alpha.lha");g_object_unref(pal_item);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->checks[12]),TRUE);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,0);
        show_all(NULL,a);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,2);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->checks[59]),TRUE);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
        GObject *english_item=g_list_model_get_item(G_LIST_MODEL(a->sorted),0);
        g_assert_cmpstr(row_data(english_item)->record.name,==,"Alpha.lha");g_object_unref(english_item);
        exclude_all(NULL,a);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,0);
        set_exclusions(a,filter_all_mask()&~((UINT64_C(1)<<0)|(UINT64_C(1)<<5)|(UINT64_C(1)<<11)|(UINT64_C(1)<<12)|(UINT64_C(1)<<53)));
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
        gtk_editable_set_text(GTK_EDITABLE(a->search),"Alpha");
        refilter(a);g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
        g_assert_true(apply_list(a,"Alpha.lha\n"));
        start(a,bad,FALSE);break;
    case 2: {
        g_assert_cmpuint(a->catalogue.len,==,2);
        g_assert_true(a->curated_active);
        g_assert_false(gtk_check_button_get_active(GTK_CHECK_BUTTON(a->checks[12])));
        g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(a->checks[13])));
        g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(a->search)),==,"Alpha");
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
        GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(windows);i++){
            GtkWindow *w=g_list_model_get_item(windows,i);
            if(GTK_IS_MESSAGE_DIALOG(w)){found=TRUE;gtk_window_destroy(w);g_object_unref(w);break;}
            g_object_unref(w);
        }
        g_assert_true(found);
        start(a,good,FALSE);cancel_work(NULL,a);break;
    }
    case 3:
        g_assert_cmpuint(a->catalogue.len,==,2);
        g_assert_true(a->curated_active);
        g_assert_true(g_str_has_prefix(gtk_label_get_text(GTK_LABEL(a->status)),"Cancelled"));
        a->destination=g_strdup(dir);scan(NULL,a);break;
    case 4:
        g_assert_true(a->scanned);
        g_assert_cmpint(a->catalogue.records[0].status,==,VALID);
        g_assert_cmpint(a->catalogue.records[1].status,==,MISSING);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
        assert_preview(a,0,NULL);
        uint64_t saved=a->excluded;
        a->curated_active=FALSE;gtk_editable_set_text(GTK_EDITABLE(a->search),"");
        show_all(NULL,a);assert_preview(a,1,"Beta_De_AGA_NTSC.lha");
        set_exclusions(a,saved);a->curated_active=TRUE;gtk_editable_set_text(GTK_EDITABLE(a->search),"Alpha");refilter(a);
        start(a,good,FALSE);break;
    case 5: {
        g_assert_cmpuint(a->catalogue.len,==,2);
        g_assert_false(a->scanned);g_assert_true(a->curated_active);
        a->curated_active=FALSE;gtk_editable_set_text(GTK_EDITABLE(a->search),"");show_all(NULL,a);
        char *best=g_build_filename(dir,"best.dat",NULL);start(a,best,FALSE);g_free(best);break;
    }
    case 6: {
        g_assert_cmpuint(a->catalogue.len,==,4);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,4);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->best_toggle),TRUE);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,3);
        g_assert_cmpuint(a->best_hidden,==,1);
        gtk_editable_set_text(GTK_EDITABLE(a->search),"v1.2");refilter(a);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
        GObject *old=g_list_model_get_item(G_LIST_MODEL(a->sorted),0);
        g_assert_cmpstr(row_data(old)->record.name,==,"Example_v1.2_1234.lha");g_object_unref(old);
        gtk_editable_set_text(GTK_EDITABLE(a->search),"");refilter(a);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->checks[10]),TRUE);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,2);
        scan(NULL,a);break;
    }
    case 7:
        g_assert_true(a->scanned);g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,2);
        assert_preview(a,2,"Example_v1.10_1234.lha");
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->best_toggle),FALSE);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,3);
        assert_preview(a,3,"Example_v1.10_1234.lha");
        {
            char *dat=g_build_filename(dir,"cleanup.dat",NULL);
            start(a,dat,FALSE);g_free(dat);
        }
        break;
    case 8:
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->best_toggle),TRUE);scan(NULL,a);break;
    case 9: {
        g_assert_true(a->scanned);
        manage_alternatives(NULL,a);
        GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(windows);i++){
            GtkWindow *w=g_list_model_get_item(windows,i);
            if(!g_strcmp0(gtk_window_get_title(w),"Manage alternative versions")){
                CleanupUI *u=g_object_get_data(G_OBJECT(w),"cleanup-ui");
                g_assert_nonnull(u);g_assert_cmpuint(u->count,==,2);
                g_assert_false(u->pairs[0].disk_review);g_assert_true(u->pairs[1].disk_review);
                g_assert_false(gtk_check_button_get_active(u->checks[1]));
                g_assert_false(gtk_check_button_get_active(u->checks[0]));
                g_assert_false(gtk_widget_get_sensitive(gtk_dialog_get_widget_for_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY)));
                GtkWidget *select=gtk_button_new_with_label("Select version alternatives");
                g_object_ref_sink(select);cleanup_all(GTK_BUTTON(select),u);
                g_assert_true(gtk_check_button_get_active(u->checks[0]));
                g_assert_false(gtk_check_button_get_active(u->checks[1]));
                gtk_button_set_label(GTK_BUTTON(select),"Select disk / memory variants");cleanup_all(GTK_BUTTON(select),u);
                g_assert_true(gtk_check_button_get_active(u->checks[1]));
                g_object_unref(select);
                gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);
                found=TRUE;g_object_unref(w);break;
            }
            g_object_unref(w);
        }
        g_assert_true(found);break;
    }
    case 10: {
        GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(windows);i++){
            GtkWindow *w=g_list_model_get_item(windows,i);
            if(!g_strcmp0(gtk_window_get_title(w),"Confirm duplicate cleanup")){
                gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_CANCEL);found=TRUE;g_object_unref(w);break;
            }
            g_object_unref(w);
        }
        g_assert_true(found);
        char *old=g_build_filename(dir,"Cleanup_v1.0_1234.lha",NULL);
        g_assert_true(g_file_test(old,G_FILE_TEST_IS_REGULAR));g_free(old);
        old=g_build_filename(dir,"Disk_v1.0_1Disk_1111.lha",NULL);
        g_assert_true(g_file_test(old,G_FILE_TEST_IS_REGULAR));g_free(old);
        manage_alternatives(NULL,a);
        break;
    }
    case 11: {
        GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(windows);i++){
            GtkWindow *w=g_list_model_get_item(windows,i);
            if(!g_strcmp0(gtk_window_get_title(w),"Manage alternative versions")){
                CleanupUI *u=g_object_get_data(G_OBJECT(w),"cleanup-ui");
                g_assert_cmpuint(u->count,==,2);g_assert_true(u->pairs[1].disk_review);
                gtk_check_button_set_active(u->checks[1],TRUE);
                gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);
                found=TRUE;g_object_unref(w);break;
            }
            g_object_unref(w);
        }
        g_assert_true(found);break;
    }
    case 12: {
        GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(windows);i++){
            GtkWindow *w=g_list_model_get_item(windows,i);
            if(!g_strcmp0(gtk_window_get_title(w),"Confirm duplicate cleanup")){
                gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);found=TRUE;g_object_unref(w);break;
            }
            g_object_unref(w);
        }
        g_assert_true(found);break;
    }
    case 13: {
        char *old=g_build_filename(dir,"Disk_v1.0_1Disk_1111.lha",NULL),*preferred=g_build_filename(dir,"Disk_v1.0_2Disk_2222.lha",NULL);
        g_assert_false(g_file_test(old,G_FILE_TEST_EXISTS));g_assert_true(g_file_test(preferred,G_FILE_TEST_IS_REGULAR));
        g_free(old);g_free(preferred);scan(NULL,a);break;
    }
    case 14:
        g_assert_true(a->scanned);g_assert_cmpint(state_save(&a->catalogue,a->destination),==,0);
        g_hash_table_add(a->pins,g_strdup("0:Cleanup_v1.0_1234.lha"));
        g_hash_table_add(a->favorites,g_strdup("0:Cleanup_v2.0_1234.lha"));
        g_hash_table_add(a->ignored,g_strdup("0:unrelated"));
        g_assert_true(state_save_choices(collection_key(a),&a->catalogue,&a->prefs.hardware,a->pins,a->favorites,a->ignored));
        g_hash_table_remove_all(a->pins);g_hash_table_remove_all(a->favorites);g_hash_table_remove_all(a->ignored);
        state_load_choices(a->destination,&a->prefs.hardware,a->pins,a->favorites,a->ignored);
        g_assert_true(g_hash_table_contains(a->pins,"0:Cleanup_v1.0_1234.lha"));
        g_assert_true(g_hash_table_contains(a->favorites,"0:Cleanup_v2.0_1234.lha"));
        g_assert_true(g_hash_table_contains(a->ignored,"0:unrelated"));
        core_clear(&a->catalogue);a->scanned=FALSE;rebuild(a);
        start_mode(a,a->destination,FALSE,FALSE,FALSE,TRUE,TRUE);break;
    case 15:
        g_assert_false(a->scanned);g_assert_true(a->cached);g_assert_cmpuint(a->catalogue.len,==,4);
        g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(a->metrics[MG_GAMES])),!=,"—");
        start_mode(a,a->destination,TRUE,FALSE,TRUE,FALSE,FALSE);break;
    case 16:
        g_assert_true(a->scanned);g_assert_false(a->cached);g_assert_cmpuint(a->catalogue.reused,==,3);
        g_assert_cmpuint(a->catalogue.checked,==,0);
        g_assert_cmpuint(a->management.issues[MG_EXTRA],==,1);
        gtk_editable_set_text(GTK_EDITABLE(a->search),"nothing");refilter(a);
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,0);
        g_signal_emit_by_name(a->metric_buttons[MG_EXTRA],"clicked");
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
        g_assert_cmpuint(a->issue,==,MG_EXTRA);
        g_signal_emit_by_name(a->metric_buttons[MG_EXTRA],"clicked");
        g_assert_cmpuint(a->issue,==,0);
        show_editions(a,0);
        break;
    case 17: {
        GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(windows);i++){
            GtkWindow *w=g_list_model_get_item(windows,i);Editions *e=g_object_get_data(G_OBJECT(w),"editions");
            if(e){g_assert_cmpuint(e->indices->len,==,1);gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);found=TRUE;g_object_unref(w);break;}
            g_object_unref(w);
        }
        g_assert_true(found);break;
    }
    case 18: {
        GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(windows);i++){
            GtkWindow *w=g_list_model_get_item(windows,i);Work *work=g_object_get_data(G_OBJECT(w),"transfer");
            if(work&&work->replace){gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_APPLY);found=TRUE;g_object_unref(w);break;}
            g_object_unref(w);
        }
        g_assert_true(found);break;
    }
    case 19: {
        char *old=g_build_filename(dir,"Cleanup_v1.0_1234.lha",NULL),*keep=g_build_filename(dir,"Cleanup_v2.0_1234.lha",NULL);
        g_assert_false(g_file_test(old,G_FILE_TEST_EXISTS));g_assert_true(g_file_test(keep,G_FILE_TEST_IS_REGULAR));
        g_assert_true(g_hash_table_contains(a->pins,"0:Cleanup_v2.0_1234.lha"));g_free(old);g_free(keep);scan(NULL,a);break;
    }
    case 20:
        g_assert_true(a->scanned);g_assert_cmpuint(a->management.issues[MG_EXTRA],==,0);
        remove_or_verify(a,1,FALSE);break;
    case 21: {
        GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(windows);i++){
            GtkWindow *w=g_list_model_get_item(windows,i);Work *work=g_object_get_data(G_OBJECT(w),"transfer");
            if(work&&work->single){gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_CANCEL);found=TRUE;g_object_unref(w);break;}
            g_object_unref(w);
        }
        g_assert_true(found);g_assert_true(g_file_test(a->catalogue.records[1].local_path,G_FILE_TEST_IS_REGULAR));break;
    }
    case 22:
        {uint64_t old=a->excluded;gboolean best=a->prefs.best_version;pal_scope(NULL,a);g_assert_cmpuint(a->excluded&~((UINT64_C(1)<<12)|(UINT64_C(1)<<13)|FILTER_TV_UNKNOWN),==,old&~((UINT64_C(1)<<12)|(UINT64_C(1)<<13)|FILTER_TV_UNKNOWN));g_assert_cmpint(a->prefs.best_version,==,best);}
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->best_toggle),FALSE);show_all(NULL,a);import(NULL,a);break;
    case 23:{
        GListModel *windows=gtk_window_get_toplevels();gboolean found=FALSE;
        for(guint i=0;i<g_list_model_get_n_items(windows);i++){
            GtkWindow *w=g_list_model_get_item(windows,i);
            if(!g_strcmp0(gtk_window_get_title(w),"Import local catalogue")){gtk_dialog_response(GTK_DIALOG(w),GTK_RESPONSE_CANCEL);found=TRUE;g_object_unref(w);break;}g_object_unref(w);
        }
        g_assert_true(found);g_assert_false(a->prefs.best_version);g_assert_cmpuint(a->excluded,==,0);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(a->category),1);char *dat=g_build_filename(dir,"category1.dat",NULL);start(a,dat,FALSE);g_free(dat);break;
    }
    case 24:case 25:case 26:{
        unsigned cat=a->test_step-23;gtk_drop_down_set_selected(GTK_DROP_DOWN(a->category),cat);
        char *name=g_strdup_printf("category%u.dat",cat),*dat=g_build_filename(dir,name,NULL);start(a,dat,FALSE);g_free(dat);g_free(name);break;
    }
    case 27:
        g_assert_cmpuint(a->catalogue.loaded_mask,==,31);scan(NULL,a);break;
    case 28:
        g_assert_cmpuint(a->management.total[4],==,2);g_assert_cmpuint(a->management.by_category[4][MG_MISSING],==,2);
        g_signal_emit_by_name(a->category_counts[4][MG_MISSING],"clicked");
        g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,2);
        g_assert_cmpint(a->issue_category,==,4);assert_preview(a,2,"Magazine1.lha");
        g_signal_emit_by_name(a->category_counts[3][MG_MISSING],"clicked");g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(a->sorted)),==,1);
        g_assert_cmpuint(a->management.total[2],==,1);g_assert_cmpuint(a->management.total[1],==,1);
        break;
    case 29:
        if(g_getenv("WHDGET_TEST_DRIVE")){
            Work *w=g_new0(Work,1);w->app=a;w->transfer=TRUE;w->copy=TRUE;w->drive=TRUE;w->drive_mib=64;w->drive_volume=g_strdup("WHDLoad");w->path=g_build_filename(dir,"gui-export.hdf",NULL);w->indices=g_array_new(FALSE,FALSE,sizeof(size_t));
            g_assert_true(make_plan(a,&w->plan));
            for(size_t i=0;i<a->catalogue.len;i++)if(a->catalogue.records[i].status==VALID&&a->catalogue.records[i].local_path){g_array_append_val(w->indices,i);break;}
            g_assert_cmpuint(w->indices->len,==,1);start_transfer(a,w);
        }break;
    case 30:
        if(g_getenv("WHDGET_TEST_DRIVE")){
            g_assert_true(g_str_has_prefix(gtk_label_get_text(GTK_LABEL(a->status)),"Drive verified after remount"));
            char *path=g_build_filename(dir,"gui-export.hdf",NULL);g_assert_true(g_file_test(path,G_FILE_TEST_IS_REGULAR));g_free(path);
            g_print("GTK private drive worker: actual FUSE export and remount passed\n");
        }break;
    default:
        g_print("GTK catalogue import, five category dashboard, cache restoration, incremental verification, exclusion filters, best versions, clickable dashboard, download preview, duplicate cleanup review/cancel/verified disk removal, edition replacement, removal cancellation, refresh, filter preservation, error dialog, cancellation and recovery: passed\n");
        g_free(good);g_free(bad);gtk_window_destroy(a->window);return G_SOURCE_REMOVE;
    }
    g_free(good);g_free(bad);return G_SOURCE_CONTINUE;
}
static void update_editions(GtkButton *b,App *a){(void)b;if(a->busy)return;a->issue=MG_BETTER;a->issue_category=-1;refilter(a);preview(NULL,a);}
static void scoped_duplicates(GtkButton *b,App *a){(void)b;if(a->busy)return;if(!a->prefs.best_version){message(a,GTK_MESSAGE_INFO,"Archival collection","This policy retains all distinct editions. Use whole-catalogue review only if you deliberately want to remove recognised alternatives.");return;}a->issue=MG_EXTRA;a->issue_category=-1;refilter(a);manage_alternatives(NULL,a);}
typedef void (*MenuCallback)(GtkButton *,App *);
typedef struct {App *app;MenuCallback callback;} MenuAction;
static void whole_alternatives(GtkButton *b,App *a){a->issue=0;a->issue_category=-1;manage_alternatives(b,a);}
static void menu_activated(GSimpleAction *action,GVariant *parameter,gpointer data){
    (void)action;(void)parameter;MenuAction *m=data;if(!m->app->busy)m->callback(NULL,m->app);
}
static void menu_add(App *a,GMenu *menu,const char *name,const char *title,MenuCallback fn){
    GSimpleAction *action=g_simple_action_new(name,NULL);MenuAction *m=g_new(MenuAction,1);m->app=a;m->callback=fn;
    g_object_set_data_full(G_OBJECT(action),"menu-data",m,g_free);g_signal_connect(action,"activate",G_CALLBACK(menu_activated),m);
    g_action_map_add_action(G_ACTION_MAP(a->embedded?(gpointer)a->embedded_actions:(gpointer)a->window),G_ACTION(action));g_object_unref(action);
    char *detailed=g_strconcat(a->embedded?"whdget.":"win.",name,NULL);g_menu_append(menu,title,detailed);g_free(detailed);
}
static void sync_dark_mode(GtkSettings *settings,GParamSpec *spec,GtkWidget *root)
{
    gboolean dark=FALSE;
    (void)spec;
    g_object_get(settings,"gtk-application-prefer-dark-theme",&dark,NULL);
    if(dark)gtk_widget_add_css_class(root,"dark-mode");
    else gtk_widget_remove_css_class(root,"dark-mode");
}

static void activate(GtkApplication *application,gpointer data) {
    App *a=data;
    if(!a->embedded){
        if(a->window){gtk_window_present(a->window);return;}
        a->window=GTK_WINDOW(gtk_application_window_new(application));g_object_add_weak_pointer(G_OBJECT(a->window),(gpointer *)&a->window);gtk_window_set_title(a->window,"WHDGet");gtk_window_set_default_size(a->window,1180,680);
        if(g_getenv("WHDGET_SCREEN")&&g_str_has_prefix(g_getenv("WHDGET_SCREEN"),"1920"))gtk_window_set_default_size(a->window,1500,900);
    }
    GtkCssProvider *css=gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        ".whd-scope .dashboard grid button {min-height:20px;padding:1px 5px;}"
        ".whd-scope .dashboard {background-color:@theme_bg_color;color:@theme_fg_color;border-bottom:1px solid mix(@theme_bg_color,@theme_fg_color,0.18);}"
        ".whd-scope .metric {background-image:none;background-color:@theme_base_color;color:@theme_text_color;border:1px solid mix(@theme_bg_color,@theme_fg_color,0.22);border-radius:8px;padding:3px 5px;}"
        ".whd-scope .metric:hover {background-color:mix(@theme_base_color,@theme_selected_bg_color,0.16);}"
        ".whd-scope .metric.suggested-action {background-color:mix(@theme_base_color,@theme_selected_bg_color,0.22);border-color:@theme_selected_bg_color;}"
        ".whd-scope .metric-value {font-size:15px;font-weight:700;color:@theme_text_color;}"
        ".whd-scope .metric-note {font-size:11px;color:@theme_text_color;}"
        ".whd-scope .catalogue-cell {font-size:12px;font-weight:600;}"
        ".whd-scope columnview.whd-table row {min-height:20px;padding:0;}"
        ".whd-scope columnview.whd-table row cell {padding:0 3px;}"
        ".whd-scope columnview.whd-table row:nth-child(even) {background-color:alpha(@theme_fg_color,0.05);}"
        ".whd-scope columnview.whd-table row:selected, .whd-scope columnview.whd-table row:nth-child(even):selected {background-color:@theme_selected_bg_color;color:@theme_selected_fg_color;}"
        ".whd-scope columnview.whd-table row:selected .catalogue-cell {color:@theme_selected_fg_color;}"
        ".whd-scope columnview.whd-table.comfortable row {min-height:34px;}"
        ".whd-scope columnview.whd-table.comfortable row cell {padding:4px 5px;}"
        ".whd-scope columnview.whd-table.comfortable .catalogue-cell {font-size:14px;}"
        ".whd-scope .whd-sidebar {background-color:@theme_bg_color;color:@theme_fg_color;border-right:1px solid mix(@theme_bg_color,@theme_fg_color,0.18);}"
        ".whd-scope .whd-bar {background-color:@theme_bg_color;border-bottom:1px solid mix(@theme_bg_color,@theme_fg_color,0.18);}"
        ".whd-scope .current {color:#137348;font-weight:600;}"
        ".whd-scope .missing {color:#a13b40;}"
        ".whd-scope .warning {color:#8a5200;}"
        ".whd-scope.dark-mode .current {color:#87e4b1;}"
        ".whd-scope.dark-mode .missing {color:#ff999e;}"
        ".whd-scope.dark-mode .warning {color:#ffcf85;}"
        ".whd-scope .whd-footer {border-top:1px solid mix(@theme_bg_color,@theme_fg_color,0.18);}"
        ".whd-scope checkbutton.exclusion > check {min-width:0;min-height:0;padding:0;margin:0;border:0;box-shadow:none;background:transparent;-gtk-icon-size:0;opacity:0;}"
        ".whd-scope .filter-indicator {border:1px solid mix(@theme_bg_color,@theme_fg_color,0.35);border-radius:3px;background-color:@theme_base_color;color:@theme_text_color;font-weight:bold;}"
        ".whd-scope .filter-indicator.excluded {border-color:#be3e40;background:#be3e40;color:#fff;}",-1);
    gtk_style_context_add_provider_for_display(gtk_widget_get_display(GTK_WIDGET(a->window)),GTK_STYLE_PROVIDER(css),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);g_object_unref(css);
    GtkWidget *root=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    gtk_widget_add_css_class(root,"whd-scope");
    GtkSettings *appearance=gtk_widget_get_settings(GTK_WIDGET(a->window));
    if(appearance) {
        sync_dark_mode(appearance,NULL,root);
        g_signal_connect_object(appearance,"notify::gtk-application-prefer-dark-theme",
            G_CALLBACK(sync_dark_mode),root,0);
    }
    if(a->embedded){
        a->embedded_root=root;
        a->embedded_actions=g_simple_action_group_new();
        gtk_widget_insert_action_group(root,"whdget",G_ACTION_GROUP(a->embedded_actions));
    }else gtk_window_set_child(a->window,root);
    GtkWidget *header=gtk_header_bar_new();
    if(a->embedded){
        gtk_header_bar_set_show_title_buttons(GTK_HEADER_BAR(header),FALSE);
        gtk_box_append(GTK_BOX(root),header);
    }else gtk_window_set_titlebar(a->window,header);
    GtkWidget *title=gtk_label_new("WHDGet");gtk_widget_add_css_class(title,"title");gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header),title);
    GtkWidget *toggle=gtk_toggle_button_new_with_label("Filters");gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(toggle),a->prefs.sidebar_visible);gtk_header_bar_pack_start(GTK_HEADER_BAR(header),toggle); 
    g_signal_connect(toggle,"toggled",G_CALLBACK(sidebar),a);gtk_header_bar_pack_end(GTK_HEADER_BAR(header),button("Settings",G_CALLBACK(preferences),a));
    GtkWidget *tools=gtk_menu_button_new();gtk_menu_button_set_label(GTK_MENU_BUTTON(tools),"Collection");
    GMenu *menu=g_menu_new(),*review=g_menu_new(),*copies=g_menu_new(),*metadata=g_menu_new();
    menu_add(a,review,"verify","Verify all archives",full_verify);
    menu_add(a,review,"alternatives","Review alternatives in selection…",scoped_duplicates);
    menu_add(a,review,"all-alternatives","Review all installed alternatives…",whole_alternatives);
    menu_add(a,review,"issues","Review damaged / duplicate files…",cleanup_preview);
    menu_add(a,review,"excluded","Manage excluded titles…",excluded_titles);
    menu_add(a,review,"upgrades","Review optional upgrades…",update_editions);
    menu_add(a,copies,"copy-folder","Copy to another folder…",make_folder);
    menu_add(a,copies,"export-hdf","Copy to another HDF…",build_drive);
    menu_add(a,metadata,"import","Import catalogue (DAT / XML / ZIP)…",import);
    menu_add(a,metadata,"layout-preview","Preview folder layout…",layout_preview);
    g_menu_append_section(menu,NULL,G_MENU_MODEL(review));g_menu_append_section(menu,NULL,G_MENU_MODEL(copies));g_menu_append_section(menu,NULL,G_MENU_MODEL(metadata));
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(tools),G_MENU_MODEL(menu));g_object_unref(menu);g_object_unref(review);g_object_unref(copies);g_object_unref(metadata);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header),tools);
    a->actions=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);gtk_box_append(GTK_BOX(root),a->actions);
    GtkWidget *bar=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);margins(bar,6);gtk_box_append(GTK_BOX(a->actions),bar);
    a->update_catalogue=button("Update catalogue",G_CALLBACK(refresh),a);gtk_box_append(GTK_BOX(bar),a->update_catalogue);
    a->category=gtk_drop_down_new_from_strings(kinds);g_object_ref_sink(a->category);
    gtk_box_append(GTK_BOX(bar),button("Check collection",G_CALLBACK(quick_check),a));
    GtkWidget *opt=button("Download",G_CALLBACK(preview),a);g_object_set_data(G_OBJECT(opt),"optimise",GINT_TO_POINTER(1));gtk_widget_add_css_class(opt,"suggested-action");gtk_widget_set_tooltip_text(opt,"Download missing preferred archives for your selected collection. Existing files remain untouched.");gtk_box_append(GTK_BOX(bar),opt);
    GtkWidget *dest=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);margins(dest,6);gtk_box_append(GTK_BOX(a->actions),dest);
    gtk_box_append(GTK_BOX(dest),label("Destination:"));a->dest_label=label("Choose a folder or HDF");
    gtk_label_set_ellipsize(GTK_LABEL(a->dest_label),PANGO_ELLIPSIZE_MIDDLE);gtk_widget_set_hexpand(a->dest_label,TRUE);gtk_box_append(GTK_BOX(dest),a->dest_label);
    gtk_box_append(GTK_BOX(dest),button("Change…",G_CALLBACK(destination),a));a->close_hdf_button=button("Close HDF",G_CALLBACK(close_hdf),a);gtk_widget_set_visible(a->close_hdf_button,FALSE);gtk_box_append(GTK_BOX(dest),a->close_hdf_button);
    a->layout=gtk_drop_down_new_from_strings(layouts);g_object_ref_sink(a->layout);
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0);gtk_widget_set_vexpand(body,TRUE);gtk_box_append(GTK_BOX(root),body);
    a->sidebar=gtk_scrolled_window_new();gtk_widget_set_size_request(a->sidebar,190,-1);gtk_widget_add_css_class(a->sidebar,"whd-sidebar");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(a->sidebar),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);gtk_box_append(GTK_BOX(body),a->sidebar);gtk_widget_set_visible(a->sidebar,a->prefs.sidebar_visible);
    GtkWidget *filters_box=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);margins(filters_box,8);gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(a->sidebar),filters_box);
    GtkWidget *hint=label("✓ Included    ✕ Excluded");gtk_widget_set_tooltip_text(hint,"Language and TV: keep an edition if any supported value is allowed. Other filters are strict exclusions.");
    gtk_box_append(GTK_BOX(filters_box),hint);
    gtk_box_append(GTK_BOX(filters_box),button("Exclude all",G_CALLBACK(exclude_all),a));
    GtkWidget *show=button("Include all",G_CALLBACK(show_all),a);
    gtk_widget_set_tooltip_text(show,"Clear collection exclusions; temporary search, status and curated scope still apply. Reset view clears temporary search/status/issue filters.");
    gtk_box_append(GTK_BOX(filters_box),show);
    a->best_toggle=gtk_check_button_new_with_label("Prefer best edition");
    gtk_widget_set_tooltip_text(a->best_toggle,"Hide conservative version, disk and format alternatives. Keep distinct and ambiguous editions.");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(a->best_toggle),a->prefs.best_version);
    gtk_box_append(GTK_BOX(filters_box),a->best_toggle);
    const unsigned group_order[]={0,1,2,7,3,4,5,6};
    for(size_t pos=0;pos<sizeof group_order/sizeof *group_order;pos++){
        unsigned g=group_order[pos];
        GtkWidget *exp=gtk_expander_new(filter_groups[g]);gtk_expander_set_expanded(GTK_EXPANDER(exp),g<2);
        GtkWidget *opts=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);gtk_expander_set_child(GTK_EXPANDER(exp),opts);
        for(size_t i=0;i<filter_count;i++)if(filters[i].group==g){a->checks[i]=gtk_check_button_new();
            GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5),*indicator=label("✓"),*name=label(filters[i].label);
            gtk_label_set_xalign(GTK_LABEL(indicator),0.5);gtk_widget_add_css_class(indicator,"filter-indicator");
            gtk_widget_set_size_request(indicator,16,16);gtk_box_append(GTK_BOX(row),indicator);
            gtk_label_set_wrap(GTK_LABEL(name),TRUE);gtk_box_append(GTK_BOX(row),name);gtk_check_button_set_child(GTK_CHECK_BUTTON(a->checks[i]),row);
            gtk_widget_add_css_class(a->checks[i],"exclusion");g_object_set_data(G_OBJECT(a->checks[i]),"indicator",indicator);
            g_object_set_data(G_OBJECT(a->checks[i]),"filter-name",(gpointer)filters[i].label);exclusion_visual(GTK_CHECK_BUTTON(a->checks[i]));
            g_object_set_data(G_OBJECT(a->checks[i]),"index",GUINT_TO_POINTER((guint)i));g_signal_connect(a->checks[i],"toggled",G_CALLBACK(filter_changed),a);gtk_box_append(GTK_BOX(opts),a->checks[i]);}
        gtk_box_append(GTK_BOX(filters_box),exp);
    }
    GtkWidget *main=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);gtk_widget_set_hexpand(main,TRUE);gtk_box_append(GTK_BOX(body),main);
    GtkWidget *dash=gtk_box_new(GTK_ORIENTATION_VERTICAL,5);gtk_widget_add_css_class(dash,"dashboard");margins(dash,6);gtk_box_append(GTK_BOX(main),dash);
    a->profile_label=label("");gtk_widget_add_css_class(a->profile_label,"dim-label");gtk_box_append(GTK_BOX(dash),a->profile_label);
    gtk_label_set_ellipsize(GTK_LABEL(a->profile_label),PANGO_ELLIPSIZE_END);
    a->freshness=label("");gtk_label_set_ellipsize(GTK_LABEL(a->freshness),PANGO_ELLIPSIZE_END);gtk_box_append(GTK_BOX(dash),a->freshness);
    GtkWidget *grid=gtk_grid_new(),*categories=gtk_expander_new("Collection details by category");gtk_grid_set_column_spacing(GTK_GRID(grid),6);gtk_grid_set_row_spacing(GTK_GRID(grid),2);gtk_expander_set_child(GTK_EXPANDER(categories),grid);gtk_box_append(GTK_BOX(dash),categories);
    const char *heads[]={"Collection","Installed / required","Missing","Repair","Upgrades","Redundant"};
    const unsigned columns[]={MG_MISSING,MG_REPAIR,MG_BETTER,MG_EXTRA};
    for(unsigned j=0;j<6;j++)gtk_grid_attach(GTK_GRID(grid),label(heads[j]),(int)j,0,1,1);
    for(unsigned c=0;c<5;c++){
        unsigned id=management_category_issue(c);GtkWidget *name=label(category_display[c]);
        gtk_grid_attach(GTK_GRID(grid),name,0,(int)c+1,1,1);
        GtkWidget *btn=button("",G_CALLBACK(issue_clicked),a);a->metric_buttons[id]=btn;
        g_object_set_data(G_OBJECT(btn),"issue",GUINT_TO_POINTER(id));g_object_set_data(G_OBJECT(btn),"category-scope",GINT_TO_POINTER((int)c+1));
        gtk_widget_add_css_class(btn,"flat");a->metrics[id]=label("—");gtk_button_set_child(GTK_BUTTON(btn),a->metrics[id]);gtk_grid_attach(GTK_GRID(grid),btn,1,(int)c+1,1,1);
        for(unsigned j=0;j<G_N_ELEMENTS(columns);j++){
            unsigned k=columns[j];GtkWidget *b=button("—",G_CALLBACK(issue_clicked),a);a->category_counts[c][k]=b;
            gtk_widget_add_css_class(b,"flat");g_object_set_data(G_OBJECT(b),"issue",GUINT_TO_POINTER(k));g_object_set_data(G_OBJECT(b),"category-scope",GINT_TO_POINTER((int)c+1));gtk_grid_attach(GTK_GRID(grid),b,(int)j+2,(int)c+1,1,1);
        }
    }
    GtkWidget *tiles=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);gtk_box_set_homogeneous(GTK_BOX(tiles),TRUE);gtk_box_append(GTK_BOX(dash),tiles);
    const unsigned global[]={MG_MISSING,MG_REPAIR,MG_BETTER,MG_EXTRA,MG_UPDATES,MG_COPIES,MG_VERIFIED};
    for(unsigned j=0;j<G_N_ELEMENTS(global);j++){
        unsigned i=global[j];GtkWidget *tile=gtk_box_new(GTK_ORIENTATION_VERTICAL,0),*btn=button("",G_CALLBACK(issue_clicked),a);
        a->metric_buttons[i]=btn;g_object_set_data(G_OBJECT(btn),"issue",GUINT_TO_POINTER(i));gtk_widget_add_css_class(btn,"metric");
        a->metrics[i]=label("—");gtk_widget_add_css_class(a->metrics[i],"metric-value");gtk_box_append(GTK_BOX(tile),a->metrics[i]);
        a->metric_notes[i]=label("");gtk_label_set_wrap(GTK_LABEL(a->metric_notes[i]),TRUE);gtk_widget_add_css_class(a->metric_notes[i],"metric-note");gtk_box_append(GTK_BOX(tile),a->metric_notes[i]);
        gtk_button_set_child(GTK_BUTTON(btn),tile);gtk_box_append(GTK_BOX(tiles),btn);
    }
    GtkWidget *issues=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);a->issue_label=label("All collection titles");gtk_widget_set_hexpand(a->issue_label,TRUE);
    gtk_box_append(GTK_BOX(issues),a->issue_label);gtk_box_append(GTK_BOX(issues),button("Reset view",G_CALLBACK(issue_clicked),a));a->issue_action=button("Review / correct…",G_CALLBACK(fix_issues),a);gtk_box_append(GTK_BOX(issues),a->issue_action);gtk_box_append(GTK_BOX(dash),issues);
    GtkWidget *searchbar=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);margins(searchbar,6);gtk_box_append(GTK_BOX(main),searchbar);
    a->search=gtk_search_entry_new();gtk_widget_set_hexpand(a->search,TRUE);gtk_box_append(GTK_BOX(searchbar),a->search);
    const char *states[]={"All statuses","Not scanned","Missing","Installed","Wrong file size","Damaged archive","Unreadable","Duplicate","New / DAT changed","Favourites","Alternatives",NULL};
    a->status_filter=gtk_drop_down_new_from_strings(states);gtk_box_append(GTK_BOX(searchbar),a->status_filter);
    GtkWidget *lists=gtk_menu_button_new();gtk_menu_button_set_label(GTK_MENU_BUTTON(lists),"Curated lists");
    GMenu *lists_menu=g_menu_new();menu_add(a,lists_menu,"load-list","Load list…",load_list);menu_add(a,lists_menu,"edit-list","Edit list…",edit_list);menu_add(a,lists_menu,"save-list","Save list…",save_list);menu_add(a,lists_menu,"clear-list","Show all archives",clear_list);
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(lists),G_MENU_MODEL(lists_menu));g_object_unref(lists_menu);gtk_box_append(GTK_BOX(searchbar),lists);
    a->rows=g_list_store_new(GTK_TYPE_STRING_OBJECT);a->filter=gtk_custom_filter_new(matches,a,NULL);
    GtkFilterListModel *filtered=gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(a->rows)),GTK_FILTER(g_object_ref(a->filter)));
    a->sorted=gtk_sort_list_model_new(G_LIST_MODEL(filtered),NULL);a->selection=gtk_single_selection_new(G_LIST_MODEL(g_object_ref(a->sorted)));
    gtk_single_selection_set_autoselect(a->selection,FALSE);gtk_single_selection_set_can_unselect(a->selection,TRUE);
    GtkWidget *view=gtk_column_view_new(GTK_SELECTION_MODEL(g_object_ref(a->selection)));a->view=view;gtk_widget_add_css_class(view,"whd-table");GtkEventController *view_events=gtk_event_controller_legacy_new();gtk_event_controller_set_propagation_phase(view_events,GTK_PHASE_CAPTURE);g_signal_connect(view_events,"event",G_CALLBACK(cancel_view_restore),a);gtk_widget_add_controller(view,view_events);if(a->prefs.comfortable)gtk_widget_add_css_class(view,"comfortable");
    const char *cols[]={"Title","Version","Platform","Size","Status","Category"};
    for(guint i=0;i<G_N_ELEMENTS(cols);i++) {
        GtkListItemFactory *f=gtk_signal_list_item_factory_new();g_signal_connect(f,"setup",G_CALLBACK(cell_setup),a);g_signal_connect(f,"bind",G_CALLBACK(cell_bind),GUINT_TO_POINTER(i));
        GtkColumnViewColumn *col=gtk_column_view_column_new(cols[i],f);GtkCustomSorter *sort=gtk_custom_sorter_new(compare,GUINT_TO_POINTER(i),NULL);
        gtk_column_view_column_set_sorter(col,GTK_SORTER(sort));g_object_unref(sort);gtk_column_view_column_set_resizable(col,TRUE);
        gtk_column_view_column_set_expand(col,i==0);gtk_column_view_append_column(GTK_COLUMN_VIEW(view),col);
        if(i==0)gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(view),col,GTK_SORT_ASCENDING);
        g_object_unref(col);
    }
    gtk_sort_list_model_set_sorter(a->sorted,gtk_column_view_get_sorter(GTK_COLUMN_VIEW(view)));
    gtk_column_view_set_show_row_separators(GTK_COLUMN_VIEW(view),FALSE);
    GtkWidget *scroll=gtk_scrolled_window_new();gtk_widget_set_vexpand(scroll,TRUE);gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),view);gtk_box_append(GTK_BOX(main),scroll);
    a->detail=label("Select a title, or right-click for collection actions.");gtk_label_set_ellipsize(GTK_LABEL(a->detail),PANGO_ELLIPSIZE_END);margins(a->detail,6);gtk_box_append(GTK_BOX(main),a->detail);
    GtkWidget *choices=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);margins(choices,4);
    a->pin_button=button("Pin preferred",G_CALLBACK(choice_toggle),a);a->favorite_button=button("Favourite",G_CALLBACK(choice_toggle),a);
    gtk_widget_set_sensitive(a->pin_button,FALSE);gtk_widget_set_sensitive(a->favorite_button,FALSE);
    gtk_box_append(GTK_BOX(choices),a->pin_button);gtk_box_append(GTK_BOX(choices),a->favorite_button);gtk_box_append(GTK_BOX(main),choices);
    GtkWidget *footer=gtk_box_new(GTK_ORIENTATION_VERTICAL,5);gtk_widget_add_css_class(footer,"whd-footer");margins(footer,6);gtk_box_append(GTK_BOX(root),footer);
    GtkWidget *line=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);gtk_box_append(GTK_BOX(footer),line);
    a->status=label("Choose a folder or HDF, update the catalogue, and select Download.");gtk_widget_set_hexpand(a->status,TRUE);gtk_label_set_ellipsize(GTK_LABEL(a->status),PANGO_ELLIPSIZE_END);gtk_box_append(GTK_BOX(line),a->status);
    a->summary=label("0 shown · 0 in catalogue");gtk_box_append(GTK_BOX(line),a->summary);a->alternatives_button=button("0 alternatives hidden",G_CALLBACK(toggle_alternatives),a);gtk_widget_add_css_class(a->alternatives_button,"flat");gtk_widget_set_tooltip_text(a->alternatives_button,"Review hidden catalogue alternatives, installed or not");gtk_box_append(GTK_BOX(line),a->alternatives_button);gtk_widget_set_visible(a->alternatives_button,FALSE);a->cancel=button("Cancel",G_CALLBACK(cancel_work),a);gtk_box_append(GTK_BOX(line),a->cancel);gtk_widget_set_visible(a->cancel,FALSE);
    a->progress=gtk_progress_bar_new();gtk_box_append(GTK_BOX(footer),a->progress);gtk_widget_set_visible(a->progress,FALSE);
    g_signal_connect(a->search,"search-changed",G_CALLBACK(search_changed),a);g_signal_connect(a->status_filter,"notify::selected",G_CALLBACK(status_changed),a);
    g_signal_connect(a->selection,"notify::selected-item",G_CALLBACK(selection_changed),a);
    GtkEventController *keys=gtk_event_controller_key_new();g_signal_connect(keys,"key-pressed",G_CALLBACK(key),a);gtk_widget_add_controller(a->embedded?root:GTK_WIDGET(a->window),keys);
    if(!a->embedded)g_signal_connect(a->window,"close-request",G_CALLBACK(close_request),a);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(a->layout),a->prefs.layout.mode);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(a->category),a->prefs.category);
    if(a->prefs.search)gtk_editable_set_text(GTK_EDITABLE(a->search),a->prefs.search);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(a->status_filter),a->prefs.status);
    g_signal_connect(a->best_toggle,"toggled",G_CALLBACK(best_changed),a);
    set_exclusions(a,a->prefs.filters);
    destination_label(a);
    if(!a->embedded)gtk_window_present(a->window);
    if(g_getenv("WHDGET_GUI_TEST")){if(!a->embedded)g_timeout_add(100,gui_test,a);}
    else {watch_folder(a);a->reconcile_timer=g_timeout_add_seconds(10,periodic_check,a);
        if(a->destination)start_mode(a,a->destination,FALSE,FALSE,FALSE,TRUE,TRUE);else start_mode(a,NULL,FALSE,FALSE,FALSE,TRUE,TRUE);}

}
static void init_app(App *a){
    a->issue_category=-1;prefs_init(&a->prefs);
    if(!g_getenv("WHDGET_GUI_TEST")){a->prefs_path=g_build_filename(g_get_user_config_dir(),a->embedded?"dopen/whdget":"whdget","settings.ini",NULL);GError *e=NULL;g_autofree char *legacy=NULL;
        if(a->embedded&&!g_file_test(a->prefs_path,G_FILE_TEST_EXISTS)){legacy=g_build_filename(g_get_user_config_dir(),"whdget","settings.ini",NULL);if(!g_file_test(legacy,G_FILE_TEST_IS_REGULAR))g_clear_pointer(&legacy,g_free);}
        if(!prefs_load(&a->prefs,legacy?legacy:a->prefs_path,&e)){g_clear_error(&e);a->prefs.sidebar_visible=true;}if(a->prefs.destination_hdf)a->image_path=g_strdup(a->prefs.destination);else a->destination=g_strdup(a->prefs.destination);}
    a->curated=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);a->ignored=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    if(a->prefs.curated)for(size_t i=0;a->prefs.curated[i];i++)g_hash_table_add(a->curated,g_strdup(a->prefs.curated[i]));
    a->curated_active=a->prefs.curated_active;
    if(g_getenv("WHDGET_GUI_TEST"))a->prefs.filters=filter_all_mask();
    a->pins=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);a->favorites=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    if(!g_getenv("WHDGET_GUI_TEST"))state_load_choices(collection_key(a),&a->prefs.hardware,a->pins,a->favorites,a->ignored);
    neutral_preferences(a);
    if(a->embedded&&a->destination&&dopen_managed_folder(a->destination))
        g_clear_pointer(&a->destination,g_free);
}
#ifdef DOPEN_COMPONENT
static App *embedded;
G_MODULE_EXPORT GtkWidget *dopen_collection_v1_create(GtkWindow *window){
    if(embedded||curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)return NULL;
    embedded=g_new0(App,1);
    embedded->embedded=TRUE;
    embedded->window=window;
    embedded->app=gtk_window_get_application(window);
    init_app(embedded);
    activate(embedded->app,embedded);
    return embedded->embedded_root;
}
G_MODULE_EXPORT void dopen_collection_v1_open_partition(const char *path,const char *partition){
    if(!embedded)return;
    if(embedded->busy||embedded->hdf||embedded->native_dialog){
        message(embedded,GTK_MESSAGE_INFO,"Games & demos destination busy","Finish the current operation and close its HDF before choosing another drive.");
        return;
    }
    confirm_hdf_selected(embedded,path,FALSE,partition);
}
G_MODULE_EXPORT char *dopen_collection_v1_mount_status(void){
    if(!embedded||!embedded->hdf)return NULL;
    return g_strdup_printf("Games & demos: %s · %s · %s",embedded->image_path,
        embedded->partition_label?embedded->partition_label:"Partition 1",
        embedded->busy?"Busy — wait before closing":!hdf_session_check(embedded->hdf)?"Disconnected — close and check image":"Read & write — Close HDF in Games & demos");
}
G_MODULE_EXPORT gboolean dopen_collection_v1_can_close(void){
    if(!embedded)return TRUE;
    if(embedded->busy||embedded->hdf||embedded->native_dialog){
        message(embedded,GTK_MESSAGE_WARNING,"Collection operation still open","Finish or cancel the WHDGet operation and close its HDF before quitting Directory Open.");
        return FALSE;
    }
    save_settings(embedded);
    return TRUE;
}
#else
int main(int argc,char **argv) {
    setlocale(LC_ALL,"");bindtextdomain("whdget","/usr/share/locale");bind_textdomain_codeset("whdget","UTF-8");textdomain("whdget");
    if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)return 1;
    App a={0};init_app(&a);
    a.app=gtk_application_new("uk.co.dasportal.WHDGet",G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(a.app,"activate",G_CALLBACK(activate),&a);
    int rc=g_application_run(G_APPLICATION(a.app),argc,argv);
    g_clear_object(&a.category);g_clear_object(&a.layout);g_clear_object(&a.selection);g_clear_object(&a.sorted);g_clear_object(&a.filter);g_clear_object(&a.rows);
    if(a.reconcile_timer)g_source_remove(a.reconcile_timer);
    if(a.monitor){g_file_monitor_cancel(a.monitor);g_clear_object(&a.monitor);}
    g_object_unref(a.app);g_hash_table_unref(a.curated);g_hash_table_unref(a.ignored);g_free(a.issue_flags);g_hash_table_unref(a.pins);g_hash_table_unref(a.favorites);core_clear(&a.catalogue);g_free(a.source);g_free(a.destination);g_free(a.image_path);g_free(a.partition_key);g_free(a.partition_label);hdf_session_free(a.hdf);g_free(a.kind);g_free(a.prefs_path);prefs_clear(&a.prefs);g_free(a.username);g_free(a.password);curl_global_cleanup();return rc;
}

#endif
