#include "remote.h"
#include "source.h"
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
int main(void){
    if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)return 1;
    Catalogue c={0};const char *urls[CATEGORY_COUNT];char err[256];
    for(unsigned i=0;i<CATEGORY_COUNT;i++)urls[i]=WHDGET_DEFAULT_DAT;
    int rc=remote_refresh(&c,urls,NULL,NULL,err,sizeof err);
    if(rc<0){fprintf(stderr,"Live DAT refresh failed: %s\n",err);goto done;}
    size_t counts[CATEGORY_COUNT]={0};
    for(size_t i=0;i<c.len;i++){
        Record *r=&c.records[i];counts[r->category]++;
        char *url=remote_record_url(whdget_default_archives(r->category),r,true);
        if(!url){fprintf(stderr,"Missing/unsafe remote DAT folder: %s\n",r->name);rc=-1;goto done;}
        free(url);
    }
    for(unsigned i=0;i<CATEGORY_COUNT;i++){
        printf("%s: %zu records\n",category_names[i],counts[i]);if(!counts[i])rc=-1;
    }
    printf("Total catalogue records: %zu\n",c.len);
done:
    core_clear(&c);curl_global_cleanup();return rc<0?1:0;
}
