#define _POSIX_C_SOURCE 200809L
#include "best.h"
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    size_t index;
    unsigned category,version[6],letter,omissions,memory,format,disks,ram,mem_flags;
    int compatible,quality;
    bool pinned;
    bool beta,early,late,installed;
    char *key,*strict_key;
    const char *name;
} Candidate;

static bool one_of(const char *token,const char *const options[]){
    for(size_t i=0;options[i];i++)if(!strcasecmp(token,options[i]))return true;
    return false;
}
/* Numeric WHDLoad versions, optional letter revision or explicit -B beta.
 * Unknown formats are intentionally not collapsed. */
static bool version_parse(const char *s,Candidate *c){
    if((*s!='v'&&*s!='V')||!isdigit((unsigned char)s[1]))return false;
    s++;
    for(size_t i=0;i<6;i++){
        unsigned n=0;
        do{
            unsigned digit=(unsigned)(*s-'0');
            if(n>(UINT32_MAX-digit)/10)return false;
            n=n*10+digit;s++;
        }while(isdigit((unsigned char)*s));
        c->version[i]=n;
        if(*s!='.')break;
        if(i==5||!isdigit((unsigned char)s[1]))return false;
        s++;
    }
    if(!strcasecmp(s,"-B")||!strcasecmp(s,"-beta")){c->beta=true;return true;}
    if(isalpha((unsigned char)*s)&&!s[1]){c->letter=(unsigned)tolower((unsigned char)*s);return true;}
    return !*s;
}
int best_version_compare(const char *a,const char *b){
    Candidate x={0},y={0};
    bool ax=version_parse(a,&x),by=version_parse(b,&y);
    if(ax!=by)return ax?1:-1;
    if(!ax)return strcasecmp(a,b);
    for(size_t i=0;i<6;i++)if(x.version[i]!=y.version[i])return x.version[i]>y.version[i]?1:-1;
    if(x.beta!=y.beta)return x.beta?-1:1;
    return (x.letter>y.letter)-(x.letter<y.letter);
}
static unsigned disk_count(const char *s,bool *early,bool *late){
    if(!strncasecmp(s,"Early",5)){*early=true;s+=5;}
    else if(!strncasecmp(s,"Late",4)){*late=true;s+=4;}
    if(*s<'1'||*s>'4')return 0;
    if(strcasecmp(s+1,"Disk")&&strcasecmp(s+1,"Disks"))return 0;
    return (unsigned)(*s-'0');
}
/* A single catalogue release identifier or an ampersand-separated set.
 * These stay in the key except for explicitly disk-count-tagged editions,
 * where differing disk media normally carry different catalogue IDs. */
static bool release_id(const char *s){
    unsigned digits=0;
    for(;*s;s++){
        if(isdigit((unsigned char)*s)){digits++;continue;}
        if(*s!='&'||digits!=4)return false;
        digits=0;
    }
    return digits==4;
}
static int part_compare(const void *a,const void *b){
    return strcasecmp(*(const char *const *)a,*(const char *const *)b);
}
enum { MEM_LOW=1,MEM_FAST=2,MEM_CHIP=4 };
static void memory_tag(Candidate *c,const char *p){
    if(!strcasecmp(p,"LowMem")||!strcasecmp(p,"SlowMem")||!strcasecmp(p,"Slow"))c->mem_flags|=MEM_LOW;
    else if(!strcasecmp(p,"Fast"))c->mem_flags|=MEM_FAST;
    else if(!strcasecmp(p,"Chip"))c->mem_flags|=MEM_CHIP;
    else if(!strcasecmp(p,"512k")||!strcasecmp(p,"512kb")){c->ram=512;c->mem_flags|=MEM_LOW;}
    else if(!strcasecmp(p,"1MB")||!strcasecmp(p,"1MBChip"))c->ram=1024;
    else if(!strcasecmp(p,"15MB")||!strcasecmp(p,"1.5MB"))c->ram=1536;
    else if(!strcasecmp(p,"2MB"))c->ram=2048;
    else if(!strcasecmp(p,"8MB"))c->ram=8192;
    else if(!strcasecmp(p,"12MB"))c->ram=12288;
}
/* Source-backed exceptions. Never infer extra content solely from RAM.
 * See docs/version-preferences.md. Other tags are clearly heuristics. */
