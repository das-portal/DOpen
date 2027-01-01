#include "management.h"
#include <stdlib.h>
#include <string.h>
static bool verified(const Record *r){return r->status==VALID&&r->matches==1&&r->local_path;}
static bool unique(const Catalogue *c,size_t i){
    return (!i||strcmp(c->records[i-1].name,c->records[i].name))&&
        (i+1==c->len||strcmp(c->records[i+1].name,c->records[i].name));
}
unsigned management_category_issue(unsigned category){
    const unsigned issues[]={MG_GAMES,MG_DEMOS,MG_BETA_GAMES,MG_BETA_DEMOS,MG_MAGAZINES};
    return category<5?issues[category]:0;
}
void management_measure_policy(const Catalogue *c,const bool *eligible,const BestOptions *opt,const bool *pins,bool inventory,bool preferred,unsigned *flags,Management *m){
    memset(m,0,sizeof *m);
    size_t n=c->len;
    if(!n)return;
    memset(flags,0,n*sizeof *flags);
    size_t *winner=malloc(n*sizeof *winner);bool *covered=calloc(n,sizeof *covered);
    if(!winner||!covered){free(winner);free(covered);return;}
    if(preferred)best_family_map(c->records,n,eligible,winner,NULL,NULL,opt,pins);else for(size_t i=0;i<n;i++)winner[i]=SIZE_MAX;
    if(inventory)for(size_t i=0;i<n;i++){
        const Record *r=&c->records[i];
        if(!eligible[i]||!verified(r))continue;
        covered[winner[i]==SIZE_MAX?i:winner[i]]=true;
        flags[i]|=MG_BIT(MG_VERIFIED);
        /* Same-name DAT entries can share the exact same file. */
        if(!i||strcmp(r->name,c->records[i-1].name)||!verified(&c->records[i-1])||strcmp(r->local_path,c->records[i-1].local_path))
            m->bytes=UINT64_MAX-m->bytes<r->size?UINT64_MAX:m->bytes+r->size;
    }
    for(size_t i=0;i<n;i++){
        if(!eligible[i])continue;
        const Record *r=&c->records[i];size_t w=winner[i];
        if(w==SIZE_MAX){
            if(r->category<5){m->total[r->category]++;if(covered[i])m->present[r->category]++;}
            if(inventory){
                if(!covered[i]){
                    flags[i]|=MG_BIT(management_category_issue(r->category));
                    if(r->status==MISSING)flags[i]|=MG_BIT(MG_MISSING);
                }else if(r->status==MISSING)flags[i]|=MG_BIT(MG_BETTER);
            }
            if(r->dat_new||r->dat_changed)flags[i]|=MG_BIT(MG_UPDATES);
        }else if(inventory&&verified(r)&&verified(&c->records[w])&&unique(c,i)&&unique(c,w)&&strcmp(r->local_path,c->records[w].local_path))
            flags[i]|=MG_BIT(MG_EXTRA);
        if(inventory&&r->status==DUPLICATE)flags[i]|=MG_BIT(MG_COPIES);
        if(inventory&&w==SIZE_MAX&&r->status!=MISSING&&r->status!=VALID&&r->status!=DUPLICATE)flags[i]|=MG_BIT(MG_REPAIR);
        for(unsigned k=1;k<MG_COUNT;k++)if(flags[i]&MG_BIT(k)){m->issues[k]++;if(r->category<5)m->by_category[r->category][k]++;}
    }
    free(winner);free(covered);
}

void management_measure(const Catalogue *c,const bool *e,const BestOptions *o,const bool *p,bool inventory,unsigned *f,Management *m){management_measure_policy(c,e,o,p,inventory,true,f,m);}
