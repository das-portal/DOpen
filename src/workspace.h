/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <gtk/gtk.h>
typedef void (*DOpenOpenVolume)(const char *, int, gboolean, gpointer);
typedef void (*DOpenEjectVolume)(const char *, gpointer);
void dopen_workspace_setup(GtkWindow *, GtkWidget *, DOpenOpenVolume, DOpenEjectVolume, gpointer);
gboolean dopen_disk_show(const char *path);
gboolean dopen_disk_can_close(void);
GtkWidget *dopen_collection_create(GtkWindow *window);
gboolean dopen_collection_can_close(void);
