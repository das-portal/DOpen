/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef struct _AmiDrives AmiDrives;
typedef void (*AmiDriveOpenFunc)(const char *path, gpointer user_data);
typedef void (*AmiDriveEjectFunc)(const char *path, gpointer user_data);

AmiDrives *ami_drives_new(GtkWindow *parent,
                          AmiDriveOpenFunc open_func,
                          gpointer user_data);
GtkWidget *ami_drives_get_widget(AmiDrives *drives);
const char *ami_drives_get_path(AmiDrives *drives, guint index);

gboolean ami_drives_add_assign(AmiDrives *drives,
                                const char *name,
                                const char *path,
                                GError **error);

void ami_drives_show_cloud_accounts(AmiDrives *drives);
void ami_drives_reload_cloud_accounts(AmiDrives *drives);
void ami_drives_open_trash(AmiDrives *drives);
void ami_drives_empty_trash(AmiDrives *drives);

/* Runtime-only filesystem mounts. These rows are never written to drives.ini. */
void ami_drives_add_temporary_mount(AmiDrives *drives,
                                    const char *name,
                                    const char *mount_path,
                                    const char *source_path,
                                    gboolean writable,
                                    AmiDriveEjectFunc eject_func,
                                    gpointer eject_data);
void ami_drives_remove_temporary_mount(AmiDrives *drives,
                                       const char *mount_path);

G_END_DECLS
