#define _POSIX_C_SOURCE 200809L
#include "core.h"
#include "publish.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
static void put(const char *p,const char *s){FILE *f=fopen(p,"wb");assert(f);assert(fputs(s,f)>=0);assert(fclose(f)==0);}
static int produce(int fd,void *data,const CoreJob *job,char *err,size_t n){(void)job;(void)err;(void)n;return write(fd,data,3)==3?0:-1;}
int main(void){
    char src[]="/tmp/whdget-copy-src-XXXXXX",dst[]="/tmp/whdget-copy-dst-XXXXXX";assert(mkdtemp(src));assert(mkdtemp(dst));
    char dat[256],orig[256],custom[256],output[256],err[256];
    snprintf(dat,sizeof dat,"%s/catalogue.dat",src);snprintf(orig,sizeof orig,"%s/A.lha",src);snprintf(custom,sizeof custom,"%s/Custom.lha",src);snprintf(output,sizeof output,"%s/A.lha",dst);
    put(dat,"<datafile><machine><rom name='A.lha' size='3' crc='f007732d'/></machine></datafile>");put(orig,"aaa");put(custom,"custom");
    Catalogue c={0};assert(core_load(&c,dat,NULL)==0);assert(core_scan(&c,src,NULL)==0);assert(c.unknown_len==1&&!strcmp(c.unknown[0],custom));assert(c.records[0].status==VALID);
    assert(copy_archive(dst,"A.lha",&c.records[0],NULL,err,sizeof err)==PUBLISH_CREATED);
    assert(copy_archive(dst,"A.lha",&c.records[0],NULL,err,sizeof err)==PUBLISH_ALREADY_VALID);
    assert(access(orig,F_OK)==0&&access(custom,F_OK)==0);
    unlink(output);put(orig,"bbb");
    assert(copy_archive(dst,"A.lha",&c.records[0],NULL,err,sizeof err)==PUBLISH_FAILED);assert(access(output,F_OK)<0);
    put(output,"old");assert(copy_archive(dst,"A.lha",&c.records[0],NULL,err,sizeof err)==PUBLISH_FAILED);
    FILE *f=fopen(output,"rb");assert(f);char buf[4]={0};assert(fread(buf,1,3,f)==3);fclose(f);assert(!strcmp(buf,"old"));
    assert(access(orig,F_OK)==0&&access(custom,F_OK)==0);
    assert(publish_repair_archive(dst,"A.lha",&c.records[0],produce,"bad",NULL,err,sizeof err)==PUBLISH_FAILED);
    f=fopen(output,"rb");assert(f);memset(buf,0,sizeof buf);assert(fread(buf,1,3,f)==3);fclose(f);assert(!strcmp(buf,"old"));
    int repaired=publish_repair_archive(dst,"A.lha",&c.records[0],produce,"aaa",NULL,err,sizeof err);
    if(repaired==PUBLISH_CREATED){
        f=fopen(output,"rb");assert(f);assert(fread(buf,1,3,f)==3);fclose(f);assert(!strcmp(buf,"aaa"));
        DIR *dir=opendir(dst);assert(dir);struct dirent *e;int backups=0;while((e=readdir(dir)))if(strstr(e->d_name,".damaged")){
            char backup[512];snprintf(backup,sizeof backup,"%s/%s",dst,e->d_name);f=fopen(backup,"rb");assert(f);assert(fread(buf,1,3,f)==3);fclose(f);assert(!strcmp(buf,"old"));backups++;unlink(backup);
        }closedir(dir);assert(backups==1);
        assert(publish_repair_archive(dst,"A.lha",&c.records[0],produce,"bad",NULL,err,sizeof err)==PUBLISH_ALREADY_VALID);
    }else{assert(strstr(err,"exchange")!=NULL);f=fopen(output,"rb");assert(f);assert(fread(buf,1,3,f)==3);fclose(f);assert(!strcmp(buf,"old"));}
    put(dat,"<datafile><machine><rom name='A.lha' size='3' crc='00000000'/></machine></datafile>");
    assert(core_load_category(&c,dat,0,NULL)==0);assert(c.records[0].dat_changed);
    assert(core_scan(&c,src,NULL)==0);assert(c.records[0].dat_changed&&c.records[0].status==WRONG_CRC);
    core_clear(&c);unlink(output);unlink(orig);unlink(custom);unlink(dat);assert(rmdir(src)==0);assert(rmdir(dst)==0);return 0;
}
