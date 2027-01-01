#define _POSIX_C_SOURCE 200809L
#include "cleanup.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static void put(const char *p,const char *s){FILE *f=fopen(p,"wb");assert(f);assert(fputs(s,f)>=0);assert(!fclose(f));}
static bool cancel(void *data){(void)data;return true;}
static bool exists(const char *p){return access(p,F_OK)==0;}
int main(void){
    char dir[]="/tmp/whdget-cleanup-XXXXXX";assert(mkdtemp(dir));
    char old[256],new[256],link[256],dat[256],error[256];
    snprintf(old,sizeof old,"%s/Example_v1.2_1234.lha",dir);
    snprintf(new,sizeof new,"%s/Example_v1.10_1234.lha",dir);
    snprintf(link,sizeof link,"%s/target",dir);
    snprintf(dat,sizeof dat,"%s/test.dat",dir);
    put(dat,"<datafile><machine name='E'>"
        "<rom name='Example_v1.2_1234.lha' size='3' crc='f007732d'/>"
        "<rom name='Example_v1.10_1234.lha' size='3' crc='f007732d'/>"
        "<rom name='Disk_v1.0_1Disk_1111.lha' size='3' crc='f007732d'/>"
        "<rom name='Disk_v2.0_2Disk_2222.lha' size='3' crc='f007732d'/>"
        "<rom name='Example_v1.20_AGA_1234.lha' size='3' crc='f007732d'/>"
        "</machine></datafile>");
    put(old,"aaa");
    Catalogue c={0};assert(core_load(&c,dat,NULL)==0);
    CleanupPair pairs[5];assert(core_scan(&c,dir,NULL)==0);
    assert(cleanup_plan(&c,pairs)==0); /* missing preferred */
    put(new,"bbb");assert(core_scan(&c,dir,NULL)==0);
    assert(cleanup_plan(&c,pairs)==0); /* corrupt preferred */
    put(new,"aaa");assert(core_scan(&c,dir,NULL)==0);
    assert(cleanup_plan(&c,pairs)==1);
    Record *a=&c.records[pairs[0].candidate],*b=&c.records[pairs[0].preferred];
    assert(!strcmp(a->local_path,old));assert(!strcmp(b->local_path,new));
    CoreJob job={cancel,NULL,NULL};
    assert(cleanup_remove(dir,a,b,&job,error,sizeof error)<0&&exists(old)&&exists(new));
    put(new,"bbb");assert(cleanup_remove(dir,a,b,NULL,error,sizeof error)<0&&exists(old));
    put(new,"aaa");put(old,"bbb");assert(cleanup_remove(dir,a,b,NULL,error,sizeof error)<0&&exists(old));
    put(old,"aaa");assert(!rename(new,link));assert(!symlink(link,new));
    assert(cleanup_remove(dir,a,b,NULL,error,sizeof error)<0&&exists(old)&&exists(link));
    assert(!unlink(new));assert(!rename(link,new));
    assert(!rename(old,link));assert(!symlink(link,old));
    assert(cleanup_remove(dir,a,b,NULL,error,sizeof error)<0&&exists(new)&&exists(link));
    assert(!unlink(old));assert(!rename(link,old));
    /* Wrong root, and stale scan with missing preferred: no deletion. */
    assert(cleanup_remove("/nonexistent-whdget-root",a,b,NULL,error,sizeof error)<0&&exists(old));
    assert(!unlink(new));assert(cleanup_remove(dir,a,b,NULL,error,sizeof error)<0&&exists(old));
    put(new,"aaa");assert(cleanup_remove(dir,a,b,NULL,error,sizeof error)==0);
    assert(!exists(old)&&exists(new));assert(core_scan(&c,dir,NULL)==0);
    assert(cleanup_plan(&c,pairs)==0); /* never remove last version automatically */
    size_t target=0;while(target<c.len&&c.records[target].status!=VALID)target++;assert(target<c.len);
    assert(cleanup_single(&c,target,false,NULL,error,sizeof error)==0);
    assert(cleanup_single(&c,target,true,&job,error,sizeof error)<0&&exists(new));
    put(new,"bbb");assert(cleanup_single(&c,target,true,NULL,error,sizeof error)<0&&exists(new));put(new,"aaa");
    assert(!unlink(new));assert(!unlink(dat));assert(!rmdir(dir));core_clear(&c);
    Record disk[]={
        {.name="Disk_v1.0_1Disk_1111.lha",.status=VALID,.matches=1,.local_path="/one"},
        {.name="Disk_v2.0_2Disk_2222.lha",.status=VALID,.matches=1,.local_path="/two"}
    };
    Catalogue d={.records=disk,.len=2};assert(cleanup_plan(&d,pairs)==0);
    /* Same-install media variants, with actual dummy archives, must
       require their preferred file to be installed and verified. */
    char media[]="/tmp/whdget-disks-XXXXXX";assert(mkdtemp(media));
    snprintf(old,sizeof old,"%s/Disk_v1.0_1Disk_1111.lha",media);
    snprintf(new,sizeof new,"%s/Disk_v1.0_2Disk_2222.lha",media);
    snprintf(dat,sizeof dat,"%s/test.dat",media);
    put(dat,"<datafile><machine name='D'>"
        "<rom name='Disk_v1.0_1Disk_1111.lha' size='3' crc='f007732d'/>"
        "<rom name='Disk_v1.0_2Disk_2222.lha' size='3' crc='f007732d'/>"
        "</machine></datafile>");
    put(old,"aaa");assert(!core_load(&c,dat,NULL));assert(!core_scan(&c,media,NULL));
    assert(cleanup_plan(&c,pairs)==0);
    put(new,"aaa");assert(!core_scan(&c,media,NULL));assert(cleanup_plan(&c,pairs)==1);
    assert(pairs[0].disk_review);
    a=&c.records[pairs[0].candidate];b=&c.records[pairs[0].preferred];
    assert(!strcmp(a->local_path,old)&&!strcmp(b->local_path,new));
    put(new,"bbb");assert(cleanup_remove(media,a,b,NULL,error,sizeof error)<0&&exists(old));
    put(new,"aaa");assert(cleanup_remove(media,a,b,&job,error,sizeof error)<0&&exists(old));
    assert(!cleanup_remove(media,a,b,NULL,error,sizeof error));
    assert(!exists(old)&&exists(new));
    assert(!core_scan(&c,media,NULL));assert(cleanup_plan(&c,pairs)==0);
    assert(!unlink(new)&&!unlink(dat)&&!rmdir(media));core_clear(&c);
    /* Same filename may belong to multiple categories or multiple copies. */
    Record dup[]={
        {.name="Game_v1.0_1111.lha",.status=VALID,.matches=1,.local_path="/one"},
        {.name="Game_v1.0_1111.lha",.status=VALID,.matches=1,.local_path="/one",.category=1},
        {.name="Game_v2.0_1111.lha",.status=VALID,.matches=1,.local_path="/two"}
    };
    d=(Catalogue){.records=dup,.len=3};assert(cleanup_plan(&d,pairs)==0);
    dup[1]=dup[2];dup[0].matches=2;d.len=2;assert(cleanup_plan(&d,pairs)==0);
    puts("Verified alternative cleanup: missing/corrupt preferred, stale candidate, symlinks, cancellation, disk edition removal, distinct media, shared names, duplicate copies and last-version protection passed");
    return 0;
}
