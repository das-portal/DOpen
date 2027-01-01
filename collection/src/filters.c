#include "filters.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
const char *const filter_groups[]={"Category","System","Chipset","Audio","Memory","Other options","Language","TV standard"};
const size_t filter_group_count=sizeof filter_groups/sizeof *filter_groups;
const Filter filters[]={
    {"Games","Games",0},{"Demos","Demos",0},{"Beta games","Beta Games",0},{"Beta demos","Beta Demos",0},{"Magazines","Magazines",0},
    {"Amiga","Amiga",1},{"Arcadia","Arcadia",1},{"CD32","CD32",1},{"CDTV","CDTV",1},{"CD-ROM","CDROM|CD",1},
    {"AGA","AGA",2},{"ECS / OCS","ECS|OCS|NONAGA",2},{"PAL","PAL",7},{"NTSC","NTSC",7},
    {"MT-32","MT32",3},{"No music","NoMusic",3},{"No speech","NoSpeech",3},{"No voice","NoVoice",3},
    {"Chip","Chip|Slow|1MBChip",4},{"Fast","Fast",4},{"512K","512K",4},{"512KB","512KB",4},{"1MB","1MB|1MBChip",4},{"1MB Chip","1MBChip",4},{"1.5MB","1.5MB|15MB|1_5MB",4},{"2MB","2MB",4},{"8MB","8MB",4},{"12MB","12MB",4},{"LowMem","LowMem",4},{"SlowMem","SlowMem|Slow",4},
    {"Files","Files",5},{"Image","Image",5},{"1 disk","1Disk|1Disks",5},{"2 disks","2Disk|2Disks|Early2Disk|Late2Disk",5},{"3 disks","3Disk|3Disks",5},{"4 disks","4Disk|4Disks",5},{"Hi-res","HiRes",5},{"Lo-res","LoRes",5},{"No movie","NoMovie",5},{"No intro","NoIntro",5},{"Pre-release","PreRelease",5},{"Preview","Preview",5},{"Enhanced","Enhanced",5},{"Game demo","GameDemo",5},{"Censored","Censored",5},{"Uncensored","Uncensored|Uncut",5},
    {"Croatian","Hr|Cr|Croatian",6},{"Czech","Cz|Czech",6},{"Greek","Gr|Greek",6},{"Danish","Dk|Danish",6},{"Italian","It|Italian",6},{"Dutch","Nl|Dutch",6},{"Multi","Multi",6},{"English","En|English",6},{"Polish","Pl|Polish",6},{"Finnish","Fi|Finnish",6},{"Spanish","Es|Spanish",6},{"French","Fr|French",6},{"Swedish","Se|Swedish",6},{"German","De|German",6},{"Turkish","Tr|Turkish",6},
    {"Unknown language","",6},{"Unknown TV standard","",7},{"Unknown chipset","",2}
};
const size_t filter_count=sizeof filters/sizeof *filters;
_Static_assert(sizeof filters/sizeof *filters <=64,"filter bitset is too small");
static bool token(const char *name,const char *pattern,size_t n) {
    /* Ignore title before first underscore: a game called 'Preview' is not a preview. */
    const char *p=strchr(name,'_');
    if(!p)return false;
    for(;*p;p++)if(!isalnum((unsigned char)*p) && !strncasecmp(p+1,pattern,n) &&
        !isalnum((unsigned char)p[n+1]))return true;
    return false;
}
static bool any(const char *name,const char *patterns) {
    const char *p=patterns;
    while(*p){const char *end=strchr(p,'|');size_t n=end?(size_t)(end-p):strlen(p);
        if(token(name,p,n))return true;
        if(!end)break;
        p=end+1;
    }return false;
}
/* A Retroplay multilingual suffix can concatenate language codes, e.g.
 * EnFrDe. Recognise complete title-case sequences containing known codes,
 * never an arbitrary substring of a name or an unrelated metadata token. */
