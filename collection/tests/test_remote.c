#define _POSIX_C_SOURCE 200809L
#include "remote.h"
#include "publish.h"
#include <unistd.h>
#include <sys/stat.h>
#include <curl/curl.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static bool yes(void *p){(void)p;return true;}
int main(int argc,char **argv){
    assert(argc==2);assert(curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK);
    char url[512],bad[512],err[256];const char *urls[CATEGORY_COUNT]={0};
    assert(!remote_url_valid("file:///etc/passwd"));assert(!remote_url_valid("https://user:secret@example.invalid/"));
    snprintf(url,sizeof url,"%s/",argv[1]);urls[0]=url;
    Catalogue c={0};assert(remote_refresh(&c,urls,NULL,NULL,err,sizeof err)==0);
    assert(c.len==1&&!strcmp(c.records[0].name,"New.lha")&&!strcmp(c.records[0].remote_folder,"A & B"));
    Record *before=c.records;snprintf(bad,sizeof bad,"%s/bad.dat",argv[1]);urls[1]=bad;
    assert(remote_refresh(&c,urls,NULL,NULL,err,sizeof err)<0);
    assert(strstr(err,"Demos:")!=NULL);
    assert(c.records==before&&c.len==1&&!strcmp(c.records[0].name,"New.lha"));
    CoreJob cancel={yes,NULL,NULL};urls[1]=NULL;assert(remote_refresh(&c,urls,NULL,&cancel,err,sizeof err)<0);assert(c.records==before);
    char *encoded=remote_archive_url(url,"A & B.lha");assert(encoded&&strstr(encoded,"A%20%26%20B.lha"));free(encoded);
    assert(!remote_archive_url(url,"../bad.lha"));
    encoded=remote_record_url(url,&c.records[0],true);assert(encoded&&strstr(encoded,"A%20%26%20B/New.lha"));free(encoded);
    Record unsafe={.name="New.lha",.remote_folder="../bad"};assert(!remote_record_url(url,&unsafe,true));
    char dest[]="/tmp/whdget-download-XXXXXX";assert(mkdtemp(dest));
    Record test={.name="New.lha",.size=3,.crc=0xf007732d};char path[512];
    assert(remote_download(dest,"Nested/New.lha",&c.records[0],url,true,NULL,NULL,err,sizeof err)==PUBLISH_CREATED);
    snprintf(path,sizeof path,"%s/Nested/New.lha",dest);assert(unlink(path)==0);
    snprintf(path,sizeof path,"%s/Nested",dest);assert(rmdir(path)==0);
    assert(remote_download(dest,"Games/New.lha",&test,url,false,NULL,NULL,err,sizeof err)==PUBLISH_CREATED);
    assert(remote_download(dest,"Games/New.lha",&test,url,false,NULL,NULL,err,sizeof err)==PUBLISH_ALREADY_VALID);
    snprintf(path,sizeof path,"%s/Games/New.lha",dest);FILE *f=fopen(path,"rb");assert(f);char bytes[4]={0};assert(fread(bytes,1,3,f)==3);fclose(f);assert(!strcmp(bytes,"aaa"));
    Record wrong={.name="Bad.lha",.size=3,.crc=0xf007732d};
    assert(remote_download(dest,"Games/Bad.lha",&wrong,url,false,NULL,NULL,err,sizeof err)<0);
    snprintf(path,sizeof path,"%s/Games/Bad.lha",dest);assert(access(path,F_OK)<0);
    Record too_big={.name="Large.lha",.size=3,.crc=0xf007732d};
    assert(remote_download(dest,"Games/Large.lha",&too_big,url,false,NULL,NULL,err,sizeof err)<0);
    Record short_file={.name="Short.lha",.size=3,.crc=0xf007732d};
    assert(remote_download(dest,"Games/Short.lha",&short_file,url,false,NULL,NULL,err,sizeof err)<0);
    f=fopen(path,"wb");assert(f);assert(fputs("old",f)>=0);fclose(f);
    assert(remote_download(dest,"Games/Bad.lha",&wrong,url,false,NULL,NULL,err,sizeof err)<0);
    f=fopen(path,"rb");assert(f);memset(bytes,0,sizeof bytes);assert(fread(bytes,1,3,f)==3);fclose(f);assert(!strcmp(bytes,"old"));unlink(path);
    assert(remote_download(dest,"../New.lha",&test,url,false,NULL,NULL,err,sizeof err)<0);
    snprintf(path,sizeof path,"%s/link",dest);assert(symlink("/tmp",path)==0);
    assert(remote_download(dest,"link/New.lha",&test,url,false,NULL,NULL,err,sizeof err)<0);unlink(path);
    assert(remote_download(dest,"Games/New.lha",&test,url,false,NULL,&cancel,err,sizeof err)<0);
    snprintf(path,sizeof path,"%s/Games/New.lha",dest);unlink(path);snprintf(path,sizeof path,"%s/Games",dest);assert(rmdir(path)==0);assert(rmdir(dest)==0);
    char mag[512],updated[512];snprintf(mag,sizeof mag,"%s/mag.dat",argv[1]);snprintf(updated,sizeof updated,"%s/updated.dat",argv[1]);
    urls[4]=mag;assert(remote_refresh(&c,urls,NULL,NULL,err,sizeof err)==0&&c.loaded_mask==17&&c.len==2);
    before=c.records;uint64_t refreshed=c.refreshed_at;
    urls[0]=updated;urls[4]=bad;assert(remote_refresh(&c,urls,NULL,NULL,err,sizeof err)<0&&strstr(err,"Magazines:"));
    assert(c.records==before&&c.len==2&&c.refreshed_at==refreshed&&c.loaded_mask==17);
    assert(remote_refresh(&c,urls,NULL,&cancel,err,sizeof err)<0&&c.records==before);
    urls[4]=mag;assert(remote_refresh(&c,urls,NULL,NULL,err,sizeof err)==0&&c.len==2);
    core_clear(&c);curl_global_cleanup();return 0;
}
