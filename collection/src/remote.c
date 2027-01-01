#define _POSIX_C_SOURCE 200809L
#include "remote.h"
#include <time.h>
#include "source.h"
#include "publish.h"
#include <curl/curl.h>
#include <libxml/HTMLparser.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#define DAT_LIMIT (64u*1024u*1024u)
#define INDEX_LIMIT (2u*1024u*1024u)
static int fail(char *out,size_t n,const char *s){if(n)snprintf(out,n,"%s",s);return -1;}
static bool stop(const CoreJob *j){return j&&j->cancel&&j->cancel(j->data);}
static bool has(CURLU *u,CURLUPart p){char *s=NULL;CURLUcode rc=curl_url_get(u,p,&s,0);curl_free(s);return rc==CURLUE_OK;}
bool remote_url_valid(const char *url) {
    if(!url||!*url||strlen(url)>4096)return false;
    CURLU *u=curl_url();if(!u)return false;char *scheme=NULL;
    bool ok=curl_url_set(u,CURLUPART_URL,url,0)==CURLUE_OK&&curl_url_get(u,CURLUPART_SCHEME,&scheme,0)==CURLUE_OK&&
        (!strcmp(scheme,"https")||!strcmp(scheme,"http")||!strcmp(scheme,"ftp")||!strcmp(scheme,"ftps"))&&has(u,CURLUPART_HOST)&&
        !has(u,CURLUPART_USER)&&!has(u,CURLUPART_PASSWORD)&&!has(u,CURLUPART_QUERY)&&!has(u,CURLUPART_FRAGMENT);
    curl_free(scheme);curl_url_cleanup(u);return ok;
}
typedef struct {int fd;uint64_t limit,count;const CoreJob *job;bool bad;} Sink;
static size_t write_data(char *ptr,size_t size,size_t nmemb,void *data) {
    Sink *s=data;if(size&&nmemb>SIZE_MAX/size)return 0;size_t len=size*nmemb;
    if(stop(s->job)||len>s->limit-s->count){s->bad=true;return 0;}
    size_t pos=0;while(pos<len){ssize_t n=write(s->fd,ptr+pos,len-pos);if(n<0&&errno==EINTR)continue;if(n<=0){s->bad=true;return 0;}pos+=(size_t)n;}
    s->count+=len;return len;
}
static int xfer(void *data,curl_off_t total,curl_off_t now,curl_off_t ut,curl_off_t un) {
    (void)total;(void)now;(void)ut;(void)un;return stop(((Sink*)data)->job)?1:0;
}
static int fetch(const char *url,int fd,uint64_t cap,const RemoteLogin *login,const CoreJob *job,bool directory,char *err,size_t n) {
    if(!remote_url_valid(url))return fail(err,n,"Unsupported source URL (use HTTP, HTTPS, FTP or FTPS without embedded credentials)");
    if(stop(job))return fail(err,n,"Cancelled");
    CURL *c=curl_easy_init();if(!c)return fail(err,n,"Cannot initialise transfer");
    Sink s={.fd=fd,.limit=cap,.job=job};
    curl_easy_setopt(c,CURLOPT_URL,url);curl_easy_setopt(c,CURLOPT_PROTOCOLS_STR,"http,https,ftp,ftps");
    /* Honour explicitly configured trust stores, as curl's CLI does.
       Certificate and hostname verification always remain enabled. */
    const char *ca=getenv("CURL_CA_BUNDLE");
    if(!ca||!*ca)ca=getenv("SSL_CERT_FILE");
    if(ca&&*ca)curl_easy_setopt(c,CURLOPT_CAINFO,ca);
    curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,0L);curl_easy_setopt(c,CURLOPT_FAILONERROR,1L);
    curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L);curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT,15L);curl_easy_setopt(c,CURLOPT_LOW_SPEED_TIME,30L);curl_easy_setopt(c,CURLOPT_LOW_SPEED_LIMIT,1L);
    curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,write_data);curl_easy_setopt(c,CURLOPT_WRITEDATA,&s);
    curl_easy_setopt(c,CURLOPT_XFERINFOFUNCTION,xfer);curl_easy_setopt(c,CURLOPT_XFERINFODATA,&s);curl_easy_setopt(c,CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(c,CURLOPT_USERAGENT,"WHDGet/0.3");
    if(directory&&(!strncasecmp(url,"ftp://",6)||!strncasecmp(url,"ftps://",7)))curl_easy_setopt(c,CURLOPT_DIRLISTONLY,1L);
    if(login&&login->user&&*login->user){
        /* Never send secrets to a plain HTTP or FTP endpoint unless the user
           explicitly chose FTP; HTTP credentials require HTTPS. */
        if(!strncasecmp(url,"https://",8)||!strncasecmp(url,"ftps://",7)||!strncasecmp(url,"ftp://",6)){
            curl_easy_setopt(c,CURLOPT_USERNAME,login->user);curl_easy_setopt(c,CURLOPT_PASSWORD,login->password?login->password:"");
        }
    }
    CURLcode rc=curl_easy_perform(c);long code=0;curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&code);curl_easy_cleanup(c);
    if(stop(job))return fail(err,n,"Cancelled");
    if(s.bad)return fail(err,n,"Transfer exceeded its limit or could not be written");
    if(rc!=CURLE_OK)return fail(err,n,curl_easy_strerror(rc));
    if(code<200||code>=300)return fail(err,n,"Server did not return a successful response");
    return 0;
}
int remote_fetch_fd(const char *url,int fd,uint64_t cap,const RemoteLogin *login,const CoreJob *job,char *err,size_t n){return fetch(url,fd,cap,login,job,false,err,n);}
char *remote_archive_url(const char *base,const char *name) {
    if(!remote_url_valid(base)||!layout_component(name)||base[strlen(base)-1]!='/')return NULL;
    char *encoded=curl_easy_escape(NULL,name,0);if(!encoded)return NULL;
    size_t n=strlen(base)+strlen(encoded)+1;char *result=malloc(n);if(result)snprintf(result,n,"%s%s",base,encoded);curl_free(encoded);return result;
}
char *remote_record_url(const char *base,const Record *r,bool nested){
    if(!nested)return remote_archive_url(base,r->name);
    char *folder=remote_archive_url(base,r->remote_folder);if(!folder)return NULL;
    size_t n=strlen(folder);char *dir=realloc(folder,n+2);
    if(!dir){free(folder);return NULL;}dir[n]='/';dir[n+1]=0;
    char *url=remote_archive_url(dir,r->name);free(dir);return url;
}
static bool ending(const char *x,const char *end){size_t a=strlen(x),b=strlen(end);return a>=b&&!strcasecmp(x+a-b,end);}
static bool contains(const char *s,const char *word){size_t n=strlen(word);for(;*s;s++)if(!strncasecmp(s,word,n))return true;return false;}
static bool matches_category(const char *name,unsigned cat){
    if(contains(name,"HD Loaders")||contains(name," - JST - "))return false;
    bool beta=contains(name,"beta")||contains(name,"unofficial");
    bool demo=contains(name,"demo"),mag=contains(name,"magazine"),game=contains(name,"game");
    switch(cat){case 0:return game&&!beta&&!demo;case 1:return demo&&!beta;case 2:return game&&beta&&!demo;case 3:return demo&&beta;case 4:return mag;default:return false;}
}
static unsigned date_key(const char *s){
    unsigned best=0;size_t len=strlen(s);
    for(size_t i=0;i+8<=len;i++){
        if(i&&isdigit((unsigned char)s[i-1]))continue;
        if(!isdigit((unsigned char)s[i])||!isdigit((unsigned char)s[i+1])||!isdigit((unsigned char)s[i+2])||!isdigit((unsigned char)s[i+3]))continue;
        unsigned y=(unsigned)(s[i]-'0')*1000+(unsigned)(s[i+1]-'0')*100+(unsigned)(s[i+2]-'0')*10+(unsigned)(s[i+3]-'0');
        size_t p=i+4;if(p<len&&(s[p]=='-'||s[p]=='.'||s[p]=='_'))p++;
        if(p+2>len||!isdigit((unsigned char)s[p])||!isdigit((unsigned char)s[p+1]))continue;
        unsigned m=(unsigned)(s[p]-'0')*10+(unsigned)(s[p+1]-'0');p+=2;
        if(p<len&&(s[p]=='-'||s[p]=='.'||s[p]=='_'))p++;
        if(p+2>len||!isdigit((unsigned char)s[p])||!isdigit((unsigned char)s[p+1])||(p+2<len&&isdigit((unsigned char)s[p+2])))continue;
        unsigned d=(unsigned)(s[p]-'0')*10+(unsigned)(s[p+1]-'0');
        if(y>=1990&&y<=2199&&m>=1&&m<=12&&d>=1&&d<=31){unsigned key=y*10000+m*100+d;if(key>best)best=key;}
    }return best;
}
typedef struct {unsigned category,date;char *name;bool whdload_only;} Choice;
static void consider(Choice *c,const char *encoded,bool decode){
    int len=0;char *name=decode?curl_easy_unescape(NULL,encoded,0,&len):strdup(encoded);
    if(!name)return;
    if((!decode||(size_t)len==strlen(name))&&layout_component(name)&&matches_category(name,c->category)&&(!c->whdload_only||contains(name," - WHDLoad - "))&&
       (ending(name,".dat")||ending(name,".xml")||ending(name,".zip"))){
        unsigned date=date_key(name);if(date&&(date>c->date||(date==c->date&&c->name&&strcmp(name,c->name)>0))){
            char *copy=strdup(name);if(copy){free(c->name);c->name=copy;c->date=date;}
        }
    }
    if(decode)curl_free(name);else free(name);
}
static void links(xmlNode *node,Choice *c){
    for(;node;node=node->next){
        if(node->type==XML_ELEMENT_NODE&&!xmlStrcasecmp(node->name,BAD_CAST "a")){
            xmlChar *href=xmlGetProp(node,BAD_CAST "href");if(href){consider(c,(const char*)href,true);xmlFree(href);}
        }
        links(node->children,c);
    }
}
static char *resolve(const char *url,unsigned category,const RemoteLogin *login,const CoreJob *job,char *err,size_t n){
    if(!remote_url_valid(url)){fail(err,n,"Invalid DAT source URL");return NULL;}
    if(url[strlen(url)-1]!='/')return strdup(url);
    char temp[]="/tmp/whdget-index-XXXXXX";int fd=mkstemp(temp);if(fd<0){fail(err,n,"Cannot stage index");return NULL;}unlink(temp);
    if(fetch(url,fd,INDEX_LIMIT,login,job,true,err,n)<0){close(fd);return NULL;}
    off_t length=lseek(fd,0,SEEK_END);if(length<0||length>INDEX_LIMIT||lseek(fd,0,SEEK_SET)<0){close(fd);fail(err,n,"Cannot read index");return NULL;}
    char *buf=calloc((size_t)length+1,1);if(!buf){close(fd);fail(err,n,"Out of memory");return NULL;}
    size_t pos=0;while(pos<(size_t)length){ssize_t got=read(fd,buf+pos,(size_t)length-pos);if(got<0&&errno==EINTR)continue;if(got<=0)break;pos+=(size_t)got;}close(fd);
    if(pos!=(size_t)length){free(buf);fail(err,n,"Incomplete index");return NULL;}
    Choice c={.category=category,.whdload_only=!strcmp(url,WHDGET_DEFAULT_DAT)};
    if(!strncasecmp(url,"ftp://",6)||!strncasecmp(url,"ftps://",7)){
        char *save=NULL;for(char *p=strtok_r(buf,"\r\n",&save);p;p=strtok_r(NULL,"\r\n",&save))consider(&c,p,false);
    }else{
        htmlDocPtr doc=htmlReadMemory(buf,(int)length,"index.html",NULL,HTML_PARSE_NONET|HTML_PARSE_NOERROR|HTML_PARSE_NOWARNING);
        if(doc){links(xmlDocGetRootElement(doc),&c);xmlFreeDoc(doc);}
    }
    free(buf);if(!c.name){fail(err,n,"No matching dated catalogue found; use a direct DAT/ZIP URL");return NULL;}
    char *result=remote_archive_url(url,c.name);free(c.name);return result;
}
int remote_refresh(Catalogue *out,const char *const urls[CATEGORY_COUNT],const RemoteLogin *login,const CoreJob *job,char *err,size_t n){
    Catalogue staged={0};if(core_clone(&staged,out)<0)return fail(err,n,core_error());
    unsigned loaded=0,failed_category=CATEGORY_COUNT;
    for(unsigned i=0;i<CATEGORY_COUNT;i++){
        if(!urls[i]||!*urls[i])continue;
        failed_category=i;
        char *url=resolve(urls[i],i,login,job,err,n);if(!url)goto failed;
        char dir[]="/tmp/whdget-refresh-XXXXXX";if(!mkdtemp(dir)){free(url);fail(err,n,"Cannot create private DAT staging directory");goto failed;}
        char file[128];snprintf(file,sizeof file,"%s/catalogue.%s",dir,ending(url,".zip")?"zip":"dat");
        int fd=open(file,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);int rc=fd<0?fail(err,n,"Cannot stage DAT"):remote_fetch_fd(url,fd,DAT_LIMIT,login,job,err,n);
        free(url);if(fd>=0&&close(fd)<0&&rc==0)rc=fail(err,n,"Cannot close staged DAT");
        if(rc==0&&core_load_category(&staged,file,i,job)<0)rc=fail(err,n,core_error());
        unlink(file);rmdir(dir);if(rc<0)goto failed;
        if(!strcmp(urls[i],WHDGET_DEFAULT_DAT))staged.inferred_mask|=1u<<i;
        loaded++;failed_category=CATEGORY_COUNT;
    }
    if(!loaded){fail(err,n,"Configure at least one DAT source");goto failed;}
    if(stop(job)){fail(err,n,"Cancelled");goto failed;}
    staged.refreshed_at=(uint64_t)time(NULL);core_clear(out);*out=staged;return 0;
failed:
    if(failed_category<CATEGORY_COUNT&&n){char detail[256];snprintf(detail,sizeof detail,"%s",err);snprintf(err,n,"%s: %s",category_names[failed_category],detail);}
    core_clear(&staged);return -1;
}

