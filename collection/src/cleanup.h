#ifndef WHDGET_CLEANUP_H
#define WHDGET_CLEANUP_H
#include "core.h"
#include "best.h"
typedef struct { size_t candidate,preferred; bool disk_review,memory_review; } CleanupPair;
/* Caller allocates catalogue.len slots. Only uniquely scanned valid files;
 * no alternatives for an absent or invalid preferred record. */
size_t cleanup_plan(const Catalogue *,CleanupPair *);
size_t cleanup_plan_scope(const Catalogue *,CleanupPair *,const BestOptions *,const bool *pins,const bool *eligible);
size_t cleanup_plan_profile(const Catalogue *,CleanupPair *,const BestOptions *,const bool *pins);
/* Only call after explicit approval of a pair from cleanup_plan.
 * Independently verifies both files against the DAT before unlinking. */
int cleanup_remove(const char *,const Record *,const Record *,const CoreJob *,char *,size_t);
/* Explicit single file action. Requires an unambiguous scanned path and a fresh CRC. */
int cleanup_single(const Catalogue *,size_t,bool remove,const CoreJob *,char *,size_t);
int cleanup_remove_mounted(int,uint64_t,const char *,const Record *,const Record *,const CoreJob *,char *,size_t);
int cleanup_single_mounted(int,uint64_t,const Catalogue *,size_t,bool,const CoreJob *,char *,size_t);
#endif
