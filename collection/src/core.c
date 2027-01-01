#define _XOPEN_SOURCE 700
#include <archive.h>
#include <archive_entry.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <zlib.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

#define LIMIT (64u*1024u*1024u)
#define MAX_RECORDS 250000u
#include "core.h"

/* Each operation owns its catalogue; callback state is thread-local because nftw
 * has no user-data argument. No UI state is accessed from this module. */
static _Thread_local Catalogue *scanning;
static _Thread_local const Catalogue *previous_scan;
static _Thread_local int scan_failed;
static _Thread_local size_t scanned_matches;
static _Thread_local const CoreJob *job;
static _Thread_local char error_text[256];
const char *core_error(void) { return error_text; }
static int fail(const char *msg) {
    snprintf(error_text,sizeof error_text,"%s",msg);
    return -1;
}
static bool cancelled(void) { return job && job->cancel && job->cancel(job->data); }
static void progress(size_t count) { if(job && job->progress) job->progress(count,job->data); }
static void clear_unknown(Catalogue *c){for(size_t i=0;i<c->unknown_len;i++)free(c->unknown[i]);free(c->unknown);c->unknown=NULL;c->unknown_len=c->unknown_cap=0;}
void core_clear(Catalogue *c) {
    for(size_t i=0;i<c->len;i++){free(c->records[i].name);free(c->records[i].local_path);free(c->records[i].remote_folder);}
    free(c->records);free(c->scan_root);clear_unknown(c);memset(c,0,sizeof *c);
}
int core_clone(Catalogue *out,const Catalogue *src) {
    Catalogue copy={0};
    if(src->len) {
        copy.records=calloc(src->len,sizeof *copy.records);
        if(!copy.records) return fail("allocation failed");
        copy.cap=src->len;
        for(size_t i=0;i<src->len;i++) {
            copy.records[i]=src->records[i];
            copy.records[i].name=strdup(src->records[i].name);
            copy.records[i].local_path=src->records[i].local_path?strdup(src->records[i].local_path):NULL;
            copy.records[i].remote_folder=src->records[i].remote_folder?strdup(src->records[i].remote_folder):NULL;
            copy.len++;
            if(!copy.records[i].name||(src->records[i].local_path&&!copy.records[i].local_path)||(src->records[i].remote_folder&&!copy.records[i].remote_folder)){core_clear(&copy);return fail("allocation failed");}
        }
    }
    if(src->unknown_len){
        copy.unknown=calloc(src->unknown_len,sizeof *copy.unknown);
        if(!copy.unknown){core_clear(&copy);return fail("allocation failed");}
        copy.unknown_cap=src->unknown_len;
        for(size_t i=0;i<src->unknown_len;i++){
            copy.unknown[i]=strdup(src->unknown[i]);if(!copy.unknown[i]){core_clear(&copy);return fail("allocation failed");}
            copy.unknown_len++;
        }
    }
    copy.root_dev=src->root_dev;copy.root_ino=src->root_ino;copy.scan_time=src->scan_time;
    copy.reused=src->reused;copy.checked=src->checked;copy.loaded_mask=src->loaded_mask;copy.inferred_mask=src->inferred_mask;copy.refreshed_at=src->refreshed_at;
    if(src->scan_root){copy.scan_root=strdup(src->scan_root);if(!copy.scan_root){core_clear(&copy);return fail("allocation failed");}}
    core_clear(out);*out=copy;return 0;
}
static bool safe_name(const char *s) {
    if (!s || !*s || strlen(s)>255 || !strcmp(s,".") || !strcmp(s,"..")) return false;
    for(const unsigned char *p=(const unsigned char*)s;*p;p++) if(*p<32||*p==127||*p=='/'||*p=='\\'||*p==':') return false;
    return true;
}
static int digits(const char *s, unsigned base, uint64_t *out) {
    if(!s||!*s) return -1;
    uint64_t n=0;
    for(const unsigned char *p=(const unsigned char*)s;*p;p++) {
        unsigned d;
        if(*p>='0' && *p<='9') d=(unsigned)(*p-'0');
        else if(*p>='a' && *p<='f') d=(unsigned)(*p-'a'+10);
        else if(*p>='A' && *p<='F') d=(unsigned)(*p-'A'+10);
        else return -1;
        if(d>=base||n>(UINT64_MAX-d)/base) return -1;
        n=n*base+d;
    }
    *out=n; return 0;
}
static int add_record(Catalogue *c, xmlNode *node,const char *folder) {
    if(cancelled()) return fail("cancelled");
    xmlChar *name=xmlGetProp(node,BAD_CAST "name"), *size=xmlGetProp(node,BAD_CAST "size"), *crc=xmlGetProp(node,BAD_CAST "crc");
    uint64_t sz=0, ck=0; int result=-1;
    if(!safe_name((char*)name)||digits((char*)size,10,&sz)<0||!crc||strlen((char*)crc)!=8||digits((char*)crc,16,&ck)<0||ck>UINT32_MAX) {
        fail("invalid ROM name, size or CRC"); goto out;
    }
    if(c->len>=MAX_RECORDS) { fail("catalogue record limit exceeded"); goto out; }
    if(c->len==c->cap) {
        size_t cap=c->cap?c->cap*2:128;
        Record *r=realloc(c->records,cap*sizeof *r);
        if(!r) { fail("allocation failed"); goto out; }
        c->records=r;c->cap=cap;
    }
    char *copy=strdup((char*)name);
    if(!copy) { fail("allocation failed"); goto out; }
    char *remote=safe_name(folder)?strdup(folder):NULL;
    if(safe_name(folder)&&!remote){free(copy);fail("allocation failed");goto out;}
    c->records[c->len++]=(Record){.name=copy,.remote_folder=remote,.size=sz,.crc=(uint32_t)ck};
    if(c->len%128==0)progress(c->len);
    result=0;
out:
    xmlFree(name);xmlFree(size);xmlFree(crc);return result;
}
static int parse_xml(Catalogue *c,const char *data,size_t len) {
    xmlDoc *doc=xmlReadMemory(data,(int)len,"catalogue.xml",NULL,XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING);
    if(!doc) return fail("invalid XML");
    xmlNode *root=xmlDocGetRootElement(doc); int rc=0; size_t before=c->len;
    if(!root||xmlStrcmp(root->name,BAD_CAST "datafile")) rc=fail("expected a datafile root");
    /* Declared external DTD is never loaded. Reject internal entity declarations. */
    if(doc->intSubset && (doc->intSubset->entities || doc->intSubset->pentities)) rc=fail("custom XML entities are unsupported");
    if(rc==0) for(xmlNode *group=root->children;group && rc==0;group=group->next) {
        if(group->type!=XML_ELEMENT_NODE|| (xmlStrcmp(group->name,BAD_CAST "machine")&&xmlStrcmp(group->name,BAD_CAST "game"))) continue;
        xmlChar *folder=xmlGetProp(group,BAD_CAST "name");
        for(xmlNode *rom=group->children;rom;rom=rom->next) {
            if(rom->type==XML_ELEMENT_NODE && !xmlStrcmp(rom->name,BAD_CAST "rom") && add_record(c,rom,(const char*)folder)<0) { rc=-1; break; }
        }
        xmlFree(folder);
    }
    if(rc==0&&before==c->len) rc=fail("no ROM entries");
    xmlFreeDoc(doc);return rc;
}
static int read_file(Catalogue *c,const char *path) {
    FILE *f=fopen(path,"rb"); if(!f) return fail("could not open catalogue");
    char *data=malloc(LIMIT+1); if(!data) { fclose(f);return fail("allocation failed");}
    size_t n=0;
    while(n<LIMIT+1 && !cancelled()) {
        size_t want=LIMIT+1-n; if(want>65536)want=65536;
        size_t got=fread(data+n,1,want,f);n+=got;if(got<want)break;
    }
    int bad=ferror(f)||n>LIMIT;fclose(f);
    if(cancelled()){free(data);return fail("cancelled");}
    int rc=bad?fail("catalogue exceeds limit or could not be read"):parse_xml(c,data,n);
    free(data);return rc;
}
static bool suffix(const char *s,const char *end) {size_t n=strlen(s),k=strlen(end);return n>=k&&!strcasecmp(s+n-k,end);}
static int read_zip(Catalogue *c,const char *path) {
    struct archive *a=archive_read_new();struct archive_entry *e=NULL;
    if(!a) return fail("allocation failed");
    archive_read_support_format_zip(a);
    int rc=0,next, count=0;size_t total=0;
    if(archive_read_open_filename(a,path,10240)!=ARCHIVE_OK) {rc=fail("invalid ZIP catalogue");goto out;}
    while((next=archive_read_next_header(a,&e))==ARCHIVE_OK) {
        if(cancelled()){rc=fail("cancelled");break;}
        const char *name=archive_entry_pathname(e);
        if(!safe_name(name)||archive_entry_filetype(e)!=AE_IFREG||archive_entry_symlink(e)||archive_entry_hardlink(e)) {rc=fail("unsupported ZIP member");break;}
        if(!suffix(name,".dat")&&!suffix(name,".xml")) { if(archive_read_data_skip(a)!=ARCHIVE_OK){rc=fail("ZIP read failed");break;}continue; }
        int64_t sz=archive_entry_size(e);
        if(sz<0||(uint64_t)sz>LIMIT-total||++count>64) {rc=fail("ZIP catalogue limit exceeded");break;}
        size_t n=(size_t)sz;char *data=malloc(n?n:1);
        if(!data){rc=fail("allocation failed");break;}
        size_t pos=0;la_ssize_t got=0;
        while(pos<n && !cancelled() && (got=archive_read_data(a,data+pos,n-pos>65536?65536:n-pos))>0) pos+=(size_t)got;
        if(cancelled()){free(data);rc=fail("cancelled");break;}
        char extra;la_ssize_t more=archive_read_data(a,&extra,1);
        if(pos!=n||got<0||more!=0) rc=fail("ZIP entry truncated or corrupt");
        else rc=parse_xml(c,data,n);
        free(data);total+=n;if(rc<0)break;
    }
    if(rc==0&&(next!=ARCHIVE_EOF||!count)) rc=fail("ZIP has no valid DAT or could not be read");
out:
    archive_read_free(a);return rc;
}
static int compare_records(const void *a,const void *b){
    const Record *x=a,*y=b;int n=strcmp(x->name,y->name);
    return n?n:(x->category>y->category)-(x->category<y->category);
}
static size_t first_name(const Catalogue *c,const char *name){
    size_t lo=0,hi=c->len;
    while(lo<hi){size_t mid=lo+(hi-lo)/2;if(strcmp(c->records[mid].name,name)<0)lo=mid+1;else hi=mid;}
    return lo;
}
static int load(Catalogue *c,const char *path) {
    if(cancelled())return fail("cancelled");
    int rc=suffix(path,".zip")?read_zip(c,path):read_file(c,path);
    if(rc<0) return -1;
    qsort(c->records,c->len,sizeof *c->records,compare_records);
    /* Reject ambiguous same-name records rather than guessing which archive is wanted. */
    for(size_t i=1;i<c->len;i++) if(!strcmp(c->records[i-1].name,c->records[i].name)) return fail("duplicate archive name");
    return 0;
}
/* A single size/CRC verifier serves scanning, transfers and copy operations. */
static int verify_open(int fd,const Record *r,uint32_t *actual) {
    struct stat st;
    if(fstat(fd,&st)<0||!S_ISREG(st.st_mode)||lseek(fd,0,SEEK_SET)<0)return UNREADABLE;
    if(st.st_size<0||(uint64_t)st.st_size!=r->size)return WRONG_SIZE;
    unsigned char chunk[65536];uint32_t crc=(uint32_t)crc32(0L,Z_NULL,0);uint64_t n=0;
    for(;;){if(cancelled())return UNREADABLE;ssize_t got=read(fd,chunk,sizeof chunk);if(got<0&&errno==EINTR)continue;
        if(got<0)return UNREADABLE;
        if(!got)break;
        if((uint64_t)got>r->size-n)return WRONG_SIZE;
        n+=(uint64_t)got;crc=(uint32_t)crc32(crc,chunk,(uInt)got);
    }
    struct stat after;
    if(fstat(fd,&after)<0||after.st_size!=st.st_size||after.st_mtim.tv_sec!=st.st_mtim.tv_sec||after.st_mtim.tv_nsec!=st.st_mtim.tv_nsec)return UNREADABLE;
    if(n!=r->size)return WRONG_SIZE;
    if(actual)*actual=crc;
    return crc==r->crc?VALID:WRONG_CRC;
}
int core_verify_fd(int fd,const Record *r,uint32_t *actual,const CoreJob *control){
    const CoreJob *old=job;job=control;int rc=verify_open(fd,r,actual);job=old;return rc;
}
static void fingerprint(Record *r,const struct stat *s){
    r->file_dev=(uint64_t)s->st_dev;r->file_ino=(uint64_t)s->st_ino;r->file_size=(uint64_t)s->st_size;
    r->mtime_sec=(uint64_t)s->st_mtim.tv_sec;r->mtime_ns=(uint64_t)s->st_mtim.tv_nsec;
    r->ctime_sec=(uint64_t)s->st_ctim.tv_sec;r->ctime_ns=(uint64_t)s->st_ctim.tv_nsec;r->fingerprint=true;
}
static bool same_fingerprint(const Record *r,const struct stat *s){
    return r->fingerprint&&r->file_ino&&r->file_dev==(uint64_t)s->st_dev&&r->file_ino==(uint64_t)s->st_ino&&
        r->file_size==(uint64_t)s->st_size&&r->mtime_sec==(uint64_t)s->st_mtim.tv_sec&&
        r->mtime_ns==(uint64_t)s->st_mtim.tv_nsec&&r->ctime_sec==(uint64_t)s->st_ctim.tv_sec&&
        r->ctime_ns==(uint64_t)s->st_ctim.tv_nsec;
}
static int check_file(const char *path,const struct stat *observed,Record *r){
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);if(fd<0)return UNREADABLE;
    struct stat st;
    if(fstat(fd,&st)<0||!S_ISREG(st.st_mode)||st.st_dev!=observed->st_dev||st.st_ino!=observed->st_ino){close(fd);return UNREADABLE;}
    int rc=verify_open(fd,r,&r->observed_crc);struct stat after;
    r->has_observed_crc=rc==VALID||rc==WRONG_CRC;
    r->fingerprint=false;fingerprint(r,&st);
    if(!r->has_observed_crc||fstat(fd,&after)<0||!same_fingerprint(r,&after)){r->fingerprint=false;if(r->has_observed_crc){rc=UNREADABLE;r->has_observed_crc=false;}}
    close(fd);return rc;
}
static int visit(const char *path,const struct stat *st,int type,struct FTW *walk) {
    if(cancelled())return 1;
    if(type==FTW_DNR||type==FTW_NS){scan_failed=1;return 1;}
    if(type!=FTW_F)return 0;
    const char *name=path+walk->base;
    size_t first=first_name(scanning,name),end=first;
    while(end<scanning->len&&!strcmp(scanning->records[end].name,name))end++;
    if(first<end){
        /* Different categories may legitimately use the same filename.
           If the file verifies against one of them, do not assign it to
           other variants whose metadata differs. Same-category duplicates
           remain forbidden at import, so at most five candidates exist. */
        Record checked[5];bool any_valid=false;
        for(size_t i=first;i<end;i++){
            Record *v=&checked[i-first];*v=scanning->records[i];
            const Record *old=previous_scan?&previous_scan->records[i]:NULL;
            if(old&&old->matches==1&&old->local_path&&!strcmp(old->local_path,path)&&
               old->has_observed_crc&&(old->status==VALID||old->status==WRONG_CRC)&&same_fingerprint(old,st)){
                v->status=old->status;v->has_observed_crc=true;v->observed_crc=old->observed_crc;
                fingerprint(v,st);scanning->reused++;
            }else{v->status=check_file(path,st,v);scanning->checked++;}
            if(v->status==VALID)any_valid=true;
        }
        for(size_t i=first;i<end;i++){
            Record *r=&scanning->records[i],*v=&checked[i-first];
            if(any_valid&&v->status!=VALID)continue;
            if(r->matches){r->status=DUPLICATE;r->has_observed_crc=false;r->fingerprint=false;}
            else {r->status=v->status;r->observed_crc=v->observed_crc;r->has_observed_crc=v->has_observed_crc;
                if(v->fingerprint&&same_fingerprint(v,st))fingerprint(r,st);else r->fingerprint=false;
                if(r->status==VALID){r->dat_changed=false;r->dat_new=false;}
                r->local_path=strdup(path);if(!r->local_path){scan_failed=1;return 1;}}
            ++r->matches;if(++scanned_matches%32==0)progress(scanned_matches);
        }
    }else if(suffix(name,".lha")||suffix(name,".lzx")){
        if(scanning->unknown_len>=MAX_RECORDS){scan_failed=1;return 1;}
        if(scanning->unknown_len==scanning->unknown_cap){
            size_t cap=scanning->unknown_cap?scanning->unknown_cap*2:128;
            char **paths=realloc(scanning->unknown,cap*sizeof *paths);if(!paths){scan_failed=1;return 1;}
            scanning->unknown=paths;scanning->unknown_cap=cap;
        }
        char *copy=strdup(path);if(!copy){scan_failed=1;return 1;}scanning->unknown[scanning->unknown_len++]=copy;
    }
    return 0;
}
void core_forget_inventory(Catalogue *c){
    for(size_t i=0;i<c->len;i++){Record *r=&c->records[i];r->matches=0;r->status=MISSING;r->has_observed_crc=false;r->fingerprint=false;free(r->local_path);r->local_path=NULL;}
    clear_unknown(c);free(c->scan_root);c->scan_root=NULL;c->scan_time=0;c->root_dev=c->root_ino=0;c->reused=c->checked=0;
}
static int inventory(Catalogue *c,const char *root,const Catalogue *prior,bool quick) {
    struct stat st,after;
    if(lstat(root,&st)<0||!S_ISDIR(st.st_mode))return fail("collection must be a real directory");
    if(quick&&prior&&prior->scan_root&&!strcmp(root,prior->scan_root)&&
       (prior->root_dev!=(uint64_t)st.st_dev||prior->root_ino!=(uint64_t)st.st_ino))
        return fail("Collection volume changed or disconnected; use Full verification after reconnecting.");
    bool reuse=quick&&prior&&prior->scan_root&&!strcmp(prior->scan_root,root);
    core_forget_inventory(c);scanning=c;previous_scan=reuse?prior:NULL;scan_failed=0;scanned_matches=0;
    int result=nftw(root,visit,32,FTW_PHYS);scanning=NULL;previous_scan=NULL;
    if(cancelled())return fail("cancelled");
    if(result||scan_failed||lstat(root,&after)<0||st.st_dev!=after.st_dev||st.st_ino!=after.st_ino)return fail("collection scan incomplete or volume changed");
    c->scan_root=strdup(root);if(!c->scan_root)return fail("allocation failed");
    c->root_dev=(uint64_t)st.st_dev;c->root_ino=(uint64_t)st.st_ino;c->scan_time=(uint64_t)time(NULL);
    return 0;
}
int core_load(Catalogue *out,const char *path,const CoreJob *control) {
    Catalogue staged={0};job=control;error_text[0]=0;
    int rc=load(&staged,path);
    if(cancelled())rc=fail("cancelled");
    job=NULL;
    if(rc==0){staged.loaded_mask=1;core_clear(out);*out=staged;}else core_clear(&staged);
    return rc;
}
int core_load_category(Catalogue *out,const char *path,unsigned category,const CoreJob *control) {
    if(category>=5)return fail("invalid category");
    Catalogue fresh={0},merged={0};
    if(core_load(&fresh,path,control)<0)return -1;
    if(core_clone(&merged,out)<0){core_clear(&fresh);return -1;}
    size_t keep=0;bool had_category=false;
    for(size_t i=0;i<merged.len;i++){
        Record *r=&merged.records[i];
        if(r->category==category){had_category=true;free(r->name);free(r->local_path);free(r->remote_folder);}
        else merged.records[keep++]=*r;
    }
    merged.len=keep;clear_unknown(&merged);
    if(fresh.len>MAX_RECORDS-keep){core_clear(&fresh);core_clear(&merged);return fail("combined catalogue limit exceeded");}
    Record *records=realloc(merged.records,(keep+fresh.len)*sizeof *records);
    if(!records){core_clear(&fresh);core_clear(&merged);return fail("allocation failed");}
    merged.records=records;merged.cap=keep+fresh.len;
    for(size_t i=0;i<fresh.len;i++){
        Record *r=&fresh.records[i];r->category=category;
        const Record *previous=out->len?bsearch(r,out->records,out->len,sizeof *r,compare_records):NULL;
        if(previous&&previous->category==category){
            bool changed=previous->size!=r->size||previous->crc!=r->crc;
            r->dat_changed=previous->dat_changed||changed;r->dat_new=previous->dat_new;
            if(!changed){
                char *name=r->name,*folder=r->remote_folder;
                *r=*previous;r->name=name;r->remote_folder=folder;
                r->local_path=previous->local_path?strdup(previous->local_path):NULL;
                if(previous->local_path&&!r->local_path){r->fingerprint=false;r->matches=0;r->status=MISSING;r->has_observed_crc=false;}
            }
        }else r->dat_new=had_category;
        merged.records[keep+i]=*r;
    }
    merged.len=merged.cap;free(fresh.records);
    qsort(merged.records,merged.len,sizeof *merged.records,compare_records);
    if(control&&control->cancel&&control->cancel(control->data)){core_clear(&merged);return fail("cancelled");}
    merged.loaded_mask|=1u<<category;merged.inferred_mask&=~(1u<<category);core_clear(out);*out=merged;return 0;
}
static int scan_mode(Catalogue *out,const char *root,const CoreJob *control,bool quick) {
    Catalogue staged={0};job=control;error_text[0]=0;
    int rc=cancelled()?fail("cancelled"):core_clone(&staged,out);
    if(rc==0)rc=inventory(&staged,root,out,quick);
    if(cancelled())rc=fail("cancelled");
    job=NULL;
    if(rc==0){core_clear(out);*out=staged;}else core_clear(&staged);
    return rc;
}
int core_scan(Catalogue *out,const char *root,const CoreJob *control){return scan_mode(out,root,control,false);}
int core_scan_quick(Catalogue *out,const char *root,const CoreJob *control){return scan_mode(out,root,control,true);}
const char *core_status(int status) {
    static const char *const names[]={"missing","valid","wrong-size","wrong-crc","unreadable","duplicate"};
    return status>=MISSING && status<=DUPLICATE?names[status]:"unknown";
}
bool core_category(const char *s) {return !strcmp(s,"Games")||!strcmp(s,"Demos")||!strcmp(s,"Beta Games")||!strcmp(s,"Beta Demos")||!strcmp(s,"Magazines");}
int core_plan_path(const Record *r,const char *cat,bool alpha,char *out,size_t size) {
    if(!core_category(cat)||!safe_name(r->name)||r->status==VALID||r->status==DUPLICATE||r->status==UNREADABLE)return 0;
    unsigned char ch=(unsigned char)r->name[0];
    int n;
    if(!alpha)n=snprintf(out,size,"%s/%s",cat,r->name);
    else if(ch<128&&isalpha(ch))n=snprintf(out,size,"%s/%c/%s",cat,toupper(ch),r->name);
    else n=snprintf(out,size,"%s/0-9/%s",cat,r->name);
    return n>=0&&(size_t)n<size?1:-1;
}

