/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
    char *name;
} DOpenCloudRemote;

typedef struct {
    char *mount_path;
    gboolean mounted_by_dopen;
} DOpenCloudMountResult;

void dopen_cloud_remote_free(DOpenCloudRemote *remote);
void dopen_cloud_mount_result_free(DOpenCloudMountResult *result);

gboolean dopen_cloud_rclone_available(void);
GPtrArray *dopen_cloud_list_remotes(GError **error); /* DOpenCloudRemote* */
DOpenCloudMountResult *dopen_cloud_mount_remote(const char *remote,
                                                GError **error);
/* Lexical namespace recognition is separate from this live identity guard. */
gboolean dopen_cloud_check_path(const char *path, GError **error);
gboolean dopen_cloud_path_is_mount(const char *path);
char *dopen_cloud_format_path(const char *path); /* Cloud:Remote/path or NULL */
char *dopen_cloud_resolve_path(const char *display_path); /* local mount path or NULL */
gboolean dopen_cloud_unmount_path(const char *mount_path, GError **error);
char *dopen_cloud_find_terminal(void);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(DOpenCloudMountResult, dopen_cloud_mount_result_free)

G_END_DECLS
