#define _GNU_SOURCE
#include "publish.h"
#include "layout.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <sys/vfs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>
static int fail(char *err,size_t n,const char *s){if(n)snprintf(err,n,"%s",s);return PUBLISH_FAILED;}
static bool stop(const CoreJob *j){return j&&j->cancel&&j->cancel(j->data);}
bool publish_mount_matches(int fd,uint64_t mount_id){
    struct statx st={0};struct statfs fs;
    return mount_id&&fstatfs(fd,&fs)==0&&fs.f_type==FUSE_SUPER_MAGIC&&
        statx(fd,"",AT_EMPTY_PATH,STATX_MNT_ID|STATX_TYPE,&st)==0&&
        (st.stx_mask&STATX_MNT_ID)&&st.stx_mnt_id==mount_id&&(st.stx_mode&S_IFMT)==S_IFDIR;
}
static int parent_dir(const char *root,int pinned,uint64_t mount_id,const char *rel,char **storage,char **name,char *err,size_t n){
    if((pinned<0&&(!root||!*root))||!rel||!*rel||*rel=='/'||strlen(rel)>4096){fail(err,n,"Invalid output path");return -1;}
    char *copy=strdup(rel);if(!copy){fail(err,n,"Out of memory");return -1;}
    /* Validate every component before creating anything. */
    for(char *p=copy;;){char *slash=strchr(p,'/');if(slash)*slash=0;
        if(!layout_component(p)){free(copy);fail(err,n,"Unsafe output path");return -1;}
        if(!slash)break;
        *slash='/';p=slash+1;
    }
    int fd;
    if(pinned>=0){
        if(!publish_mount_matches(pinned,mount_id)){free(copy);fail(err,n,"Drive mount identity lost; no paths created");return -1;}
        fd=fcntl(pinned,F_DUPFD_CLOEXEC,3);
    }else{
        char *resolved=realpath(root,NULL);if(!resolved||!strcmp(resolved,"/")){free(copy);free(resolved);fail(err,n,"Choose an existing non-root destination");return -1;}
        fd=open(root,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);free(resolved);
    }
    if(fd<0){free(copy);fail(err,n,"Cannot open destination");return -1;}
    char *part=copy,*slash;
    while((slash=strchr(part,'/'))){*slash=0;
        if(mkdirat(fd,part,0755)<0&&errno!=EEXIST){close(fd);free(copy);fail(err,n,"Cannot create output directory");return -1;}
        int next=openat(fd,part,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);close(fd);
        if(next<0){free(copy);fail(err,n,"Output folder is not a real directory");return -1;}
        if(pinned>=0&&!publish_mount_matches(next,mount_id)){close(next);free(copy);fail(err,n,"Drive path crossed a different mount");return -1;}
        fd=next;part=slash+1;
    }
    *storage=copy;*name=part;return fd;
}
static int no_replace(int dir,const char *temp,const char *name){
#ifdef SYS_renameat2
    if(syscall(SYS_renameat2,dir,temp,dir,name,RENAME_NOREPLACE)==0)return 0;
    if(errno!=ENOSYS&&errno!=EINVAL&&errno!=EOPNOTSUPP)return -1;
#endif
    if(linkat(dir,temp,dir,name,0)<0)return -1;
    /* The published file is already verified. Remove only our private temp. */
    return 0;
}
static int publish_impl(const char *root,int pinned,uint64_t mount_id,const char *rel,const Record *r,ArchiveProducer producer,void *data,const CoreJob *job,char *err,size_t n,bool repair){
    if(!r||!producer||stop(job))return fail(err,n,"Cancelled or invalid transfer");
    char *storage=NULL,*name=NULL;int dir=parent_dir(root,pinned,mount_id,rel,&storage,&name,err,n);if(dir<0)return -1;
    int rc=PUBLISH_FAILED,fd=-1,existing=-1;struct stat damaged={0};char temp[80]={0};bool temp_owned=false;
    if(pinned>=0&&!publish_mount_matches(dir,mount_id)){fail(err,n,"Drive mount lost before staging");goto done;}
    if(strcmp(name,r->name)){fail(err,n,"Output filename differs from DAT");goto done;}
    existing=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(existing>=0){
        int state=core_verify_fd(existing,r,NULL,job);
        if(state==VALID){rc=PUBLISH_ALREADY_VALID;goto done;}
        if(!repair||(state!=WRONG_CRC&&state!=WRONG_SIZE)||fstat(existing,&damaged)<0||!S_ISREG(damaged.st_mode)){
            fail(err,n,"Existing file differs; left untouched");goto done;
        }
    }else if(repair||errno!=ENOENT){fail(err,n,"Destination entry is inaccessible or a symlink");goto done;}
    struct statvfs fs;if(fstatvfs(dir,&fs)==0&&fs.f_frsize){
        uint64_t blocks=r->size/fs.f_frsize+(r->size%fs.f_frsize!=0);
        if(blocks>fs.f_bavail){fail(err,n,"Insufficient destination space");goto done;}
    }
    for(unsigned attempt=0;attempt<16;attempt++){
        unsigned long long nonce=0;if(getrandom(&nonce,sizeof nonce,0)!=(ssize_t)sizeof nonce){fail(err,n,"Cannot generate private staging name");goto done;}
        snprintf(temp,sizeof temp,".whdget-%016llx.%s",nonce,repair?"damaged":"part");
        fd=openat(dir,temp,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd>=0){temp_owned=true;break;}if(errno!=EEXIST){fail(err,n,"Cannot create private staging file");goto done;}
    }
    if(fd<0){fail(err,n,"Cannot reserve staging file");goto done;}
    if(producer(fd,data,job,err,n)<0)goto done;
    int state=core_verify_fd(fd,r,NULL,job);
    if(stop(job)){fail(err,n,"Cancelled");goto done;}
    if(state!=VALID){fail(err,n,state==WRONG_CRC?"DAT CRC mismatch; nothing published":state==WRONG_SIZE?"DAT size mismatch; nothing published":"Cannot verify staged file");goto done;}
    if(fsync(fd)<0){fail(err,n,"Cannot flush staged file");goto done;}
    if(stop(job)){fail(err,n,"Cancelled");goto done;}
    if(pinned>=0&&!publish_mount_matches(dir,mount_id)){fail(err,n,"Drive mount lost before publication");goto done;}
    if(repair){
        struct stat now,path;
        int old_state=core_verify_fd(existing,r,NULL,job);
        if(stop(job)||(old_state!=WRONG_CRC&&old_state!=WRONG_SIZE)||fstat(existing,&now)<0||
           fstatat(dir,name,&path,AT_SYMLINK_NOFOLLOW)<0||!S_ISREG(path.st_mode)||
           now.st_dev!=damaged.st_dev||now.st_ino!=damaged.st_ino||now.st_size!=damaged.st_size||
           now.st_mtim.tv_sec!=damaged.st_mtim.tv_sec||now.st_mtim.tv_nsec!=damaged.st_mtim.tv_nsec||
           now.st_ctim.tv_sec!=damaged.st_ctim.tv_sec||now.st_ctim.tv_nsec!=damaged.st_ctim.tv_nsec||
           path.st_dev!=now.st_dev||path.st_ino!=now.st_ino||path.st_size!=now.st_size||
           path.st_mtim.tv_sec!=now.st_mtim.tv_sec||path.st_mtim.tv_nsec!=now.st_mtim.tv_nsec||
           path.st_ctim.tv_sec!=now.st_ctim.tv_sec||path.st_ctim.tv_nsec!=now.st_ctim.tv_nsec){
            fail(err,n,"Damaged file changed; original retained");goto done;
        }
#ifdef SYS_renameat2
        if(syscall(SYS_renameat2,dir,temp,dir,name,RENAME_EXCHANGE)<0){
            fail(err,n,"Filesystem cannot safely exchange files; original retained. Move the damaged file aside manually.");goto done;
        }
        temp_owned=false; /* This name now holds the original. Never unlink it. */
#else
        fail(err,n,"Atomic exchange unavailable; original retained");goto done;
#endif
    }else if(no_replace(dir,temp,name)<0){fail(err,n,"Cannot publish without replacement (existing file or filesystem limitation)");goto done;}
    rc=PUBLISH_CREATED;
done:
    if(fd>=0)close(fd);
    if(existing>=0)close(existing);
    if(temp_owned)unlinkat(dir,temp,0);
    close(dir);free(storage);return rc;
}

