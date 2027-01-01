#define _POSIX_C_SOURCE 200809L
#include "cleanup.h"
#include "best.h"
#include "publish.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

static bool verified(const Record *r){
    return r->status==VALID&&r->matches==1&&r->local_path;
}
/* Core keeps the catalogue sorted by exact archive name. A shared filename
 * can belong to multiple categories: do not remove or rely on it. */
static bool unique(const Catalogue *c,size_t i){
    return (!i||strcmp(c->records[i-1].name,c->records[i].name))&&
        (i+1==c->len||strcmp(c->records[i+1].name,c->records[i].name));
}
size_t cleanup_plan_scope(const Catalogue *c,CleanupPair *pairs,const BestOptions *options,const bool *pins,const bool *eligible){
    if(!c->len)return 0;
    size_t *winner=calloc(c->len,sizeof *winner);
    bool *disk_review=calloc(c->len,sizeof *disk_review),*memory_review=calloc(c->len,sizeof *memory_review);
    if(!winner||!disk_review||!memory_review){free(winner);free(disk_review);free(memory_review);return 0;}
    best_family_map(c->records,c->len,eligible,winner,disk_review,memory_review,options,pins);
    size_t n=0;
    for(size_t i=0;i<c->len;i++){
        size_t j=winner[i];
        if(j!=SIZE_MAX&&verified(&c->records[i])&&verified(&c->records[j])&&
           unique(c,i)&&unique(c,j)&&strcmp(c->records[i].local_path,c->records[j].local_path))
            pairs[n++]=(CleanupPair){i,j,disk_review[i],memory_review[i]};
    }
    free(winner);free(disk_review);free(memory_review);return n;
}

size_t cleanup_plan_profile(const Catalogue *c,CleanupPair *pairs,const BestOptions *options,const bool *pins){return cleanup_plan_scope(c,pairs,options,pins,NULL);}
size_t cleanup_plan(const Catalogue *c,CleanupPair *pairs){return cleanup_plan_profile(c,pairs,NULL,NULL);}

