#define _XOPEN_SOURCE 700
#include "core.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static void put(const char *path,const char *data){FILE *f=fopen(path,"wb");assert(f);assert(fputs(data,f)>=0);assert(fclose(f)==0);}
static bool yes(void *data){(void)data;return true;}
typedef struct {unsigned checks,limit;} Cancel;
static bool after(void *data){Cancel *c=data;return ++c->checks>=c->limit;}
int main(void) {
    char dir[]="/tmp/whdget-session-XXXXXX";assert(mkdtemp(dir));
    char dat[256],bad[256],file[256],archive_dir[256];
    snprintf(dat,sizeof dat,"%s/catalogue.dat",dir);snprintf(bad,sizeof bad,"%s/bad.dat",dir);
    snprintf(file,sizeof file,"%s/A.lha",dir);snprintf(archive_dir,sizeof archive_dir,"%s/absent",dir);
    put(dat,"<datafile><machine><rom name='A.lha' size='3' crc='f007732d'/></machine></datafile>");
    put(bad,"<datafile><machine><rom name='B.lha' size='1'/></machine></datafile>");
    put(file,"aaa");
    Catalogue c={0};assert(core_load(&c,dat,NULL)==0);assert(c.len==1);
    assert(core_scan(&c,dir,NULL)==0);assert(c.records[0].status==VALID);
    assert(c.records[0].has_observed_crc&&c.records[0].crc==c.records[0].observed_crc);
    Record *before=c.records;
    assert(core_load(&c,bad,NULL)<0);assert(c.records==before&&c.records[0].status==VALID);
    assert(core_scan(&c,archive_dir,NULL)<0);assert(c.records==before&&c.records[0].status==VALID);
    CoreJob cancel={yes,NULL,NULL};
    assert(core_load(&c,dat,&cancel)<0);assert(c.records==before);
    assert(core_scan(&c,dir,&cancel)<0);assert(c.records==before);
    Cancel state={0,3};CoreJob later={after,NULL,&state};
    assert(core_load(&c,dat,&later)<0);assert(c.records==before);
    put(file,"bbb");assert(core_scan(&c,dir,NULL)==0);
    assert(c.records[0].status==WRONG_CRC&&c.records[0].has_observed_crc);
    assert(c.records[0].crc==0xf007732d&&c.records[0].observed_crc!=c.records[0].crc);
    assert(core_scan(&c,dir,NULL)==0&&c.records[0].matches==1);
    put(bad,"<datafile><machine><rom name='B.lha' size='1' crc='00000000'/></machine></datafile>");
    assert(core_load_category(&c,bad,1,NULL)==0);assert(c.len==2&&c.records[1].category==1);
    put(dat,"<datafile><machine name='0'><rom name='A.lha' size='3' crc='4065cf0d'/></machine></datafile>");
    assert(core_load_category(&c,dat,2,NULL)==0&&c.len==3);
    assert(c.records[0].category==0&&c.records[1].category==2);
    assert(!strcmp(c.records[1].remote_folder,"0"));
    assert(core_scan(&c,dir,NULL)==0);
    assert(c.records[0].status==MISSING&&c.records[1].status==VALID);
    put(file,"aaa");assert(core_scan(&c,dir,NULL)==0);
    assert(c.records[0].status==VALID&&c.records[1].status==MISSING);
    put(dat,"<datafile><machine><rom name='A.lha' size='3' crc='f007732d'/><rom name='A.lha' size='3' crc='f007732d'/></machine></datafile>");
    before=c.records;assert(core_load_category(&c,dat,2,NULL)<0&&c.records==before&&c.len==3);
    core_clear(&c);assert(unlink(dat)==0);assert(unlink(bad)==0);assert(unlink(file)==0);assert(rmdir(dir)==0);
    return 0;
}