/* Portable metadata cache; immutable DAT fields always use add_record(). */
static void number_prop(xmlNode *n,const char *key,uint64_t value){
    char buf[32];snprintf(buf,sizeof buf,"%"PRIu64,value);xmlNewProp(n,BAD_CAST key,BAD_CAST buf);
}
static int number_get(xmlNode *n,const char *key,uint64_t *v){
    xmlChar *s=xmlGetProp(n,BAD_CAST key);int rc=digits((const char*)s,10,v);xmlFree(s);return rc;
}
static bool relative_safe(const char *p){
    if(!p||!*p||*p=='/'||strlen(p)>4096)return false;
    for(const char *s=p;*s;){
        size_t n=strcspn(s,"/");
        if(!n||(n==1&&s[0]=='.')||(n==2&&s[0]=='.'&&s[1]=='.'))return false;
        if(!s[n])return true;
        s+=n+1;if(!*s)return false;
    }
    return false;
}
static const char *relative_to(const char *root,const char *path){
    if(!root||!path)return NULL;
    size_t n=strlen(root);while(n>1&&root[n-1]=='/')n--;
    if(n<=1||strncmp(root,path,n)||path[n]!='/')return NULL;
    const char *p=path+n+1;return relative_safe(p)?p:NULL;
}
static char *absolute_to(const char *root,const char *relative){
    if(!root||root[0]!='/'||!relative_safe(relative))return NULL;
    size_t n=strlen(root),m=strlen(relative);if(n>4096||m>4096)return NULL;
    char *path=malloc(n+m+2);if(path)snprintf(path,n+m+2,"%s%s%s",root,root[n-1]=='/'?"":"/",relative);
    return path;
}
int core_snapshot_save(const Catalogue *c,const char *path){
    xmlDoc *doc=xmlNewDoc(BAD_CAST "1.0");if(!doc)return fail("allocation failed");
    xmlNode *root=xmlNewNode(NULL,BAD_CAST "whdget");if(!root){xmlFreeDoc(doc);return fail("allocation failed");}
    xmlDocSetRootElement(doc,root);number_prop(root,"schema",1);number_prop(root,"loaded_mask",c->loaded_mask);number_prop(root,"inferred_mask",c->inferred_mask);number_prop(root,"refreshed_at",c->refreshed_at);
    number_prop(root,"root_dev",c->root_dev);number_prop(root,"root_ino",c->root_ino);number_prop(root,"scan_time",c->scan_time);
    for(size_t i=0;i<c->len;i++){
        const Record *r=&c->records[i];xmlNode *n=xmlNewChild(root,NULL,BAD_CAST "rom",NULL);
        if(!n){xmlFreeDoc(doc);return fail("allocation failed");}
        xmlNewProp(n,BAD_CAST "name",BAD_CAST r->name);number_prop(n,"size",r->size);
        char crc[12];snprintf(crc,sizeof crc,"%08"PRIx32,r->crc);xmlNewProp(n,BAD_CAST "crc",BAD_CAST crc);
        if(r->remote_folder)xmlNewProp(n,BAD_CAST "folder",BAD_CAST r->remote_folder);
        number_prop(n,"category",r->category);number_prop(n,"changed",r->dat_changed);number_prop(n,"new",r->dat_new);
        const char *rel=relative_to(c->scan_root,r->local_path);
        if(rel&&xmlCheckUTF8(BAD_CAST rel)){
            xmlNewProp(n,BAD_CAST "path",BAD_CAST rel);number_prop(n,"status",(uint64_t)r->status);
            number_prop(n,"matches",r->matches);number_prop(n,"observed",r->observed_crc);number_prop(n,"has_crc",r->has_observed_crc);
            number_prop(n,"fingerprint",r->fingerprint);number_prop(n,"dev",r->file_dev);number_prop(n,"ino",r->file_ino);
            number_prop(n,"bytes",r->file_size);number_prop(n,"mt",r->mtime_sec);number_prop(n,"mn",r->mtime_ns);
            number_prop(n,"ct",r->ctime_sec);number_prop(n,"cn",r->ctime_ns);
        }
    }
    for(size_t i=0;i<c->unknown_len;i++){
        const char *rel=relative_to(c->scan_root,c->unknown[i]);
        if(rel&&xmlCheckUTF8(BAD_CAST rel)){xmlNode *n=xmlNewChild(root,NULL,BAD_CAST "unknown",NULL);if(n)xmlNewProp(n,BAD_CAST "path",BAD_CAST rel);}
    }
    xmlChar *buf=NULL;int bytes=0;xmlDocDumpMemoryEnc(doc,&buf,&bytes,"UTF-8");xmlFreeDoc(doc);
    if(!buf||bytes<=0||(unsigned)bytes>LIMIT){xmlFree(buf);return fail("inventory cache exceeds limit");}
    size_t n=strlen(path);char *tmp=malloc(n+20);
    if(!tmp){xmlFree(buf);return fail("allocation failed");}
    snprintf(tmp,n+20,"%s.tmp.XXXXXX",path);
    int fd=mkstemp(tmp),rc=-1;
    if(fd>=0){
        size_t pos=0;
        while(pos<(size_t)bytes){
            ssize_t wrote=write(fd,buf+pos,(size_t)bytes-pos);
            if(wrote<0&&errno==EINTR)continue;
            if(wrote<=0)break;
            pos+=(size_t)wrote;
        }
        bool ok=pos==(size_t)bytes&&fsync(fd)==0;
        if(close(fd)<0)ok=false;
        if(ok&&rename(tmp,path)==0)rc=0;else unlink(tmp);
    }
    free(tmp);xmlFree(buf);return rc==0?0:fail("could not atomically save inventory cache");
}
int core_snapshot_load(Catalogue *out,const char *path,const char *root_path,const CoreJob *control){
    Catalogue c={0};int rc=-1;job=control;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);struct stat st;
    if(fd<0){job=NULL;return fail("no saved collection");}
    if(fstat(fd,&st)<0||!S_ISREG(st.st_mode)||st.st_size<=0||(uint64_t)st.st_size>LIMIT){close(fd);job=NULL;return fail("invalid saved collection");}
    /* Bounded reading, even if the file grows concurrently. */
    size_t len=(size_t)st.st_size,pos=0;char *data=malloc(len);
    if(!data){close(fd);job=NULL;return fail("allocation failed");}
    while(pos<len&&!cancelled()){
        ssize_t got=read(fd,data+pos,len-pos);if(got<0&&errno==EINTR)continue;
        if(got<=0)break;
        pos+=(size_t)got;
    }
    char extra;ssize_t more=read(fd,&extra,1);close(fd);
    xmlDoc *doc=pos==len&&more==0&&!cancelled()?xmlReadMemory(data,(int)len,"inventory.xml",NULL,XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING):NULL;
    free(data);if(!doc){job=NULL;return fail("invalid saved collection XML");}
    xmlNode *root=xmlDocGetRootElement(doc);uint64_t schema=0;
    if(!root||xmlStrcmp(root->name,BAD_CAST "whdget")||doc->intSubset||doc->extSubset||
       number_get(root,"schema",&schema)<0||schema!=1||
       number_get(root,"root_dev",&c.root_dev)<0||number_get(root,"root_ino",&c.root_ino)<0||number_get(root,"scan_time",&c.scan_time)<0)goto done;
    uint64_t lm=0,im=0;bool legacy=!xmlHasProp(root,BAD_CAST "loaded_mask");
    if(!legacy&&(number_get(root,"loaded_mask",&lm)<0||lm>31||number_get(root,"inferred_mask",&im)<0||im>31||
       number_get(root,"refreshed_at",&c.refreshed_at)<0))goto done;
    c.loaded_mask=(unsigned)lm;c.inferred_mask=(unsigned)im;
    if(c.scan_time&&root_path){c.scan_root=strdup(root_path);if(!c.scan_root)goto done;}
    for(xmlNode *n=root->children;n;n=n->next){
        if(cancelled())goto done;
        if(n->type!=XML_ELEMENT_NODE)continue;
        if(!xmlStrcmp(n->name,BAD_CAST "rom")){
            xmlChar *folder=xmlGetProp(n,BAD_CAST "folder");
            int added=add_record(&c,n,(const char*)folder);xmlFree(folder);if(added<0)goto done;
            Record *r=&c.records[c.len-1];uint64_t cat,changed,fresh;
            if(number_get(n,"category",&cat)<0||cat>=5||number_get(n,"changed",&changed)<0||
               changed>1||number_get(n,"new",&fresh)<0||fresh>1)goto done;
            r->category=(unsigned)cat;c.loaded_mask|=1u<<cat;if(legacy)c.inferred_mask|=1u<<cat;r->dat_changed=changed!=0;r->dat_new=fresh!=0;
            xmlChar *rel=xmlGetProp(n,BAD_CAST "path");
            if(rel&&c.scan_root){
                const char *p=(const char*)rel,*base=strrchr(p,'/');base=base?base+1:p;
                r->local_path=absolute_to(c.scan_root,p);
                if(!r->local_path||strcmp(base,r->name)){xmlFree(rel);goto done;}
                uint64_t status,matches,obs,has,fp;
                if(number_get(n,"status",&status)<0||status> DUPLICATE||status==MISSING||
                   number_get(n,"matches",&matches)<0||!matches||matches>UINT_MAX||
                   number_get(n,"observed",&obs)<0||obs>UINT32_MAX||
                   number_get(n,"has_crc",&has)<0||has>1||number_get(n,"fingerprint",&fp)<0||fp>1||
                   number_get(n,"dev",&r->file_dev)<0||number_get(n,"ino",&r->file_ino)<0||
                   number_get(n,"bytes",&r->file_size)<0||number_get(n,"mt",&r->mtime_sec)<0||
                   number_get(n,"mn",&r->mtime_ns)<0||r->mtime_ns>=1000000000||
                   number_get(n,"ct",&r->ctime_sec)<0||number_get(n,"cn",&r->ctime_ns)<0||r->ctime_ns>=1000000000){xmlFree(rel);goto done;}
                r->status=(int)status;r->matches=(unsigned)matches;r->observed_crc=(uint32_t)obs;
                r->has_observed_crc=has!=0;r->fingerprint=fp!=0&&matches==1&&has!=0&&r->file_size==r->size&&
                    ((status==VALID&&obs==r->crc)||(status==WRONG_CRC&&obs!=r->crc));
                if(status==VALID&&!r->fingerprint){r->status=UNREADABLE;r->has_observed_crc=false;}
            }
            xmlFree(rel);
        }else if(!xmlStrcmp(n->name,BAD_CAST "unknown")&&c.scan_root){
            if(c.unknown_len>=MAX_RECORDS)goto done;
            xmlChar *rel=xmlGetProp(n,BAD_CAST "path");char *p=absolute_to(c.scan_root,(const char*)rel);xmlFree(rel);
            if(!p)goto done;
            if(c.unknown_len==c.unknown_cap){
                size_t cap=c.unknown_cap?c.unknown_cap*2:128;char **v=realloc(c.unknown,cap*sizeof *v);
                if(!v){free(p);goto done;}c.unknown=v;c.unknown_cap=cap;
            }
            c.unknown[c.unknown_len++]=p;
        }
    }
    if(!c.len||cancelled())goto done;
    qsort(c.records,c.len,sizeof *c.records,compare_records);
    for(size_t i=1;i<c.len;i++)if(!compare_records(&c.records[i-1],&c.records[i]))goto done;
    core_clear(out);*out=c;c=(Catalogue){0};rc=0;
done:
    core_clear(&c);xmlFreeDoc(doc);job=NULL;return rc==0?0:fail("invalid or cancelled inventory cache");
}
