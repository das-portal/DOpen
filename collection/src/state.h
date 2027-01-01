#ifndef WHDGET_STATE_H
#define WHDGET_STATE_H
#include <glib.h>
#include "core.h"
#include "best.h"
/* Each collection has a host fallback cache and an optional portable snapshot.
 * Cache status is advisory until a live reconciliation succeeds. */
char *state_path(const char *root,const char *suffix);
int state_load(Catalogue *,const char *root,const CoreJob *);
int state_load_hdf(Catalogue *,const char *,const char *,const CoreJob *);
int state_save(const Catalogue *,const char *root);
void state_load_choices(const char *root,BestOptions *,GHashTable *pins,GHashTable *favorites,GHashTable *ignored);
gboolean state_save_choices(const char *root,const Catalogue *,const BestOptions *,GHashTable *pins,GHashTable *favorites,GHashTable *ignored);
#endif