static void profile_rank(Candidate *c,const char *title,const BestOptions *o){
    if(!o)return;
    c->compatible=1;
    unsigned ram=c->ram;
    if(ram&&ram<=2048&&ram>o->chip_kib)c->compatible=0;
    if(ram>2048&&ram>o->fast_kib)c->compatible=0;
    if((c->mem_flags&MEM_FAST)&&o->fast_kib<512)c->compatible=0;
    if(o->profile==BEST_CLASSIC){
        c->quality=(c->mem_flags&MEM_LOW)?10:-(int)c->memory;
    }else{
        c->quality=(c->mem_flags&MEM_LOW)?-10:(c->mem_flags&MEM_FAST)?10:(c->mem_flags&MEM_CHIP)?-5:ram?(int)(ram/512):0;
    }
    if(!strcasecmp(title,"Lemmings2")){
        unsigned chip=ram==1024?1024:512;
        c->compatible=o->chip_kib>=chip&&(o->fast_kib>=512||o->chip_kib>=chip+512);c->quality=ram==1024?40:0;
    }else if(!strcasecmp(title,"MortalKombat2")){
        c->compatible=ram==1024?o->chip_kib>=1024&&o->fast_kib>=1536:o->chip_kib>=512&&o->fast_kib>=2048;
        c->quality=ram==1024?40:0;
    }else if(!strcasecmp(title,"Settlers")||!strcasecmp(title,"Siedler")){
        if(c->mem_flags&MEM_LOW){c->compatible=o->chip_kib>=512&&o->fast_kib>=2304;c->quality=0;}
        else {c->compatible=o->chip_kib>=1024&&o->fast_kib>=4352;c->quality=40;}
    }else if(!strcasecmp(title,"Flashback")){
        c->quality=(c->mem_flags&MEM_LOW)?0:40;
    }else if(!strcasecmp(title,"SlamTilt")){
        c->compatible=ram==2048?o->chip_kib>=1897:o->chip_kib>=1532&&o->fast_kib>=772;
        c->quality=ram==2048?0:40;
    }else if(!strcasecmp(title,"WormsDirectorsCut")){
        unsigned fast=ram>2048?ram:2048;
        c->compatible=o->chip_kib>=1984&&o->fast_kib>=fast;c->quality=(int)(fast/1024);
    }else if(!strcasecmp(title,"Amberstar")){
        c->compatible=(c->mem_flags&MEM_FAST)?o->chip_kib>=512&&o->fast_kib>=512:o->chip_kib>=1024;
        c->quality=(c->mem_flags&MEM_FAST)?30:0;
    }
}
static int make_key(const Record *r,Candidate *c,const BestOptions *options){
    /* Only Games and Beta Games; never reduce demos, magazines or unknown categories. */
    if(r->category!=0&&r->category!=2)return 0;
    size_t len=strlen(r->name);
    if(len<5||len>255)return 0;
    const char *ext=strrchr(r->name,'.');
    if(!ext||(strcasecmp(ext,".lha")&&strcasecmp(ext,".lzx")))return 0;
    char buf[256];memcpy(buf,r->name,(size_t)(ext-r->name));buf[ext-r->name]='\0';
    char *save=NULL,*title=strtok_r(buf,"_",&save),*v=strtok_r(NULL,"_",&save);
    if(!title||!v||!version_parse(v,c))return 0;
    const char *parts[128];size_t n=0;
    static const char *const omissions[]={"NoMusic","NoSpeech","NoVoice","NoIntro","NoMovie",NULL};
    static const char *const memory[]={"LowMem","SlowMem","Slow","Chip","Fast","512k","512kb","1MB","1MBChip","1.5MB","15MB","2MB","8MB","12MB",NULL};
    c->format=1;
    for(char *p=strtok_r(NULL,"_",&save);p;p=strtok_r(NULL,"_",&save)){
        bool early=false,late=false;unsigned disks=disk_count(p,&early,&late);
        if(disks){if(c->disks)return 0;c->disks=disks;c->early=early;c->late=late;continue;}
        if(one_of(p,omissions)){c->omissions++;continue;}
        if(one_of(p,memory)){c->memory++;memory_tag(c,p);continue;}
        if(!strcasecmp(p,"Files")){c->format=2;continue;}
        if(!strcasecmp(p,"Image")){c->format=0;continue;}
        if(n==sizeof parts/sizeof *parts)return 0;
        parts[n++]=p;
    }
    /* Always retain the exact release IDs for normal version grouping.
       Relax them only after checking the entire explicit disk family. */
    qsort(parts,n,sizeof *parts,part_compare);
    c->key=malloc(len+1);c->strict_key=malloc(len+1);
    if(!c->key||!c->strict_key){free(c->key);free(c->strict_key);return -1;}
    strcpy(c->key,title);strcpy(c->strict_key,title);
    for(size_t i=0;i<n;i++){
        strcat(c->strict_key,"_");strcat(c->strict_key,parts[i]);
        if(!c->disks||!release_id(parts[i])){
            strcat(c->key,"_");strcat(c->key,parts[i]);
        }
    }
    profile_rank(c,title,options);c->category=r->category;c->name=r->name;c->installed=r->status==VALID;
    return 1;
}
static int group_compare(const Candidate *a,const Candidate *b){
    if(a->category!=b->category)return a->category<b->category?-1:1;
    int k=strcasecmp(a->key,b->key);if(k)return k;
    if(!!a->disks!=!!b->disks)return a->disks?1:-1;
    return 0;
}
static int rank(const Candidate *a,const Candidate *b){
    /* Prefer full-content stable releases, then newest numerical install.
       Remaining preferences are deterministic, not claims of verified quality. */
    if(a->pinned!=b->pinned)return a->pinned?-1:1;
    if(a->compatible!=b->compatible)return a->compatible>b->compatible?-1:1;
    if(a->beta!=b->beta)return a->beta?1:-1;
    if(a->omissions!=b->omissions)return a->omissions<b->omissions?-1:1;
    for(size_t i=0;i<6;i++)if(a->version[i]!=b->version[i])return a->version[i]>b->version[i]?-1:1;
    if(a->letter!=b->letter)return a->letter>b->letter?-1:1;
    /* For an explicitly matched same-install disk family, preserve the
       larger disk edition as the conservative completeness preference.
       Disk count is NOT proof of identical content or release quality. */
    if(a->disks!=b->disks)return a->disks>b->disks?-1:1;
    if(a->quality!=b->quality)return a->quality>b->quality?-1:1;
    if(a->installed!=b->installed)return a->installed?-1:1;
    if(a->format!=b->format)return a->format>b->format?-1:1;
    if(a->memory!=b->memory)return a->memory<b->memory?-1:1;
    if(a->early!=b->early)return a->early?1:-1;
    int name=strcmp(a->name,b->name);if(name)return name;
    return (a->index>b->index)-(a->index<b->index);
}
static int compare(const void *va,const void *vb){
    const Candidate *a=va,*b=vb;int g=group_compare(a,b);return g?g:rank(a,b);
}
static int strict_group(const Candidate *a,const Candidate *b){
    int g=group_compare(a,b);if(g)return g;
    g=strcasecmp(a->strict_key,b->strict_key);if(g)return g;
    if(a->disks!=b->disks)return a->disks<b->disks?-1:1;
    if(a->early!=b->early)return a->early?1:-1;
    if(a->late!=b->late)return a->late?1:-1;
    return 0;
}
static int strict_compare(const void *va,const void *vb){
    const Candidate *a=va,*b=vb;int g=strict_group(a,b);return g?g:rank(a,b);
}
/* Cross-ID disk variants are grouped only when every entry is a distinct
 * explicit disk count of the SAME install, with all non-media qualifiers
 * identical, no omitted content/memory/format tags and no Early/Late tags.
 * Any ambiguous same-count release or mixed version protects the family.
 * The review still cannot establish whether the underlying releases
 * contain identical game data. */
