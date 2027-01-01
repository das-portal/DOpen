#ifndef WHDGET_PREFS_H
#define WHDGET_PREFS_H
#include <glib.h>
#include "layout.h"
#include "best.h"
typedef struct {
    Layout layout;
    char *destination;
    char *dat[CATEGORY_COUNT],*archives[CATEGORY_COUNT];
    bool nested[CATEGORY_COUNT];
    char *search;
    uint64_t filters;
    bool best_version,comfortable,sidebar_visible,destination_hdf,manual_checks;
    BestOptions hardware;
    char **recent,**curated;
    char *refresh_error;
    bool curated_active,setup_done,hardware_chosen;
    unsigned status, category;
} Preferences;
void prefs_default_sources(Preferences *);
void prefs_init(Preferences *);
void prefs_clear(Preferences *);
gboolean prefs_load(Preferences *,const char *,GError **);
gboolean prefs_save(const Preferences *,const char *,GError **);
#endif
