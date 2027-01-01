/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gtk/gtk.h>

#include "drives.h"
#include "lister.h"

G_BEGIN_DECLS

typedef struct _DOpenPFS3Manager DOpenPFS3Manager;

DOpenPFS3Manager *dopen_pfs3_manager_new(GtkWindow *window,
                                         DOpenLister *left,
                                         DOpenLister *right,
                                         AmiDrives *drives);
void dopen_pfs3_manager_free(DOpenPFS3Manager *manager);

gboolean dopen_pfs3_is_image(GFile *file);
/* Refuse stale or replaced DOpen-managed mount paths, including after eject. */
gboolean dopen_pfs3_check_file(GFile *file, GError **error);
/* True even if the managed path has become stale; never fall back to
 * sidecar or Linux operations on this path without checking its mount. */
gboolean dopen_pfs3_is_managed_path(GFile *file);
/* Owned current mount root, or NULL for stale, unmounted or non-PFS paths. */
GFile *dopen_pfs3_get_mount_root(GFile *file);

/* Double/right click path: open with a verified backup by default, asking only when an RDB has
 * several PFS3 partitions. */
gboolean dopen_pfs3_browse(DOpenPFS3Manager *manager,
                           GFile *image,
                           DOpenLister *target);

/* Button-bank path: choose partition, read-only/writable and target lister. */
void dopen_pfs3_show_image_actions(DOpenPFS3Manager *manager,
                                   DOpenLister *active);

/* Used by Disk Manager. A requested partition is re-probed before opening.
 * NULL target opens the live mount in the default Linux file manager. */
gboolean dopen_pfs3_open_partition(DOpenPFS3Manager *, GFile *, int, gboolean, DOpenLister *);
void dopen_pfs3_show_mounted_linux(DOpenPFS3Manager *, GFile *);
gboolean dopen_pfs3_eject_image(DOpenPFS3Manager *, GFile *);
gboolean dopen_pfs3_has_image(DOpenPFS3Manager *,const char *);
char *dopen_pfs3_mount_status(DOpenPFS3Manager *);

/* Returns FALSE without dropping a drive entry if a live mount cannot be
 * safely unmounted.  Callers must keep the application open in that case. */
gboolean dopen_pfs3_unmount_all(DOpenPFS3Manager *manager);

G_END_DECLS