typedef struct { int dir,fd; char *name; struct stat st; } OpenFile;
static void close_file(OpenFile *f){
    if(f->fd>=0)close(f->fd);
    if(f->dir>=0)close(f->dir);
    free(f->name);
}
static bool same(const struct stat *a,const struct stat *b){
    return S_ISREG(a->st_mode)&&S_ISREG(b->st_mode)&&a->st_dev==b->st_dev&&
        a->st_ino==b->st_ino&&a->st_size==b->st_size&&
        a->st_mtim.tv_sec==b->st_mtim.tv_sec&&a->st_mtim.tv_nsec==b->st_mtim.tv_nsec&&
        a->st_ctim.tv_sec==b->st_ctim.tv_sec&&a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static bool component(const char *s){return *s&&strcmp(s,".")&&strcmp(s,"..");}
static bool open_file(int rootfd,const char *root,const Record *r,OpenFile *f,uint64_t mount_id){
    size_t n=strlen(root);while(n>1&&root[n-1]=='/')n--;
    if(n<=1||strncmp(root,r->local_path,n)||r->local_path[n]!='/')return false;
    char *path=strdup(r->local_path+n+1);if(!path)return false;
    f->dir=dup(rootfd);if(f->dir<0){free(path);return false;}
    char *p=path,*slash;
    while((slash=strchr(p,'/'))){
        *slash=0;
        if(!component(p)){free(path);return false;}
        int d=openat(f->dir,p,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        if(d<0||(mount_id&&!publish_mount_matches(d,mount_id))){if(d>=0)close(d);free(path);return false;}
        close(f->dir);f->dir=d;p=slash+1;
    }
    if(!component(p)||strcmp(p,r->name)){free(path);return false;}
    f->name=strdup(p);free(path);if(!f->name)return false;
    f->fd=openat(f->dir,f->name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    return f->fd>=0&&fstat(f->fd,&f->st)==0&&S_ISREG(f->st.st_mode);
}
static bool unchanged(OpenFile *f){
    struct stat st,path;
    return fstat(f->fd,&st)==0&&same(&f->st,&st)&&
        fstatat(f->dir,f->name,&path,AT_SYMLINK_NOFOLLOW)==0&&same(&f->st,&path);
}
static int cleanup_remove_impl(const char *root,const Record *candidate,const Record *preferred,
                   const CoreJob *job,char *error,size_t cap,int pinned,uint64_t mount_id){
    OpenFile a={.dir=-1,.fd=-1},b={.dir=-1,.fd=-1},current={.dir=-1,.fd=-1},keep={.dir=-1,.fd=-1};
    int rootfd=-1,rc=-1;
    const char *why="Unsafe or ambiguous collection path";
    if(!root||root[0]!='/'||!verified(candidate)||!verified(preferred)||
       !strcmp(candidate->local_path,preferred->local_path))goto done;
    rootfd=pinned>=0?dup(pinned):open(root,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(rootfd<0||(mount_id&&!publish_mount_matches(rootfd,mount_id))||!open_file(rootfd,root,candidate,&a,mount_id)||!open_file(rootfd,root,preferred,&b,mount_id))goto done;
    if(a.st.st_dev==b.st.st_dev&&a.st.st_ino==b.st.st_ino)goto done;
    why="Alternative no longer matches its DAT size/CRC";
    if(core_verify_fd(a.fd,candidate,NULL,job)!=VALID||!unchanged(&a))goto done;
    why="Preferred archive no longer matches its DAT size/CRC";
    if(core_verify_fd(b.fd,preferred,NULL,job)!=VALID||!unchanged(&b))goto done;
    /* Reopen through the visible root just before unlinking. Detect moved
       parent directories as well as file replacement during verification. */
    why="Collection paths changed during verification";
    int check=open(root,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(check<0)goto done;
    bool paths=(!mount_id||publish_mount_matches(check,mount_id))&&open_file(check,root,candidate,&current,mount_id)&&open_file(check,root,preferred,&keep,mount_id);
    close(check);
    if(!paths||!same(&a.st,&current.st)||!same(&b.st,&keep.st)||
       !unchanged(&a)||!unchanged(&b)||!unchanged(&current)||!unchanged(&keep))goto done;
    why="Cancelled";
    if(job&&job->cancel&&job->cancel(job->data))goto done;
    if(unlinkat(current.dir,current.name,0)<0){snprintf(error,cap,"Remove failed: %s",strerror(errno));goto out;}
    rc=0;goto out;
done:
    snprintf(error,cap,"%s",why);
out:
    close_file(&a);close_file(&b);close_file(&current);close_file(&keep);
    if(rootfd>=0)close(rootfd);
    return rc;
}

static int cleanup_single_impl(const Catalogue *c,size_t i,bool remove,const CoreJob *job,char *error,size_t cap,int pinned,uint64_t mount_id){
    OpenFile f={.dir=-1,.fd=-1},current={.dir=-1,.fd=-1};
    int root=-1,rc=-1;
    struct stat st;
    const char *why="No uniquely matched archive in the current collection";
    if(i>=c->len||!c->scan_root||!unique(c,i))goto done;
    const Record *r=&c->records[i];
    if(r->matches!=1||!r->local_path)goto done;
    root=pinned>=0?dup(pinned):open(c->scan_root,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    why="Collection folder changed or file path is unsafe";
    if(root<0||(mount_id&&!publish_mount_matches(root,mount_id))||fstat(root,&st)<0||(uint64_t)st.st_dev!=c->root_dev||(uint64_t)st.st_ino!=c->root_ino||
       !open_file(root,c->scan_root,r,&f,mount_id))goto done;
    why="Archive does not match DAT size and checksum";
    if(core_verify_fd(f.fd,r,NULL,job)!=VALID||!unchanged(&f))goto done;
    why="Collection changed during verification";
    int check=open(c->scan_root,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(check<0)goto done;
    bool ok=(!mount_id||publish_mount_matches(check,mount_id))&&fstat(check,&st)==0&&(uint64_t)st.st_dev==c->root_dev&&(uint64_t)st.st_ino==c->root_ino&&open_file(check,c->scan_root,r,&current,mount_id);
    close(check);
    if(!ok||!same(&f.st,&current.st)||!unchanged(&f)||!unchanged(&current))goto done;
    why="Cancelled";
    if(job&&job->cancel&&job->cancel(job->data))goto done;
    if(remove&&unlinkat(current.dir,current.name,0)<0){snprintf(error,cap,"Remove failed: %s",strerror(errno));goto out;}
    rc=0;goto out;
done:
    snprintf(error,cap,"%s",why);
out:
    close_file(&f);close_file(&current);if(root>=0)close(root);return rc;
}

int cleanup_remove(const char *root,const Record *candidate,const Record *preferred,const CoreJob *job,char *err,size_t n){
    return cleanup_remove_impl(root,candidate,preferred,job,err,n,-1,0);
}
int cleanup_single(const Catalogue *c,size_t i,bool remove,const CoreJob *job,char *err,size_t n){
    return cleanup_single_impl(c,i,remove,job,err,n,-1,0);
}
int cleanup_remove_mounted(int fd,uint64_t id,const char *root,const Record *candidate,const Record *preferred,const CoreJob *job,char *err,size_t n){
    if(fd<0||!id){snprintf(err,n,"Drive mount unavailable");return -1;}
    return cleanup_remove_impl(root,candidate,preferred,job,err,n,fd,id);
}
int cleanup_single_mounted(int fd,uint64_t id,const Catalogue *c,size_t i,bool remove,const CoreJob *job,char *err,size_t n){
    if(fd<0||!id){snprintf(err,n,"Drive mount unavailable");return -1;}
    return cleanup_single_impl(c,i,remove,job,err,n,fd,id);
}
