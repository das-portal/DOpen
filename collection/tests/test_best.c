#include "best.h"
#include <assert.h>
#include <stdio.h>
#define R(s) {.name=s}
int main(void){
    assert(best_version_compare("v1.2","v1.10")<0);
    assert(best_version_compare("v1.10","v1.2")>0);
    assert(best_version_compare("v1.2-B","v1.2")<0);
    assert(best_version_compare("v1.2","v1.2a")<0);
    assert(best_version_compare("v1.2","v1.2.0")==0);
    Record records[]={
        R("Example_v1.2_1234.lha"),R("Example_v1.10_1234.lha"),
        R("Example_v1.20_1234_NoMusic.lha"),R("Example_v2.0-B_1234.lha"),
        R("Example_v1.10_1234_AGA.lha"),R("Example_v1.10_1234_NTSC.lha"),
        R("Example_v1.10_1234_De.lha"),R("Example_v1.10_1234_AltLevels.lha"),
        R("Example_v1.10_9999.lha"),R("Other_v1.0.lha"),
        R("DiskGame_v1.0_1Disk_1000.lha"),R("DiskGame_v1.0_2Disk_2000.lha"),
        R("DiskGame_v1.0_3Disk_Fr_3000.lha"),R("DiskGame_v1.0.lha"),
        R("Format_v1.0_Files_1111.lha"),R("Format_v1.0_Image_1111.lha"),
        R("Unknown_something.lha"),R("Example_v1.10_1234_MT32.lha"),
        {.name="Example_v1.2_1234.lha",.category=1},{.name="Example_v1.10_1234.lha",.category=1},
        {.name="Example_v1.10_1234.lha",.category=2},
        R("Tie_v1.0_Files_1234.lha"),{.name="Tie_v1.0_Image_1234.lha",.status=VALID}
    };
    enum{N=sizeof records/sizeof *records};bool eligible[N],keep[N];
    for(size_t i=0;i<N;i++)eligible[i]=true;
    assert(best_select(records,N,eligible,keep)==6);
    assert(!keep[0]&&keep[1]&&!keep[2]&&!keep[3]);
    for(size_t i=4;i<10;i++)assert(keep[i]);
    assert(!keep[10]);
    assert(keep[11]&&keep[12]&&keep[13]&&keep[14]&&!keep[15]&&keep[16]&&keep[17]);
    assert(keep[18]&&keep[19]&&keep[20]&&!keep[21]&&keep[22]);
    eligible[1]=false;
    assert(best_select(records,N,eligible,keep)==5&&keep[0]&&!keep[1]);
    /* An eligible singleton must never disappear, regardless of its ranking. */
    for(size_t i=0;i<N;i++){
        for(size_t j=0;j<N;j++)eligible[j]=i==j;
        assert(!best_select(records,N,eligible,keep));
        for(size_t j=0;j<N;j++)assert(keep[j]==eligible[j]);
    }
    /* Explicit disk families: one edition per disk count, identical
       install version and protected qualifiers. Preserve distinct IDs
       within a count, ambiguous families, and Early/Late editions. */
    Record disk[]={
        {.name="Disk_v1.0_1Disk_1000.lha",.status=VALID},R("Disk_v1.0_2Disk_2000.lha"),R("Disk_v1.0_3Disk_3000.lha"),
        R("Disk_v1.0_NTSC_2Disk_2000.lha"),R("Disk_v1.0_2Disk_De_2000.lha"),
        R("Disk_v1.0_2Disk_AGA_2000.lha"),R("Disk&Expansion_v1.0_2Disk_2000.lha"),
        R("SameCount_v1.0_1Disk_1111.lha"),R("SameCount_v1.0_1Disk_2222.lha"),R("SameCount_v1.0_2Disk_3333.lha"),
        R("DifferentVersion_v1.0_1Disk_1111.lha"),R("DifferentVersion_v2.0_2Disk_2222.lha"),
        R("Early_v1.0_Early1Disk_1111.lha"),R("Early_v1.0_Late2Disk_2222.lha"),
        R("Cut_v1.0_1Disk_NoMusic_1111.lha"),R("Cut_v1.0_2Disk_2222.lha"),
        R("Untagged_v1.0_1111.lha"),R("Untagged_v1.0_2Disk_2222.lha"),
        R("SameID_v1.0_1Disk_1111.lha"),R("SameID_v1.1_1Disk_1111.lha"),
        R("SameID_v1.1_1Disk_2222.lha"),
        R("FormatDisk_v1.0_1Disk_Files_1111.lha"),R("FormatDisk_v1.0_2Disk_2222.lha"),
        R("MemoryDisk_v1.0_1Disk_LowMem_1111.lha"),R("MemoryDisk_v1.0_2Disk_2222.lha")
    };
    enum{D=sizeof disk/sizeof *disk};
    bool dkeep[D],review[D];size_t winner[D];
    assert(best_select(disk,D,NULL,dkeep)==3);
    best_cleanup_map(disk,D,winner,review);
    assert(winner[0]==2&&winner[1]==2&&review[0]&&review[1]&&dkeep[2]);
    assert(winner[18]==19&&!review[18]);
    for(size_t i=0;i<D;i++){
        assert(dkeep[i]==(winner[i]==SIZE_MAX));
        if(i!=0&&i!=1&&i!=18)assert(dkeep[i]&&!review[i]);
        if(winner[i]!=SIZE_MAX)assert(winner[winner[i]]==SIZE_MAX);
    }
    Record hw[]={R("Lemmings2_v1.8_1MB_0351.lha"),R("Lemmings2_v1.8_512KB_0351.lha"),
        R("SlamTilt_v3.6_AGA_1151.lha"),R("SlamTilt_v3.6_AGA_2MB_1151.lha"),
        R("MortalKombat2_v1.4_1105.lha"),R("MortalKombat2_v1.4_1MB_1105.lha"),
        R("Settlers_v1.7_0143.lha"),R("Settlers_v1.7_LowMem_0143.lha"),
        R("WormsDirectorsCut_v1.3_AGA_0605.lha"),R("WormsDirectorsCut_v1.3_AGA_8MB_0605.lha"),R("WormsDirectorsCut_v1.3_AGA_12MB_0605.lha")};
    enum {H=sizeof hw/sizeof *hw};bool hkeep[H],pins[H]={0},mem[H];size_t hwinner[H];
    BestOptions expanded={BEST_EXPANDED,2048,131072},classic={BEST_CLASSIC,512,4096},chip_only={BEST_CLASSIC,2048,0};
    assert(best_select_profile(hw,H,NULL,hkeep,&expanded,NULL)==6);
    assert(hkeep[0]&&hkeep[2]&&hkeep[5]&&hkeep[6]&&hkeep[10]);
    best_cleanup_profile(hw,H,hwinner,NULL,mem,&expanded,NULL);assert(hwinner[1]==0&&mem[1]);
    best_select_profile(hw,H,NULL,hkeep,&classic,NULL);assert(hkeep[1]&&hkeep[4]&&hkeep[7]&&hkeep[8]&&hkeep[9]&&hkeep[10]);
    best_select_profile(hw,H,NULL,hkeep,&chip_only,NULL);assert(hkeep[3]&&!hkeep[2]);
    pins[1]=true;best_select_profile(hw,H,NULL,hkeep,&expanded,pins);assert(hkeep[1]&&!hkeep[0]);
    pins[0]=true;best_select_profile(hw,H,NULL,hkeep,&expanded,pins);assert(hkeep[1]&&hkeep[0]);
    puts("Best version selection: passed");
    return 0;
}