static bool disk_family(const Candidate *c,size_t n){
    if(n<2||n>4||!c[0].disks)return false;
    unsigned counts=0;
    for(size_t i=0;i<n;i++){
        const Candidate *x=&c[i];
        if(!x->disks||x->early||x->late||x->omissions||x->memory||x->format!=1||
           x->beta!=c[0].beta||x->letter!=c[0].letter||
           memcmp(x->version,c[0].version,sizeof x->version))return false;
        unsigned bit=1u<<x->disks;
        if(counts&bit)return false;
        counts|=bit;
    }
    return true;
}
static void hide(const Candidate *entry,const Candidate *preferred,bool disks,
                 bool *keep,size_t *winner,bool *disk_review,bool *memory_review){
    if(keep)keep[entry->index]=false;
    if(winner)winner[entry->index]=preferred->index;
    if(disk_review)disk_review[entry->index]=disks;
    if(memory_review)memory_review[entry->index]=entry->ram!=preferred->ram||entry->mem_flags!=preferred->mem_flags;
}
/* Both selection and cleanup use the same non-overlapping groups.
 * A preferred record can never itself be mapped for removal. */
static size_t select_impl(const Record *records,size_t count,const bool *eligible,
                          bool *keep,size_t *winner,bool *disk_review,bool *memory_review,const BestOptions *options,const bool *pins){
    size_t candidates=0;
    for(size_t i=0;i<count;i++){
        bool allowed=!eligible||eligible[i];
        if(keep)keep[i]=allowed;
        if(winner)winner[i]=SIZE_MAX;
        if(disk_review)disk_review[i]=false;
        if(memory_review)memory_review[i]=false;
        if(allowed)candidates++;
    }
    if(candidates<2)return 0;
    Candidate *entries=calloc(candidates,sizeof *entries);if(!entries)return 0;
    size_t n=0,hidden=0;
    for(size_t i=0;i<count;i++)if(!eligible||eligible[i]){
        Candidate c={.index=i,.pinned=pins&&pins[i]};int rc=make_key(&records[i],&c,options);
        if(rc<0)goto done;
        if(rc>0)entries[n++]=c;
    }
    qsort(entries,n,sizeof *entries,compare);
    for(size_t first=0;first<n;){
        size_t end=first+1;
        while(end<n&&!group_compare(&entries[first],&entries[end]))end++;
        if(disk_family(entries+first,end-first)){
            for(size_t i=first+1;i<end;i++){
                if(!entries[i].pinned){hide(&entries[i],&entries[first],true,keep,winner,disk_review,memory_review);hidden++;}
            }
        }else{
            qsort(entries+first,end-first,sizeof *entries,strict_compare);
            size_t preferred=first;
            for(size_t i=first+1;i<end;i++){
                if(strict_group(&entries[preferred],&entries[i])){preferred=i;continue;}
                if(!entries[i].pinned&&(!options||entries[preferred].compatible)){hide(&entries[i],&entries[preferred],false,keep,winner,disk_review,memory_review);hidden++;}
            }
        }
        first=end;
    }
done:
    for(size_t i=0;i<n;i++){free(entries[i].key);free(entries[i].strict_key);}
    free(entries);return hidden;
}
size_t best_select(const Record *records,size_t count,const bool *eligible,bool *keep){
    return select_impl(records,count,eligible,keep,NULL,NULL,NULL,NULL,NULL);
}
void best_cleanup_map(const Record *records,size_t count,size_t *winner,bool *disk_review){
    select_impl(records,count,NULL,NULL,winner,disk_review,NULL,NULL,NULL);
}