typedef struct {const char *url;uint64_t size;const RemoteLogin *login;} Download;
static int produce(int fd,void *data,const CoreJob *job,char *err,size_t n){
    Download *d=data;return remote_fetch_fd(d->url,fd,d->size,d->login,job,err,n);
}
int remote_download(const char *root,const char *rel,const Record *r,const char *base,bool nested,const RemoteLogin *login,const CoreJob *job,char *err,size_t n){
    char *url=remote_record_url(base,r,nested);if(!url)return fail(err,n,"Invalid or missing archive source URL or DAT folder");
    Download d={url,r->size,login};int rc=publish_archive(root,rel,r,produce,&d,job,err,n);free(url);return rc;
}

int remote_repair(const char *root,const char *rel,const Record *r,const char *base,bool nested,const RemoteLogin *login,const CoreJob *job,char *err,size_t n){
    char *url=remote_record_url(base,r,nested);if(!url)return fail(err,n,"Invalid or missing archive source URL or DAT folder");
    Download d={url,r->size,login};int rc=publish_repair_archive(root,rel,r,produce,&d,job,err,n);free(url);return rc;
}

int remote_download_mounted(int root,uint64_t mount_id,const char *rel,const Record *r,const char *base,bool nested,const RemoteLogin *login,const CoreJob *job,char *err,size_t n,bool repair){
    char *url=remote_record_url(base,r,nested);if(!url)return fail(err,n,"Invalid or missing archive source URL or DAT folder");
    Download d={url,r->size,login};int rc=publish_archive_mounted(root,mount_id,rel,r,produce,&d,job,err,n,repair);free(url);return rc;
}
