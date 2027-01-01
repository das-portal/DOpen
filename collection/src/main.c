#include "core.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
static void print_rows(const Catalogue *c,const char *cat,bool scan) {
    for(size_t i=0;i<c->len;i++){const Record *r=&c->records[i];printf("%s\t%s\t%"PRIu64"\t%08"PRIx32,cat,r->name,r->size,r->crc); if(scan) printf("\t%s",core_status(r->status));puts("");}
}
static void plan(const Catalogue *c,const char *cat,bool alpha) {
    for(size_t i=0;i<c->len;i++) {
        const Record *r=&c->records[i];char path[512];
        if(core_plan_path(r,cat,alpha,path,sizeof path)!=1)continue;
        printf("%s",path);
        printf("\t%"PRIu64"\t%08"PRIx32"\t%s\n",r->size,r->crc,core_status(r->status));
    }
}
static void usage(void){
    fputs("WHDGet development core\n  whdget catalogue DAT_OR_ZIP [CATEGORY]\n  whdget scan DAT_OR_ZIP COLLECTION [CATEGORY]\n  whdget plan DAT_OR_ZIP COLLECTION flat|alphabetical [CATEGORY]\n",stderr);
}
int main(int argc,char **argv) {
    if(argc==2&&!strcmp(argv[1],"--version")){puts("WHDGet 0.6.0-dev1");return 0;}
    if(argc<3){usage();return 2;}
    bool cat=!strcmp(argv[1],"catalogue"),scan=!strcmp(argv[1],"scan"),preview=!strcmp(argv[1],"plan");
    int expected=cat?3:scan?4:preview?5:0;
    if(!expected||(argc!=expected&&argc!=expected+1)){usage();return 2;}
    const char *kind=argc==expected+1?argv[expected]:"Games";
    if(!core_category(kind)||(preview&&strcmp(argv[4],"flat")&&strcmp(argv[4],"alphabetical"))){usage();return 2;}
    Catalogue c={0};int rc=core_load(&c,argv[2],NULL);
    if(rc==0&&(scan||preview))rc=core_scan(&c,argv[3],NULL);
    if(rc==0){if(preview)plan(&c,kind,!strcmp(argv[4],"alphabetical"));else print_rows(&c,kind,scan);}
    if(rc<0)fprintf(stderr,"WHDGet: %s\n",core_error());
    core_clear(&c);return rc==0?0:1;
}
