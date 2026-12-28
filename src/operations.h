/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gtk/gtk.h>
#include "drives.h"
#include "lister.h"

typedef void (*DOpenImageActionsFunc)(DOpenLister *active, gpointer user_data);

typedef struct {
    GtkWindow *window;
    DOpenLister *source;
    DOpenLister *destination;
    DOpenLister *active;
    AmiDrives *drives;
    GQueue *undo_history;
    char *undo_backup_root;
    DOpenImageActionsFunc image_actions_func;
    gpointer image_actions_data;
} DOpenOperationContext;

void dopen_operation_run(const char *command, DOpenOperationContext *ctx);
void dopen_operation_context_clear(DOpenOperationContext *ctx);
gboolean dopen_operation_handle_activated_file(DOpenOperationContext *ctx,
                                                GFile *file);

gboolean dopen_operation_transfer_files(DOpenOperationContext *ctx,
                                         DOpenLister *source,
                                         DOpenLister *target,
                                         GPtrArray *files,
                                         GFile *destination,
                                         gboolean move);
