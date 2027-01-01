#define _POSIX_C_SOURCE 200809L
#include "state.h"
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <string.h>

char *state_path(const char *root,const char *suffix){
    char *id=g_compute_checksum_for_string(G_CHECKSUM_SHA256,root?root:"default",-1);
    char *dir=g_build_filename(!strcmp(suffix,".ini")?g_get_user_config_dir():g_get_user_cache_dir(),"whdget","collections",NULL);
    char *name=g_strconcat(id,suffix,NULL),*path=g_build_filename(dir,name,NULL);
    g_free(id);g_free(dir);g_free(name);return path;
}
/* Only use a real metadata directory directly beneath the selected root.
 * Never treat an unmounted/replaced volume as the previously scanned one. */
static char *portable(const char *root,const Catalogue *c,gboolean create){
    if(!root||root[0]!='/'||!strcmp(root,"/"))return NULL;
    struct stat st;if(lstat(root,&st)<0||!S_ISDIR(st.st_mode))return NULL;
    if(create&&(!c||!c->scan_root||strcmp(c->scan_root,root)||c->root_dev!=(uint64_t)st.st_dev||c->root_ino!=(uint64_t)st.st_ino))return NULL;
    char *dir=g_build_filename(root,".whdget",NULL);
    if(create&&g_mkdir(dir,0700)<0){/* existing real directory is OK */}
    if(lstat(dir,&st)<0||!S_ISDIR(st.st_mode)){g_free(dir);return NULL;}
    char *path=g_build_filename(dir,"inventory-v1.xml",NULL);g_free(dir);return path;
}
int state_load(Catalogue *c,const char *root,const CoreJob *job){
    char *host=state_path(root,".xml"),*disk=portable(root,NULL,FALSE);
    /* Host cache may have newer DAT metadata after a failed portable write.
     * Use the newest snapshot, falling back to the other if invalid. */
    struct stat h,d;bool prefer_disk=disk&&lstat(disk,&d)==0&&S_ISREG(d.st_mode)&&
        (lstat(host,&h)<0||d.st_mtim.tv_sec>h.st_mtim.tv_sec||
         (d.st_mtim.tv_sec==h.st_mtim.tv_sec&&d.st_mtim.tv_nsec>h.st_mtim.tv_nsec));
    const char *first=prefer_disk?disk:host,*second=prefer_disk?host:disk;
    int rc=core_snapshot_load(c,first,root,job);
    if(rc<0&&second&&(!job||!job->cancel||!job->cancel(job->data)))rc=core_snapshot_load(c,second,root,job);
    g_free(host);g_free(disk);return rc;
}
int state_load_hdf(Catalogue *c,const char *image,const char *mount,const CoreJob *job){
    char *host=state_path(image,".xml");int rc=core_snapshot_load(c,host,mount,job);g_free(host);return rc;
}
int state_save(const Catalogue *c,const char *root){
    char *host=state_path(root,".xml"),*parent=g_path_get_dirname(host);
    int rc=g_mkdir_with_parents(parent,0700)==0?core_snapshot_save(c,host):-1;
    char *disk=portable(root,c,TRUE);
    if(disk&&core_snapshot_save(c,disk)==0)rc=0;
    g_free(disk);g_free(parent);g_free(host);return rc;
}
static char *portable_choices(const char *root,const Catalogue *c,gboolean create){
    char *inventory=portable(root,c,create);if(!inventory)return NULL;
    char *dir=g_path_get_dirname(inventory),*file=g_build_filename(dir,"choices.ini",NULL);
    g_free(inventory);g_free(dir);return file;
}
static void load_set(GKeyFile *k,const char *key,GHashTable *set){
    char **v=g_key_file_get_string_list(k,"Choices",key,NULL,NULL);
    if(v)for(size_t i=0;v[i];i++)if(strlen(v[i])<=270)g_hash_table_add(set,g_strdup(v[i]));
    g_strfreev(v);
}
void state_load_choices(const char *root,BestOptions *o,GHashTable *pins,GHashTable *favorites,GHashTable *ignored){
    g_hash_table_remove_all(pins);g_hash_table_remove_all(favorites);g_hash_table_remove_all(ignored);
    char *file=state_path(root,".ini"),*disk=portable_choices(root,NULL,FALSE);GKeyFile *k=g_key_file_new();
    struct stat d,h;bool disk_ok=disk&&lstat(disk,&d)==0&&S_ISREG(d.st_mode);
    bool newer=disk_ok&&(lstat(file,&h)<0||d.st_mtim.tv_sec>h.st_mtim.tv_sec||
         (d.st_mtim.tv_sec==h.st_mtim.tv_sec&&d.st_mtim.tv_nsec>h.st_mtim.tv_nsec));
    bool ok=g_key_file_load_from_file(k,newer?disk:file,G_KEY_FILE_NONE,NULL);
    if(!ok&&disk_ok&&!newer)ok=g_key_file_load_from_file(k,disk,G_KEY_FILE_NONE,NULL);
    if(!ok&&newer)ok=g_key_file_load_from_file(k,file,G_KEY_FILE_NONE,NULL);
    if(ok){
        guint64 p=g_key_file_get_uint64(k,"Hardware","profile",NULL),c=g_key_file_get_uint64(k,"Hardware","chip",NULL),f=g_key_file_get_uint64(k,"Hardware","fast",NULL);
        if(p<=BEST_CLASSIC&&c>=128&&c<=2048&&f<=2097152)*o=(BestOptions){(unsigned)p,(unsigned)c,(unsigned)f};
        load_set(k,"preferred",pins);load_set(k,"favorites",favorites);load_set(k,"ignored",ignored);
    }
    g_key_file_unref(k);g_free(file);g_free(disk);
}
static void save_set(GKeyFile *k,const char *key,GHashTable *set){
    guint n=0;gpointer *items=g_hash_table_get_keys_as_array(set,&n);
    g_key_file_set_string_list(k,"Choices",key,(const gchar *const*)items,n);g_free(items);
}
gboolean state_save_choices(const char *root,const Catalogue *c,const BestOptions *o,GHashTable *pins,GHashTable *favorites,GHashTable *ignored){
    char *file=state_path(root,".ini"),*dir=g_path_get_dirname(file);
    GKeyFile *k=g_key_file_new();
    g_key_file_set_uint64(k,"Hardware","profile",o->profile);g_key_file_set_uint64(k,"Hardware","chip",o->chip_kib);g_key_file_set_uint64(k,"Hardware","fast",o->fast_kib);
    save_set(k,"preferred",pins);save_set(k,"favorites",favorites);save_set(k,"ignored",ignored);
    gsize n;char *data=g_key_file_to_data(k,&n,NULL);
    gboolean ok=g_mkdir_with_parents(dir,0700)==0&&g_file_set_contents_full(file,data,(gssize)n,G_FILE_SET_CONTENTS_CONSISTENT|G_FILE_SET_CONTENTS_DURABLE,0600,NULL);
    char *disk=portable_choices(root,c,TRUE);
    if(disk&&g_file_set_contents_full(disk,data,(gssize)n,G_FILE_SET_CONTENTS_CONSISTENT|G_FILE_SET_CONTENTS_DURABLE,0600,NULL))ok=TRUE;
    g_free(disk);g_key_file_unref(k);g_free(data);g_free(file);g_free(dir);return ok;
}
