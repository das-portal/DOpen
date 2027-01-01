#ifndef WHDGET_REMOTE_H
#define WHDGET_REMOTE_H
#include "core.h"
#include "layout.h"
typedef struct {const char *user,*password;} RemoteLogin;
/* Public URL profile only: authentication is supplied separately, in memory. */
bool remote_url_valid(const char *);
int remote_fetch_fd(const char *,int,uint64_t,const RemoteLogin *,const CoreJob *,char *,size_t);
char *remote_archive_url(const char *,const char *);
char *remote_record_url(const char *,const Record *,bool);
int remote_refresh(Catalogue *,const char *const urls[CATEGORY_COUNT],const RemoteLogin *,const CoreJob *,char *,size_t);
int remote_download(const char *,const char *,const Record *,const char *,bool,const RemoteLogin *,const CoreJob *,char *,size_t);
int remote_repair(const char *,const char *,const Record *,const char *,bool,const RemoteLogin *,const CoreJob *,char *,size_t);
int remote_download_mounted(int,uint64_t,const char *,const Record *,const char *,bool,const RemoteLogin *,const CoreJob *,char *,size_t,bool);
#endif
