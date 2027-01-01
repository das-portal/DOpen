#define _XOPEN_SOURCE 700
#include "core.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
static void put(const char *path,const char *data){FILE *f=fopen(path,"wb");assert(f);assert(fputs(data,f)>=0);assert(!fclose(f));}
static bool cancel(void *d){(void)d;return true;}
int main(void){
    char base[]="/tmp/whdget-snapshot-XXXXXX";assert(mkdtemp(base));
    char root[256],moved[256],dat[256],snap[256],a[512],b[512],other[512];
    snprintf(root,sizeof root,"%s/games",base);snprintf(moved,sizeof moved,"%s/moved",base);
    snprintf(dat,sizeof dat,"%s/input.dat",base);snprintf(snap,sizeof snap,"%s/inventory.xml",base);
    snprintf(a,sizeof a,"%s/A.lha",root);snprintf(b,sizeof b,"%s/B.lha",root);snprintf(other,sizeof other,"%s/Unknown.lha",root);
    assert(!mkdir(root,0700));put(a,"aaa");put(b,"aaa");put(other,"unknown");
    put(dat,"<datafile><machine name='0'><rom name='A.lha' size='3' crc='f007732d'/><rom name='B.lha' size='3' crc='f007732d'/></machine></datafile>");
    Catalogue c={0},restored={0};assert(!core_load(&c,dat,NULL));assert(!core_scan(&c,root,NULL));
    assert(c.checked==2&&c.reused==0&&c.unknown_len==1&&c.scan_root);
    c.inferred_mask=1;c.refreshed_at=12345;assert(!core_snapshot_save(&c,snap));assert(!core_snapshot_load(&restored,snap,root,NULL));assert(restored.loaded_mask==1&&restored.inferred_mask==1&&restored.refreshed_at==12345);
    assert(restored.len==2&&restored.records[0].status==VALID&&restored.records[0].fingerprint&&restored.unknown_len==1);
    assert(!strcmp(restored.records[0].remote_folder,"0"));
    assert(!core_scan_quick(&restored,root,NULL));assert(restored.checked==0&&restored.reused==2);
    put(a,"bbb");assert(!core_scan_quick(&restored,root,NULL));
    assert(restored.checked==1&&restored.reused==1&&restored.records[0].status==WRONG_CRC);
    assert(restored.records[0].crc==0xf007732d&&restored.records[0].observed_crc!=restored.records[0].crc);
    assert(!unlink(b));assert(!core_scan_quick(&restored,root,NULL));assert(restored.records[1].status==MISSING);
    CoreJob ctl={cancel,NULL,NULL};Record *prev=restored.records;
    assert(core_scan_quick(&restored,root,&ctl)<0&&restored.records==prev);
    assert(core_snapshot_load(&restored,snap,root,&ctl)<0&&restored.records==prev);
    assert(!rename(root,moved));assert(!mkdir(root,0700));
    assert(core_scan_quick(&restored,root,NULL)<0&&restored.records==prev);
    assert(!rmdir(root));assert(!rename(moved,root));
    /* Changed DAT CRC prevents reusing stale observations; unchanged entries retain them. */
    put(dat,"<datafile><machine><rom name='A.lha' size='3' crc='4065cf0d'/><rom name='B.lha' size='3' crc='f007732d'/><rom name='C.lha' size='3' crc='f007732d'/></machine></datafile>");
    assert(!core_load_category(&restored,dat,0,NULL));assert(restored.records[0].dat_changed&&!restored.records[0].fingerprint&&restored.records[2].dat_new);
    assert(!core_scan_quick(&restored,root,NULL));assert(restored.checked==1&&restored.records[0].status==VALID);
    prev=restored.records;put(snap,"<whdget schema='1'><rom name='broken'/></whdget>");
    assert(core_snapshot_load(&restored,snap,root,NULL)<0&&restored.records==prev);
    assert(!core_scan(&restored,root,NULL)&&restored.checked==1&&restored.reused==0);
    core_clear(&c);core_clear(&restored);
    assert(!unlink(a)&&!unlink(other)&&!unlink(dat)&&!unlink(snap)&&!rmdir(root)&&!rmdir(base));
    puts("Snapshot and incremental scan: restore, reused CRC, changes, removals, cancellation, volume identity, DAT changes, corrupt cache and full verify passed");return 0;
}
