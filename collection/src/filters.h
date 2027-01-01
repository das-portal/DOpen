#ifndef WHDGET_FILTERS_H
#define WHDGET_FILTERS_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef struct {const char *label,*token;unsigned group;} Filter;
extern const Filter filters[];
extern const size_t filter_count;
extern const char *const filter_groups[];
extern const size_t filter_group_count;
/* Filename tokens are heuristic, case-insensitive and delimited by punctuation.
 * Do not infer update versions from name similarity. */
/* Inferred defaults apply only to recognised Retroplay catalogues or legacy snapshots. */
uint64_t filter_tags_mode(const char *,const char *,bool inferred);
#define FILTER_LANG_UNKNOWN (UINT64_C(1)<<61)
#define FILTER_TV_UNKNOWN (UINT64_C(1)<<62)
#define FILTER_CHIP_UNKNOWN (UINT64_C(1)<<63)
bool filter_match_scope(uint64_t,uint64_t);
uint64_t filter_tags(const char *name,const char *category);
/* Checked filters are exclusions. A single matching tag hides the row. */
uint64_t filter_all_mask(void);
bool filter_match(uint64_t tags,uint64_t excluded);
const char *filter_platform(uint64_t tags);
void filter_version(const char *name,char *out,size_t cap);
#endif