int publish_archive(const char *root,const char *rel,const Record *r,ArchiveProducer producer,void *data,const CoreJob *job,char *err,size_t n){
    return publish_impl(root,-1,0,rel,r,producer,data,job,err,n,false);
}
int publish_repair_archive(const char *root,const char *rel,const Record *r,ArchiveProducer producer,void *data,const CoreJob *job,char *err,size_t n){
    return publish_impl(root,-1,0,rel,r,producer,data,job,err,n,true);
}
static int copy_produce(int fd,void *data,const CoreJob *job,char *err,size_t n){
    const Record *r=data;
    int source=open(r->local_path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(source<0)return fail(err,n,"Cannot open source archive");
    struct stat st;if(fstat(source,&st)<0||!S_ISREG(st.st_mode)||st.st_size<0||(uint64_t)st.st_size!=r->size){close(source);return fail(err,n,"Source archive changed since scan");}
    unsigned char buf[65536];uint64_t total=0;int rc=0;
    for(;;){
        if(stop(job)){rc=fail(err,n,"Cancelled");break;}
        ssize_t got=read(source,buf,sizeof buf);
        if(got<0&&errno==EINTR)continue;
        if(got<0){rc=fail(err,n,"Cannot read source archive");break;}
        if(!got)break;
        if((uint64_t)got>r->size-total){rc=fail(err,n,"Source archive grew while copying");break;}
        size_t pos=0;while(pos<(size_t)got){ssize_t wrote=write(fd,buf+pos,(size_t)got-pos);if(wrote<0&&errno==EINTR)continue;if(wrote<=0){rc=fail(err,n,"Cannot write staged copy");break;}pos+=(size_t)wrote;}
        if(rc<0)break;
        total+=(uint64_t)got;
    }
    close(source);return rc;
}
int copy_archive(const char *root,const char *rel,const Record *r,const CoreJob *job,char *err,size_t n){
    if(!r||r->status!=VALID||!r->local_path)return fail(err,n,"Source must have a successful scan");
    return publish_archive(root,rel,r,copy_produce,(void *)r,job,err,n);
}

int copy_archive_mounted(int root,uint64_t mount_id,const char *rel,const Record *r,const CoreJob *job,char *err,size_t n){
    if(!r||r->status!=VALID||!r->local_path||root<0||!mount_id)return fail(err,n,"Missing verified source or drive mount");
    return publish_impl(NULL,root,mount_id,rel,r,copy_produce,(void *)r,job,err,n,false);
}

int publish_archive_mounted(int root,uint64_t mount_id,const char *rel,const Record *r,ArchiveProducer producer,void *data,const CoreJob *job,char *err,size_t n,bool repair){
    if(root<0||!mount_id)return fail(err,n,"Missing drive mount");
    return publish_impl(NULL,root,mount_id,rel,r,producer,data,job,err,n,repair);
}
