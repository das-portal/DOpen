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

/* Double/right click path: open with a verified backup by default, asking only when an RDB has
 * several PFS3 partitions. */
gboolean dopen_pfs3_browse(DOpenPFS3Manager *manager,
                           GFile *image,
                           DOpenLister *target);

/* Button-bank path: choose partition, read-only/writable and target lister. */
void dopen_pfs3_show_image_actions(DOpenPFS3Manager *manager,
                                   DOpenLister *active);

/* Used by Disk Manager. A requested partition is re-probed before opening. */
gboolean dopen_pfs3_open_partition(DOpenPFS3Manager *, GFile *, int, gboolean, DOpenLister *);
gboolean dopen_pfs3_eject_image(DOpenPFS3Manager *, GFile *);

/* Returns FALSE without dropping a drive entry if a live mount cannot be
 * safely unmounted.  Callers must keep the application open in that case. */
gboolean dopen_pfs3_unmount_all(DOpenPFS3Manager *manager);

G_END_DECLS
