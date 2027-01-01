#ifndef WHDGET_BEST_H
#define WHDGET_BEST_H
#include "core.h"
int best_version_compare(const char *,const char *);
/* Select one preferred eligible archive per conservative filename family.
 * Keep all unmatched, unversioned and ambiguous editions. On allocation
 * failure retain every eligible record. Returns number of hidden alternatives.
 * Never changes the catalogue or the local collection. */
size_t best_select(const Record *records,size_t count,const bool *eligible,bool *keep);
/* Catalogue-wide preferred index, or SIZE_MAX. Cross-disk pairs require
 * individual review; disk_review may be NULL. */
void best_cleanup_map(const Record *records,size_t count,size_t *winner,bool *disk_review);
typedef struct { unsigned profile,chip_kib,fast_kib; } BestOptions;
enum { BEST_EXPANDED=0, BEST_EMULATOR, BEST_CLASSIC };
size_t best_select_profile(const Record *,size_t,const bool *,bool *,const BestOptions *,const bool *pins);
void best_family_map(const Record *,size_t,const bool *,size_t *,bool *,bool *,const BestOptions *,const bool *pins);
void best_cleanup_profile(const Record *,size_t,size_t *,bool *,bool *,const BestOptions *,const bool *pins);
const char *best_reason(const Record *,const BestOptions *);
#endif
