#include "filters.h"
#include <assert.h>
#include <string.h>
int main(void) {
    uint64_t t=filter_tags("Example_v1.2_AGA_12MB_De.lha","Games");
    assert(filter_count>=60);
    assert(t&(UINT64_C(1)<<10));
    assert(t&(UINT64_C(1)<<27));
    assert(!(t&(UINT64_C(1)<<25)));
    assert(t&(UINT64_C(1)<<59));
    assert(filter_match(t,0));
    assert(!filter_match(t,(UINT64_C(1)<<10)|(UINT64_C(1)<<59)));
    assert(filter_match(t,UINT64_C(1)<<25));
    assert(filter_match(t,UINT64_C(1)<<2));
    assert(!strcmp(filter_platform(t),"Amiga AGA"));
    char v[24];filter_version("Example_v1.2_AGA.lha",v,sizeof v);assert(!strcmp(v,"v1.2"));
    filter_version("Example_Preview.lha",v,sizeof v);assert(!*v);
    const uint64_t english=UINT64_C(1)<<53,multi=UINT64_C(1)<<52;
    const uint64_t german=UINT64_C(1)<<59,french=UINT64_C(1)<<57;
    assert(!filter_match(filter_tags("Example_v1.0.lha","Games"),english));
    assert(!filter_match(filter_tags("Example_v1.0_En.lha","Games"),english));
    assert(filter_match(filter_tags("Example_v1.0_De.lha","Games"),english));
    assert(filter_match(filter_tags("Example_v1.0_Dk.lha","Games"),english));
    assert(filter_match(filter_tags("Example_v1.0_Pl.lha","Games"),english));
    assert(filter_match(filter_tags("Example_v1.0_Hr.lha","Games"),english));
    assert(filter_match(filter_tags("Example_v1.0_Tr.lha","Games"),english));
    t=filter_tags("Example_v1.0_EnFrDe.lha","Games");
    assert((t&(english|multi|german|french))==(english|multi|german|french));
    t=filter_tags("Example_v1.0_DeFrIt.lha","Games");
    assert(!(t&english)&&(t&multi)&&(t&german)&&(t&french));
    assert(filter_match(filter_tags("Example_v1.0_Multi.lha","Games"),english));
    assert(!filter_match(filter_tags("GermanGame_v1.0_Enhanced.lha","Games"),english));
    const uint64_t aga=UINT64_C(1)<<10,ecs=UINT64_C(1)<<11,pal=UINT64_C(1)<<12,ntsc=UINT64_C(1)<<13;
    t=filter_tags("Example_v1.0.lha","Games");assert((t&(aga|ecs|pal|ntsc))==(ecs|pal));
    t=filter_tags("Example_v1.0_AGA_NTSC.lha","Games");
    assert((t&(aga|ecs|pal|ntsc))==(aga|ntsc));
    assert(!filter_match(t,aga|pal));assert(!filter_match(t,ecs|ntsc));
    assert(!filter_match(t,aga|ntsc));assert(filter_match(t,ecs|pal));
    t=filter_tags("Example_v1.0_CD32.lha","Games");
    assert((t&(aga|ecs|pal|ntsc))==(aga|pal));
    t=filter_tags("Example_v1.0_NONAGA_NTSC.lha","Games");
    assert((t&(aga|ecs|pal|ntsc))==(ecs|ntsc));
    assert(!filter_match(t,ecs|pal));
    /* Every visible checkbox has a positive synthetic regression case,
       including current spelling aliases and default tags. */
    const char *examples[]={
      "Example_v1.lha","Example_v1.lha","Example_v1.lha","Example_v1.lha","Example_v1.lha",
      "Example_v1.lha","Example_v1_Arcadia.lha","Example_v1_CD32.lha","Example_v1_CDTV.lha","Example_v1_CD.lha",
      "Example_v1_AGA.lha","Example_v1.lha","Example_v1.lha","Example_v1_NTSC.lha",
      "Example_v1_MT32.lha","Example_v1_NoMusic.lha","Example_v1_NoSpeech.lha","Example_v1_NoVoice.lha",
      "Example_v1_Chip.lha","Example_v1_Fast.lha","Example_v1_512k.lha","Example_v1_512kb.lha",
      "Example_v1_1Mb.lha","Example_v1_1MbChip.lha","Example_v1_15MB.lha","Example_v1_2MB.lha",
      "Example_v1_8MB.lha","Example_v1_12MB.lha","Example_v1_LowMem.lha","Example_v1_Slow.lha",
      "Example_v1_Files.lha","Example_v1_Image.lha","Example_v1_1Disk.lha","Example_v1_Early2Disk.lha",
      "Example_v1_3Disk.lha","Example_v1_4Disk.lha","Example_v1_HiRes.lha","Example_v1_LoRes.lha",
      "Example_v1_NoMovie.lha","Example_v1_NoIntro.lha","Example_v1_PreRelease.lha","ExamplePreview_v1.lha",
      "Example_v1_Enhanced.lha","ExampleDemo_v1.lha","Example_v1_Censored.lha","Example_v1_Uncut.lha",
      "Example_v1_Hr.lha","Example_v1_Cz.lha","Example_v1_Gr.lha","Example_v1_Dk.lha",
      "Example_v1_It.lha","Example_v1_Nl.lha","Example_v1_EnFrDe.lha","Example_v1.lha",
      "Example_v1_Pl.lha","Example_v1_Fi.lha","Example_v1_Es.lha","Example_v1_Fr.lha",
      "Example_v1_Se.lha","Example_v1_De.lha","Example_v1_Tr.lha","Example_v1_Pt.lha","Example_v1.lha","Example_v1.lha"
    };
    const char *cats[]={"Games","Demos","Beta Games","Beta Demos","Magazines"};
    assert(sizeof examples/sizeof *examples==filter_count);
    const uint64_t all=filter_all_mask();
    for(size_t i=0;i<filter_count;i++){
        uint64_t tags=filter_tags_mode(examples[i],i<5?cats[i]:"Games",i<61);
        assert(tags&(UINT64_C(1)<<i));
        assert(!filter_match(tags,UINT64_C(1)<<i));
        assert(!filter_match(tags,all));
        assert(filter_match(tags,0));
        assert(filter_match(tags,all&~tags));
    }
    /* A typical collection: only permitted category, system, chipset,
       television and language tags are unchecked. Any excluded optional
       feature or secondary language must still hide the record. */
    uint64_t allowed=(UINT64_C(1)<<0)|(UINT64_C(1)<<5)|ecs|aga|pal|english;
    uint64_t excluded=all&~allowed;
    assert(filter_match(filter_tags("Example_v1.lha","Games"),excluded));
    assert(filter_match(filter_tags("Example_v1_AGA.lha","Games"),excluded));
    assert(!filter_match(filter_tags("Example_v1_NTSC.lha","Games"),excluded));
    assert(!filter_match(filter_tags("Example_v1_De.lha","Games"),excluded));
    assert(!filter_match(filter_tags("Example_v1_EnFrDe.lha","Games"),excluded));
    assert(!filter_match(filter_tags("Example_v1_NoMusic.lha","Games"),excluded));
    assert(!filter_match(filter_tags("Example_v1.lha","Demos"),excluded));
    assert(!filter_match(filter_tags("Example_v1_CD32.lha","Games"),excluded));
    assert(!filter_match(filter_tags("Example_v1.lha","Games"),excluded|pal));
    assert(filter_match(filter_tags("Example_v1_Uncensored.lha","Games"),UINT64_C(1)<<44));
    assert(filter_match(filter_tags("ExampleDemo_v1.lha","Demos"),UINT64_C(1)<<43));
    assert(filter_match(filter_tags("Example_v1_512kb.lha","Games"),UINT64_C(1)<<20));
    assert(filter_match_scope(filter_tags("Example_v1_EnFr.lha","Games"),french));
    assert(!filter_match_scope(filter_tags("Example_v1_EnFr.lha","Games"),english|french));
    assert(filter_match_scope(filter_tags("Example_v1_PAL_NTSC.lha","Games"),ntsc));
    assert(!filter_match_scope(filter_tags("Example_v1_PAL_NTSC.lha","Games"),pal|ntsc));
    t=filter_tags_mode("Unknown_v1.lha","Games",false);
    assert((t&(FILTER_LANG_UNKNOWN|FILTER_TV_UNKNOWN|FILTER_CHIP_UNKNOWN))==(FILTER_LANG_UNKNOWN|FILTER_TV_UNKNOWN|FILTER_CHIP_UNKNOWN));
    assert(!(t&(english|pal|ecs)));
    assert(filter_tags("Unknown_v1_Ja.lha","Games")&FILTER_LANG_UNKNOWN);
    assert(filter_tags("Unknown_v1_Ru.lha","Games")&FILTER_LANG_UNKNOWN);
    assert(filter_match_scope(t,english|pal|ecs));
    t=filter_tags("Example_v1_EnPt.lha","Games");
    assert((t&(english|FILTER_LANG_UNKNOWN|multi))==(english|FILTER_LANG_UNKNOWN|multi));
    assert(filter_match_scope(t,english));
    assert(filter_match_scope(t,FILTER_LANG_UNKNOWN));
    assert(!filter_match_scope(t,english|FILTER_LANG_UNKNOWN));
    return 0;
}
