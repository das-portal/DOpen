#define _POSIX_C_SOURCE 200809L
#include "layout.h"
#include "filters.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
const char *const category_names[CATEGORY_COUNT]={"Games","Demos","Beta Games","Beta Demos","Magazines"};
void layout_defaults(Layout *l) {
    memset(l,0,sizeof *l);l->mode=LAYOUT_CATEGORY;
    for(unsigned i=0;i<CATEGORY_COUNT;i++)snprintf(l->folders[i],sizeof l->folders[i],"%s",category_names[i]);
}
int layout_category(const char *name) {
    for(int i=0;i<CATEGORY_COUNT;i++)if(!strcmp(category_names[i],name))return i;
    return -1;
}
bool layout_component(const char *s) {
    if(!s||!*s||strlen(s)>255||!strcmp(s,".")||!strcmp(s,".."))return false;
    for(const unsigned char *p=(const unsigned char*)s;*p;p++)if(*p<32||*p==127||strchr("/\\:",*p))return false;
    return true;
}
void layout_clear(PathPlan *p){for(size_t i=0;i<p->len;i++)free(p->paths[i]);free(p->paths);*p=(PathPlan){0};}
typedef struct {size_t index; const char *name; char base[160];} Entry;
static int cmp(const void *x,const void *y){const Entry *a=x,*b=y;int n=strcasecmp(a->base,b->base);if(n)return n;return strcasecmp(a->name,b->name);}
static int error(char *out,size_t n,const char *msg){if(n)snprintf(out,n,"%s",msg);return -1;}
static bool append(char *out,size_t n,const char *part){
    size_t used=strlen(out);int wrote=snprintf(out+used,n-used,"%s%s",used?"/":"",part);return wrote>=0&&(size_t)wrote<n-used;
}
static const char *language(const Catalogue *c,const Record *r) {
    uint64_t tags=filter_tags_mode(r->name,category_names[r->category],!c->loaded_mask||(c->inferred_mask&(1u<<r->category))!=0);
    for(size_t i=0;i<filter_count;i++)if(filters[i].group==6&&(tags&(UINT64_C(1)<<i))&&!strcmp(filters[i].label,"Multi"))return "Multi";
    for(size_t i=0;i<filter_count;i++)if(filters[i].group==6&&(tags&(UINT64_C(1)<<i))&&strcmp(filters[i].label,"English"))return filters[i].label;
    return NULL;
}
int layout_build(PathPlan *out,const Catalogue *c,const Layout *l,char *err,size_t cap) {
    if(l->mode>LAYOUT_CATEGORY_ALPHA||l->folder_cap>100000)return error(err,cap,"Invalid layout settings");
    for(unsigned i=0;i<CATEGORY_COUNT;i++)if(!layout_component(l->folders[i]))return error(err,cap,"Invalid category folder");
    Entry *entries=calloc(c->len?c->len:1,sizeof *entries);PathPlan staged={0};
    staged.paths=calloc(c->len?c->len:1,sizeof *staged.paths);staged.len=c->len;
    if(!entries||!staged.paths){free(entries);free(staged.paths);return error(err,cap,"Out of memory");}
    const char *failure="Invalid archive name or category";
    for(size_t i=0;i<c->len;i++){
        const Record *r=&c->records[i];Entry *e=&entries[i];e->index=i;e->name=r->name;
        if(!layout_component(r->name)||r->category>=CATEGORY_COUNT)goto fail;
        if(l->mode>=LAYOUT_CATEGORY&&!append(e->base,sizeof e->base,l->folders[r->category]))goto fail;
        const char *lang=l->split_languages?language(c,r):NULL;if(lang&&!append(e->base,sizeof e->base,lang))goto fail;
        if(l->mode==LAYOUT_ALPHA||l->mode==LAYOUT_CATEGORY_ALPHA){unsigned char ch=(unsigned char)r->name[0];char alpha[2]={(char)toupper(ch),0};
            if(!append(e->base,sizeof e->base,ch<128&&isalpha(ch)?alpha:"0-9"))goto fail;}
    }
    qsort(entries,c->len,sizeof *entries,cmp);
    size_t in_group=0;
    for(size_t i=0;i<c->len;i++){
        Entry *e=&entries[i];
        if(i&&!strcasecmp(e->base,entries[i-1].base)){
            if(!strcasecmp(e->name,entries[i-1].name)){failure="Case-insensitive output name collision";goto fail;}
            ++in_group;
        }else in_group=0;
        char path[512];snprintf(path,sizeof path,"%s",e->base);
        if(l->folder_cap){char bucket[32];snprintf(bucket,sizeof bucket,"%zu",in_group/l->folder_cap+1);if(!append(path,sizeof path,bucket))goto fail;}
        if(!append(path,sizeof path,e->name))goto fail;
        staged.paths[e->index]=strdup(path);if(!staged.paths[e->index]){failure="Out of memory";goto fail;}
    }
    free(entries);layout_clear(out);*out=staged;return 0;
fail:
    free(entries);layout_clear(&staged);return error(err,cap,failure);
}
