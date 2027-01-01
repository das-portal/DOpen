#include "prefs.h"
#include "source.h"
#include "filters.h"
#include <glib/gstdio.h>
#include <string.h>
void prefs_default_sources(Preferences *p){
    for(unsigned i=0;i<CATEGORY_COUNT;i++){
        g_free(p->dat[i]);g_free(p->archives[i]);p->dat[i]=g_strdup(WHDGET_DEFAULT_DAT);
        p->archives[i]=g_strdup(whdget_default_archives(i));p->nested[i]=true;
    }
}
void prefs_init(Preferences *p){memset(p,0,sizeof *p);layout_defaults(&p->layout);p->filters=0;p->hardware=(BestOptions){BEST_EXPANDED,2048,131072};prefs_default_sources(p);}
void prefs_clear(Preferences *p){g_free(p->destination);g_free(p->search);g_strfreev(p->recent);g_strfreev(p->curated);g_free(p->refresh_error);for(unsigned i=0;i<CATEGORY_COUNT;i++){g_free(p->dat[i]);g_free(p->archives[i]);}memset(p,0,sizeof *p);}
gboolean prefs_load(Preferences *out,const char *path,GError **error){
    GKeyFile *k=g_key_file_new();if(!g_key_file_load_from_file(k,path,G_KEY_FILE_NONE,error)){g_key_file_unref(k);return FALSE;}
    Preferences p;prefs_init(&p);p.setup_done=true;p.hardware_chosen=true;p.filters=filter_all_mask();
    guint64 mode=g_key_file_get_uint64(k,"Layout","mode",NULL),limit=g_key_file_get_uint64(k,"Layout","cap",NULL);
    if(mode<=LAYOUT_CATEGORY_ALPHA&&g_key_file_has_key(k,"Layout","mode",NULL))p.layout.mode=(unsigned)mode;
    if(limit<=100000)p.layout.folder_cap=(unsigned)limit;
    p.layout.split_languages=g_key_file_get_boolean(k,"Layout","languages",NULL);
    p.destination=g_key_file_get_string(k,"Collection","destination",NULL);
    p.destination_hdf=g_key_file_get_boolean(k,"Collection","destination_hdf",NULL);
    p.manual_checks=g_key_file_get_boolean(k,"View","manual_checks",NULL);
    p.search=g_key_file_get_string(k,"View","search",NULL);
    /* Old inclusion masks are not safe to reinterpret. Start excluded
       on migration, keeping all other view and collection preferences. */
    GError *filter_error=NULL;
    guint64 excluded=g_key_file_get_uint64(k,"View","exclusions",&filter_error);
    if(!filter_error)p.filters=excluded&filter_all_mask();
    g_clear_error(&filter_error);
    p.best_version=g_key_file_get_boolean(k,"View","best_version",NULL);
    p.comfortable=g_key_file_get_boolean(k,"View","comfortable",NULL);
    p.sidebar_visible=g_key_file_has_key(k,"View","sidebar_visible",NULL)?g_key_file_get_boolean(k,"View","sidebar_visible",NULL):true;
    guint64 profile=g_key_file_get_uint64(k,"Hardware","profile",NULL),chip=g_key_file_get_uint64(k,"Hardware","chip",NULL),fast=g_key_file_get_uint64(k,"Hardware","fast",NULL);
    if(profile<=BEST_CLASSIC)p.hardware.profile=(unsigned)profile;
    if(chip>=128&&chip<=2048)p.hardware.chip_kib=(unsigned)chip;
    if(g_key_file_has_key(k,"Hardware","fast",NULL)&&fast<=2097152)p.hardware.fast_kib=(unsigned)fast;
    p.recent=g_key_file_get_string_list(k,"Collection","recent",NULL,NULL);
    p.curated=g_key_file_get_string_list(k,"Collection","curated",NULL,NULL);
    p.curated_active=g_key_file_get_boolean(k,"Collection","curated_active",NULL);
    p.refresh_error=g_key_file_get_string(k,"Collection","refresh_error",NULL);
    if(g_key_file_has_key(k,"Hardware","chosen",NULL))p.hardware_chosen=g_key_file_get_boolean(k,"Hardware","chosen",NULL);
    if(g_key_file_has_key(k,"Collection","setup_done",NULL))p.setup_done=g_key_file_get_boolean(k,"Collection","setup_done",NULL);
    guint64 status=g_key_file_get_uint64(k,"View","status",NULL),category=g_key_file_get_uint64(k,"View","category",NULL);
    if(status<=10)p.status=(unsigned)status;
    if(category<CATEGORY_COUNT)p.category=(unsigned)category;
    bool configured=false;
    for(unsigned i=0;i<CATEGORY_COUNT;i++){
        char group[16];g_snprintf(group,sizeof group,"Category%u",i);
        char *folder=g_key_file_get_string(k,group,"folder",NULL);
        if(folder&&strlen(folder)<sizeof p.layout.folders[i]&&layout_component(folder))g_strlcpy(p.layout.folders[i],folder,sizeof p.layout.folders[i]);
        g_free(folder);g_free(p.dat[i]);g_free(p.archives[i]);p.dat[i]=g_key_file_get_string(k,group,"dat",NULL);p.archives[i]=g_key_file_get_string(k,group,"archives",NULL);
        if((p.dat[i]&&*p.dat[i])||(p.archives[i]&&*p.archives[i]))configured=true;
        p.nested[i]=g_key_file_has_key(k,group,"nested",NULL)?g_key_file_get_boolean(k,group,"nested",NULL):!g_strcmp0(p.archives[i],whdget_default_archives(i));
    }
    if(!configured&&!g_key_file_get_boolean(k,"Sources","initialized",NULL))prefs_default_sources(&p);
    g_key_file_unref(k);prefs_clear(out);*out=p;return TRUE;
}
gboolean prefs_save(const Preferences *p,const char *path,GError **error){
    GKeyFile *k=g_key_file_new();
    g_key_file_set_boolean(k,"Sources","initialized",TRUE);
    g_key_file_set_boolean(k,"Collection","setup_done",p->setup_done);
    g_key_file_set_boolean(k,"Hardware","chosen",p->hardware_chosen);
    g_key_file_set_boolean(k,"Collection","curated_active",p->curated_active);
    if(p->curated)g_key_file_set_string_list(k,"Collection","curated",(const gchar *const*)p->curated,g_strv_length(p->curated));
    if(p->refresh_error)g_key_file_set_string(k,"Collection","refresh_error",p->refresh_error);
    g_key_file_set_uint64(k,"Layout","mode",p->layout.mode);g_key_file_set_uint64(k,"Layout","cap",p->layout.folder_cap);
    g_key_file_set_boolean(k,"Layout","languages",p->layout.split_languages);
    if(p->destination)g_key_file_set_string(k,"Collection","destination",p->destination);
    g_key_file_set_boolean(k,"Collection","destination_hdf",p->destination_hdf);
    g_key_file_set_boolean(k,"View","manual_checks",p->manual_checks);
    if(p->search)g_key_file_set_string(k,"View","search",p->search);
    if(p->recent)g_key_file_set_string_list(k,"Collection","recent",(const gchar *const*)p->recent,g_strv_length(p->recent));
    g_key_file_set_boolean(k,"View","comfortable",p->comfortable);
    g_key_file_set_boolean(k,"View","sidebar_visible",p->sidebar_visible);
    g_key_file_set_uint64(k,"Hardware","profile",p->hardware.profile);
    g_key_file_set_uint64(k,"Hardware","chip",p->hardware.chip_kib);
    g_key_file_set_uint64(k,"Hardware","fast",p->hardware.fast_kib);
    g_key_file_set_boolean(k,"View","best_version",p->best_version);g_key_file_set_uint64(k,"View","exclusions",p->filters&filter_all_mask());g_key_file_set_uint64(k,"View","status",p->status);g_key_file_set_uint64(k,"View","category",p->category);
    for(unsigned i=0;i<CATEGORY_COUNT;i++){
        char group[16];g_snprintf(group,sizeof group,"Category%u",i);
        g_key_file_set_string(k,group,"folder",p->layout.folders[i]);
        if(p->dat[i])g_key_file_set_string(k,group,"dat",p->dat[i]);
        if(p->archives[i])g_key_file_set_string(k,group,"archives",p->archives[i]);
        g_key_file_set_boolean(k,group,"nested",p->nested[i]);
    }
    gsize n;char *data=g_key_file_to_data(k,&n,NULL);char *parent=g_path_get_dirname(path);
    gboolean ok=g_mkdir_with_parents(parent,0700)==0;
    if(!ok)g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_FAILED,"Cannot create settings directory");
    else ok=g_file_set_contents_full(path,data,(gssize)n,G_FILE_SET_CONTENTS_CONSISTENT|G_FILE_SET_CONTENTS_DURABLE,0600,error);
    g_free(parent);g_free(data);g_key_file_unref(k);return ok;
}
