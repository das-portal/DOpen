#ifndef WHDGET_PUBLISH_H
#define WHDGET_PUBLISH_H
#include "core.h"
typedef int (*ArchiveProducer)(int,void *,const CoreJob *,char *,size_t);
enum { PUBLISH_CREATED=0, PUBLISH_ALREADY_VALID=1, PUBLISH_FAILED=-1 };
/* The producer may only write to the private fd, never the final name. The
 * destination is published without replacing even a concurrently created file. */
int publish_archive(const char *,const char *,const Record *,ArchiveProducer,void *,const CoreJob *,char *,size_t);
/* Explicit repair: use atomic exchange; preserve the old damaged file under a private .damaged name. */
int publish_repair_archive(const char *,const char *,const Record *,ArchiveProducer,void *,const CoreJob *,char *,size_t);
int copy_archive(const char *,const char *,const Record *,const CoreJob *,char *,size_t);
/* Drive-only publishing from an already opened, identity-checked mount root.
 * All descendant directory opens must remain within this exact mount. */
int copy_archive_mounted(int,uint64_t,const char *,const Record *,const CoreJob *,char *,size_t);
int publish_archive_mounted(int,uint64_t,const char *,const Record *,ArchiveProducer,void *,const CoreJob *,char *,size_t,bool);
bool publish_mount_matches(int,uint64_t);
#endif
