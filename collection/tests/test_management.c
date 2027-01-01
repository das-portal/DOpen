#include "management.h"
#include "cleanup.h"
#include <assert.h>
#include <stdio.h>
#define R(name_,status_,cat_,path_) {.name=name_,.status=status_,.category=cat_,.local_path=path_,.matches=1,.size=3}
int main(void){
    Record r[]={
        R("Broken_v1.0.lha",WRONG_CRC,0,"/a"),
        R("Demo_v1.0.lha",MISSING,1,NULL),
        R("Game_v1.0_1234.lha",VALID,0,"/b"),
        R("Game_v2.0_1234.lha",MISSING,0,NULL),
        R("Other_v1.0_1111.lha",VALID,0,"/c"),
        R("Other_v2.0_1111.lha",VALID,0,"/d"),
        R("Other_v2.0_AGA_1111.lha",MISSING,0,NULL),
    };
    Catalogue c={.records=r,.len=7};
    bool eligible[]={1,1,1,1,1,1,1},pins[7]={0};unsigned flags[7];Management m;
    BestOptions o={BEST_EXPANDED,2048,128*1024};
    management_measure(&c,eligible,&o,pins,true,flags,&m);
    assert(m.total[0]==4&&m.present[0]==2&&m.total[1]==1&&m.present[1]==0);
    assert(m.issues[MG_GAMES]==2&&m.issues[MG_DEMOS]==1&&m.issues[MG_MISSING]==2);
    assert(m.issues[MG_REPAIR]==1&&m.issues[MG_BETTER]==1&&m.issues[MG_EXTRA]==1);
    assert(flags[3]&MG_BIT(MG_BETTER));assert(!(flags[3]&MG_BIT(MG_MISSING)));
    assert(flags[4]&MG_BIT(MG_EXTRA));assert(m.bytes==9);
    CleanupPair pairs[7];assert(cleanup_plan_scope(&c,pairs,&o,pins,eligible)==1&&pairs[0].candidate==4);
    r[3].status=WRONG_CRC;r[3].local_path="/damaged";
    management_measure(&c,eligible,&o,pins,true,flags,&m);
    assert((flags[3]&MG_BIT(MG_REPAIR))&&!(flags[3]&(MG_BIT(MG_BETTER)|MG_BIT(MG_MISSING))));
    r[3].status=MISSING;r[3].local_path=NULL;
    eligible[5]=false;management_measure(&c,eligible,&o,pins,true,flags,&m);
    assert(!m.issues[MG_EXTRA]&&cleanup_plan_scope(&c,pairs,&o,pins,eligible)==0);
    pins[2]=true;management_measure(&c,eligible,&o,pins,true,flags,&m);assert(!m.issues[MG_BETTER]);
    management_measure(&c,eligible,&o,pins,false,flags,&m);assert(!m.issues[MG_MISSING]&&!m.issues[MG_EXTRA]);
    Record all[]={
        R("AGame_v1.0.lha",VALID,0,"/a"),
        R("B_Demo_v1.0.lha",VALID,1,"/b"),
        R("C_Beta_v1.0.lha",VALID,2,"/c"),
        R("D_Demo_v1.0.lha",MISSING,3,NULL),
        R("E_Magazine_v1.0.lha",MISSING,4,NULL),
        R("F_Magazine_v2.0.lha",MISSING,4,NULL),
    };
    Catalogue a={.records=all,.len=6,.loaded_mask=31};bool scope[]={1,1,1,1,1,1};unsigned f[6];
    management_measure_policy(&a,scope,&o,NULL,true,false,f,&m);
    assert(m.total[4]==2&&m.present[0]==1&&m.present[1]==1&&m.present[2]==1&&m.present[3]==0);
    assert(m.issues[MG_MAGAZINES]==2&&m.issues[MG_BETA_DEMOS]==1&&m.issues[MG_MISSING]==3);
    assert(m.by_category[4][MG_MISSING]==2&&m.by_category[3][MG_MISSING]==1);
    scope[4]=scope[5]=false;management_measure_policy(&a,scope,&o,NULL,true,false,f,&m);
    assert(!m.total[4]&&m.issues[MG_MISSING]==1);
    Record formats[]={R("Game_v1.0_Files_1234.lha",MISSING,0,NULL),R("Game_v1.0_Image_1234.lha",VALID,0,"/image")};
    a=(Catalogue){.records=formats,.len=2};management_measure_policy(&a,scope,&o,NULL,true,true,f,&m);
    assert(m.total[0]==1&&m.present[0]==1&&!m.issues[MG_BETTER]&&!m.issues[MG_MISSING]);
    management_measure_policy(&a,scope,&o,NULL,true,false,f,&m);
    assert(m.total[0]==2&&m.present[0]==1&&m.issues[MG_MISSING]==1);
    puts("Collection dashboard: distinct platforms, games/demos, missing vs damaged vs better, scoped duplicates, pins and unchecked state passed");
}
