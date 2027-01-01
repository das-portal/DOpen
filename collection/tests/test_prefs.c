#include "prefs.h"
#include "source.h"
#include "filters.h"
#include <glib/gstdio.h>
#include <assert.h>
int main(void){
    GError *e=NULL;char *dir=g_dir_make_tmp("whdget-prefs-XXXXXX",&e);assert(dir&&!e);
    char *path=g_build_filename(dir,"settings.ini",NULL);
    Preferences a,b;prefs_init(&a);prefs_init(&b);
    assert(a.filters==0&&b.filters==0&&!a.setup_done&&!a.best_version&&!a.sidebar_visible);a.setup_done=true;a.refresh_error=g_strdup("Magazines: failed");a.curated=g_strsplit("one.lha:two.lha",":",-1);a.curated_active=true;
    a.destination=g_strdup("/test/volume");a.layout.mode=LAYOUT_FLAT;a.layout.folder_cap=254;a.layout.split_languages=true;
    a.filters=UINT64_C(1)<<59;a.best_version=true;a.search=g_strdup("test");a.category=3;a.hardware=(BestOptions){BEST_CLASSIC,512,4096};a.comfortable=true;a.recent=g_strsplit("/one:/two",":",-1);
    assert(!g_strcmp0(a.dat[0],WHDGET_DEFAULT_DAT)&&a.nested[0]);
    assert(!g_strcmp0(a.archives[2],whdget_default_archives(2)));
    g_free(a.dat[3]);a.nested[3]=false;a.dat[3]=g_strdup("https://example.invalid/demos.dat");g_strlcpy(a.layout.folders[0],"My Games",sizeof a.layout.folders[0]);
    assert(prefs_save(&a,path,&e));assert(prefs_load(&b,path,&e));
    assert(b.setup_done&&b.curated_active&&!g_strcmp0(b.curated[1],"two.lha")&&!g_strcmp0(b.refresh_error,"Magazines: failed"));
    assert(b.layout.mode==LAYOUT_FLAT&&b.layout.folder_cap==254&&b.layout.split_languages);
    assert(!g_strcmp0(a.destination,b.destination)&&a.filters==b.filters&&b.best_version&&b.category==3);
    assert(!g_strcmp0(a.dat[3],b.dat[3])&&!g_strcmp0(a.layout.folders[0],b.layout.folders[0]));
    assert(!b.nested[3]&&b.nested[0]);
    assert(b.hardware.profile==BEST_CLASSIC&&b.hardware.chip_kib==512&&b.hardware.fast_kib==4096&&b.comfortable&&!b.sidebar_visible&&!g_strcmp0(b.recent[1],"/two"));
    assert(g_file_set_contents(path,"[Collection]\ndestination=/old\n",-1,&e));
    assert(prefs_load(&b,path,&e)&&b.nested[0]&&b.sidebar_visible&&!g_strcmp0(b.destination,"/old")&&b.filters==filter_all_mask());
    assert(g_file_set_contents(path,"[View]\nfilters=0\nsearch=old query\n[Collection]\ndestination=/old\n",-1,&e));
    assert(prefs_load(&b,path,&e)&&b.filters==filter_all_mask()&&!g_strcmp0(b.search,"old query")&&!g_strcmp0(b.destination,"/old"));
    a.filters=0;assert(prefs_save(&a,path,&e)&&prefs_load(&b,path,&e)&&b.filters==0);
    assert(g_file_set_contents(path,"[Category0]\ndat=https://example.invalid/custom.dat\n",-1,&e));
    assert(prefs_load(&b,path,&e)&&!b.nested[0]&&!b.dat[1]);
    assert(!g_strcmp0(b.dat[0],"https://example.invalid/custom.dat"));
    prefs_clear(&a);prefs_clear(&b);g_unlink(path);g_rmdir(dir);g_free(path);g_free(dir);return 0;
}