static uint64_t language_code(const char *p) {
    for(size_t i=0;i<filter_count;i++){
        if(filters[i].group!=6)continue;
        const char *q=filters[i].token;
        while(*q){
            const char *end=strchr(q,'|');size_t n=end?(size_t)(end-q):strlen(q);
            if(n==2&&!strncasecmp(q,p,2))return UINT64_C(1)<<i;
            if(!end)break;
            q=end+1;
        }
    }
    return 0;
}
static uint64_t combined_languages(const char *name){
    uint64_t tags=0;const char *p=strchr(name,'_');
    if(!p)return 0;
    while(*p){
        while(*p&&!isalnum((unsigned char)*p))p++;
        const char *start=p;
        while(isalnum((unsigned char)*p))p++;
        size_t n=(size_t)(p-start);
        if(n<4||n%2)continue;
        uint64_t combined=0;bool unknown=false;
        for(size_t k=0;k<n;k+=2){
            /* Concatenated codes conventionally use title case. */
            if(!isupper((unsigned char)start[k])||!islower((unsigned char)start[k+1])){combined=0;break;}
            uint64_t bit=language_code(start+k);
            if(!bit)unknown=true;
            combined|=bit;
        }
        if(combined)tags|=combined|(unknown?FILTER_LANG_UNKNOWN:0);
    }
    return tags;
}
static bool title_suffix(const char *name,const char *suffix) {
    const char *end=strchr(name,'_');
    if(!end)end=strrchr(name,'.');
    if(!end)return false;
    size_t len=(size_t)(end-name),n=strlen(suffix);
    return len>n&&!strncasecmp(end-n,suffix,n);
}
uint64_t filter_tags_mode(const char *name,const char *category,bool inferred) {
    uint64_t tags=0,system=0,lang=0;
    for(size_t i=0;i<filter_count;i++){
        const Filter *f=&filters[i];uint64_t bit=UINT64_C(1)<<i;
        bool match=f->group==0?!strcasecmp(category,f->token):any(name,f->token);
        if(match){tags|=bit;if(f->group==1)system|=bit;if(f->group==6)lang|=bit;}
    }
    if(!system)tags|=UINT64_C(1)<<5;
    /* Ordinary Amiga releases default to OCS/ECS and PAL when no
       contrary tag is present. CD32 is AGA hardware. The two facets
       are separate filter groups, so PAL + AGA means both. */
    const uint64_t aga=UINT64_C(1)<<10,ecs=UINT64_C(1)<<11;
    const uint64_t pal=UINT64_C(1)<<12,ntsc=UINT64_C(1)<<13;
    if(tags&(UINT64_C(1)<<7))tags|=aga;
    if(!(tags&(aga|ecs)))tags|=inferred?ecs:FILTER_CHIP_UNKNOWN;
    if(!(tags&(pal|ntsc)))tags|=inferred?pal:FILTER_TV_UNKNOWN;
    /* Preview and playable game demo are commonly attached to the
       title rather than a metadata token; limit Demo to games. */
    if(title_suffix(name,"Preview"))tags|=UINT64_C(1)<<41;
    if((!strcasecmp(category,"Games")||!strcasecmp(category,"Beta Games"))&&
       title_suffix(name,"Demo"))tags|=UINT64_C(1)<<43;
    const uint64_t english=UINT64_C(1)<<53,multi=UINT64_C(1)<<52;
    lang|=combined_languages(name);
    /* Retroplay convention: English is unmarked. This is a filename
       default, not a verified claim about the contents of an archive. */
    /* Unrecognised plausible two-letter suffixes are not English. No
       content claims are made about unknown codes (including Pt/Ja/Ru). */
    bool unknown=false;const char *p=strchr(name,'_');
    for(;p&&*p;p++)if(*p=='_'&&isupper((unsigned char)p[1])&&islower((unsigned char)p[2])&&
        (p[3]=='_'||p[3]=='.'||!p[3])&&!language_code(p+1))unknown=true;
    if(unknown)lang|=FILTER_LANG_UNKNOWN;
    if(!lang)lang=inferred?english:FILTER_LANG_UNKNOWN;
    uint64_t specific=lang&~multi;
    if(specific&&(specific&(specific-1)))lang|=multi;
    tags|=lang;
    return tags;
}
uint64_t filter_tags(const char *name,const char *category){return filter_tags_mode(name,category,true);}
bool filter_match_scope(uint64_t tags,uint64_t excluded){
    const uint64_t multi=UINT64_C(1)<<52;
    const uint64_t language=((UINT64_C(1)<<61)-1)&~((UINT64_C(1)<<46)-1);
    const uint64_t tv=(UINT64_C(1)<<12)|(UINT64_C(1)<<13)|FILTER_TV_UNKNOWN;
    const uint64_t l=language|FILTER_LANG_UNKNOWN;
    uint64_t present=tags&l;
    /* Multi is a fallback only when no named supported language exists. */
    if(present&~multi)present&=~multi;
    if(present&&!(present&~excluded))return false;
    if((tags&tv)&&!(tags&tv&~excluded))return false;
    return !(tags&excluded&~(l|tv));
}
uint64_t filter_all_mask(void) {
    return UINT64_MAX >> (64-filter_count);
}
bool filter_match(uint64_t tags,uint64_t excluded) {
    return (tags&excluded)==0;
}
const char *filter_platform(uint64_t tags) {
    for(size_t i=6;i<10;i++)if(tags&(UINT64_C(1)<<i))return filters[i].label;
    return tags&(UINT64_C(1)<<10)?"Amiga AGA":tags&FILTER_CHIP_UNKNOWN?"Amiga (chipset unknown)":"Amiga";
}
void filter_version(const char *name,char *out,size_t cap) {
    if(!cap)return;
    *out=0;
    for(const char *p=name; (p=strchr(p,'_'));p++){
        if((p[1]!='v'&&p[1]!='V')||!isdigit((unsigned char)p[2]))continue;
        const char *end=p+2;
        while(isdigit((unsigned char)*end)||(*end=='.'&&isdigit((unsigned char)end[1])))end++;
        if(isalnum((unsigned char)*end))continue;
        snprintf(out,cap,"%.*s",(int)(end-p-1),p+1);return;
    }
}