size_t best_select_profile(const Record *r,size_t n,const bool *eligible,bool *keep,const BestOptions *o,const bool *pins){
    return select_impl(r,n,eligible,keep,NULL,NULL,NULL,o,pins);
}
void best_family_map(const Record *r,size_t n,const bool *eligible,size_t *winner,bool *disks,bool *memory,const BestOptions *o,const bool *pins){
    select_impl(r,n,eligible,NULL,winner,disks,memory,o,pins);
}
void best_cleanup_profile(const Record *r,size_t n,size_t *winner,bool *disks,bool *memory,const BestOptions *o,const bool *pins){
    select_impl(r,n,NULL,NULL,winner,disks,memory,o,pins);
}
const char *best_reason(const Record *r,const BestOptions *o){
    (void)o;
    if(!strncasecmp(r->name,"Lemmings2_",10))return "1 MB Chip version adds sound effects (WHDLoad installer notes).";
    if(!strncasecmp(r->name,"MortalKombat2_",14))return "1 MB Chip version adds speech and effects (WHDLoad installer notes).";
    if(!strncasecmp(r->name,"Flashback_",10))return "Standard version retains zoom; LowMem omits it.";
    if(!strncasecmp(r->name,"Settlers_",9)||!strncasecmp(r->name,"Siedler_",8))return "Standard version retains music and sounds.";
    if(!strncasecmp(r->name,"SlamTilt_",9))return "Standard with Fast RAM; 2MB is Chip-only fallback.";
    if(!strncasecmp(r->name,"WormsDirectorsCut_",18))return "Choose compatible expansion RAM (2/8/12 MB); more RAM is not proof of more content.";
    if(!strncasecmp(r->name,"Amberstar_",10))return "Fast RAM slave preferred if hardware supports it.";
    return "Filename-based preference; unknown editions are retained for review.";
}
