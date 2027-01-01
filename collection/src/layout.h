#ifndef WHDGET_LAYOUT_H
#define WHDGET_LAYOUT_H
#include "core.h"
enum { LAYOUT_FLAT, LAYOUT_ALPHA, LAYOUT_CATEGORY, LAYOUT_CATEGORY_ALPHA };
enum { CATEGORY_COUNT=5 };
extern const char *const category_names[CATEGORY_COUNT];
typedef struct {
    unsigned mode;
    unsigned folder_cap; /* 0 = unrestricted */
    bool split_languages;
    char folders[CATEGORY_COUNT][64];
} Layout;
typedef struct { char **paths; size_t len; } PathPlan;
void layout_defaults(Layout *);
int layout_category(const char *);
bool layout_component(const char *);
int layout_build(PathPlan *,const Catalogue *,const Layout *,char *,size_t);
void layout_clear(PathPlan *);
#endif
