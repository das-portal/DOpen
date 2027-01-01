#define _POSIX_C_SOURCE 200809L
#include "layout.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(void){
    Layout l;layout_defaults(&l);PathPlan p={0};char err[100];
    Record rows[508]={0};Catalogue c={.records=rows,.len=508,.cap=508};
    for(size_t i=0;i<c.len;i++){char buf[40];snprintf(buf,sizeof buf,"A%03zu_v1.lha",i);rows[i].name=strdup(buf);}
    l.mode=LAYOUT_CATEGORY_ALPHA;l.folder_cap=254;
    assert(!layout_build(&p,&c,&l,err,sizeof err));
    assert(!strcmp(p.paths[252],"Games/A/1/A252_v1.lha"));
    assert(!strcmp(p.paths[253],"Games/A/1/A253_v1.lha"));
    assert(!strcmp(p.paths[254],"Games/A/2/A254_v1.lha"));
    assert(!strcmp(p.paths[507],"Games/A/2/A507_v1.lha"));
    rows[1].status=VALID;assert(!layout_build(&p,&c,&l,err,sizeof err));
    assert(!strcmp(p.paths[254],"Games/A/2/A254_v1.lha"));
    for(size_t i=0;i<c.len;i++)free(rows[i].name);
    layout_clear(&p);
    Record small[]={{.name="2Game_De.lha",.category=1},{.name="Example_En.lha",.category=0}};
    c=(Catalogue){.records=small,.len=2,.cap=2};l.folder_cap=0;l.split_languages=true;
    assert(!layout_build(&p,&c,&l,err,sizeof err));assert(!strcmp(p.paths[0],"Demos/German/0-9/2Game_De.lha"));
    l.mode=LAYOUT_ALPHA;assert(!layout_build(&p,&c,&l,err,sizeof err));assert(!strcmp(p.paths[0],"German/0-9/2Game_De.lha"));
    l.mode=LAYOUT_FLAT;l.split_languages=false;assert(!layout_build(&p,&c,&l,err,sizeof err));assert(!strcmp(p.paths[0],small[0].name));
    strcpy(l.folders[0],"../bad");assert(layout_build(&p,&c,&l,err,sizeof err)<0);assert(!strcmp(p.paths[0],small[0].name));
    layout_clear(&p);return 0;
}
