#ifndef WHDGET_MANAGEMENT_H
#define WHDGET_MANAGEMENT_H
#include "best.h"
enum { MG_GAMES=1, MG_DEMOS, MG_MISSING, MG_REPAIR, MG_BETTER, MG_EXTRA, MG_UPDATES, MG_VERIFIED, MG_BETA_GAMES, MG_BETA_DEMOS, MG_MAGAZINES, MG_COPIES, MG_COUNT };
#define MG_BIT(x) (1u<<(x))
typedef struct {
    size_t total[5],present[5],issues[MG_COUNT];
    uint64_t bytes;
    size_t by_category[5][MG_COUNT];
} Management;
/* Issue flags correspond exactly to the dashboard views, independent of search.
 * Each conservatively distinct edition is counted separately. */
unsigned management_category_issue(unsigned category);
void management_measure_policy(const Catalogue *,const bool *,const BestOptions *,const bool *,bool inventory,bool preferred,unsigned *,Management *);
void management_measure(const Catalogue *,const bool *,const BestOptions *,const bool *,bool inventory,unsigned *,Management *);
#endif
