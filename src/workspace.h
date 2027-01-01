/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <gtk/gtk.h>
typedef void (*DOpenOpenVolume)(const char *, int, gboolean, gboolean, gpointer);
typedef void (*DOpenShowLinux)(const char *, gpointer);
typedef void (*DOpenEjectVolume)(const char *, gpointer);
typedef void (*DOpenUseForGames)(const char *,const char *,gpointer);
typedef gboolean (*DOpenImageMounted)(const char *,gpointer);
void dopen_workspace_setup(GtkWindow *, GtkWidget *, DOpenOpenVolume, DOpenShowLinux, DOpenEjectVolume, DOpenUseForGames, DOpenImageMounted,gpointer);
gboolean dopen_disk_show(const char *path);
gboolean dopen_disk_can_close(void);
GtkWidget *dopen_collection_create(GtkWindow *window);
gboolean dopen_collection_can_close(void);
void dopen_collection_open_partition(const char *,const char *);
char *dopen_collection_mount_status(void);
