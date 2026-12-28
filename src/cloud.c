/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cloud.h"

#include <gio/gio.h>
#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>


static GMutex cloud_map_mutex;
static GHashTable *cloud_mount_labels;

static void
register_cloud_mount(const char *mount_path, const char *remote)
{
    g_mutex_lock(&cloud_map_mutex);
    if (cloud_mount_labels == NULL)
        cloud_mount_labels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    g_hash_table_replace(cloud_mount_labels,
                         g_canonicalize_filename(mount_path, NULL),
                         g_strdup(remote));
    g_mutex_unlock(&cloud_map_mutex);
}

static char *
cloud_mount_root(void)
{
    return g_build_filename(g_get_user_cache_dir(),
                            "dopen",
                            "cloud-mounts",
                            NULL);
}

static char *
cloud_cache_root(void)
{
    return g_build_filename(g_get_user_cache_dir(),
                            "dopen",
                            "rclone-vfs",
                            NULL);
}

static char *
remote_slug(const char *remote)
{
    g_autofree char *hash = NULL;
    GString *safe;

    hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256,
                                         remote != NULL ? remote : "cloud",
                                         -1);
    safe = g_string_sized_new(48);
    for (const char *p = remote != NULL ? remote : "cloud";
         *p != '\0' && safe->len < 28;
         p++) {
        if (g_ascii_isalnum(*p) || *p == '-' || *p == '_')
            g_string_append_c(safe, *p);
        else
            g_string_append_c(safe, '_');
    }
    if (safe->len == 0)
        g_string_append(safe, "cloud");
    g_string_append_c(safe, '-');
    g_string_append_len(safe, hash, 10);
    return g_string_free(safe, FALSE);
}

static char *
mount_path_for_remote(const char *remote)
{
    g_autofree char *root = cloud_mount_root();
    g_autofree char *slug = remote_slug(remote);
    return g_build_filename(root, slug, NULL);
}

static char *
cache_path_for_remote(const char *remote)
{
    g_autofree char *root = cloud_cache_root();
    g_autofree char *slug = remote_slug(remote);
    return g_build_filename(root, slug, NULL);
}

static char *
mountinfo_escape(const char *path)
{
    GString *escaped = g_string_new(NULL);

    for (const char *p = path; p != NULL && *p != '\0'; p++) {
        switch (*p) {
        case ' ': g_string_append(escaped, "\\040"); break;
        case '\t': g_string_append(escaped, "\\011"); break;
        case '\n': g_string_append(escaped, "\\012"); break;
        case '\\': g_string_append(escaped, "\\134"); break;
        default: g_string_append_c(escaped, *p); break;
        }
    }
    return g_string_free(escaped, FALSE);
}

static gboolean
path_is_mounted(const char *path)
{
    g_autofree char *contents = NULL;
    g_autofree char *escaped = NULL;
    g_auto(GStrv) lines = NULL;

    if (path == NULL || !g_file_get_contents("/proc/self/mountinfo",
                                             &contents,
                                             NULL,
                                             NULL))
        return FALSE;

    escaped = mountinfo_escape(path);
    lines = g_strsplit(contents, "\n", -1);
    for (guint i = 0; lines[i] != NULL; i++) {
        g_auto(GStrv) fields = g_strsplit(lines[i], " ", 0);
        if (g_strv_length(fields) > 4 && g_strcmp0(fields[4], escaped) == 0)
            return TRUE;
    }
    return FALSE;
}

void
dopen_cloud_remote_free(DOpenCloudRemote *remote)
{
    if (remote == NULL)
        return;
    g_free(remote->name);
    g_free(remote);
}

void
dopen_cloud_mount_result_free(DOpenCloudMountResult *result)
{
    if (result == NULL)
        return;
    g_free(result->mount_path);
    g_free(result);
}

gboolean
dopen_cloud_rclone_available(void)
{
    g_autofree char *program = g_find_program_in_path("rclone");
    return program != NULL;
}

GPtrArray *
dopen_cloud_list_remotes(GError **error)
{
    g_autofree char *rclone = g_find_program_in_path("rclone");
    g_autofree char *stdout_text = NULL;
    g_autofree char *stderr_text = NULL;
    g_auto(GStrv) lines = NULL;
    gint exit_status = 0;
    GPtrArray *remotes;

    if (rclone == NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_FOUND,
                            "rclone is not installed. Run install-dependencies.sh to install current official rclone and FUSE.");
        return NULL;
    }

    {
        char *argv[] = {
            rclone,
            "listremotes",
            "--ask-password=false",
            NULL
        };
        if (!g_spawn_sync(NULL,
                          argv,
                          NULL,
                          G_SPAWN_SEARCH_PATH,
                          NULL,
                          NULL,
                          &stdout_text,
                          &stderr_text,
                          &exit_status,
                          error)) {
            return NULL;
        }
    }

    if (!g_spawn_check_wait_status(exit_status, error)) {
        if (error != NULL && *error != NULL && stderr_text != NULL && *stderr_text != '\0') {
            g_prefix_error(error, "%s: ", g_strstrip(stderr_text));
        }
        return NULL;
    }

    remotes = g_ptr_array_new_with_free_func((GDestroyNotify)dopen_cloud_remote_free);
    lines = g_strsplit(stdout_text != NULL ? stdout_text : "", "\n", -1);
    for (guint i = 0; lines[i] != NULL; i++) {
        char *line = g_strstrip(lines[i]);
        gsize length;
        DOpenCloudRemote *remote;

        if (*line == '\0')
            continue;
        length = strlen(line);
        while (length > 0 && line[length - 1] == ':')
            line[--length] = '\0';
        if (*line == '\0')
            continue;

        remote = g_new0(DOpenCloudRemote, 1);
        remote->name = g_strdup(line);
        g_ptr_array_add(remotes, remote);
    }
    return remotes;
}

DOpenCloudMountResult *
dopen_cloud_mount_remote(const char *remote, GError **error)
{
    g_autofree char *rclone = g_find_program_in_path("rclone");
    g_autofree char *mount_path = NULL;
    g_autofree char *cache_path = NULL;
    g_autofree char *source = NULL;
    g_autofree char *stdout_text = NULL;
    g_autofree char *stderr_text = NULL;
    gint exit_status = 0;
    DOpenCloudMountResult *result;

    g_return_val_if_fail(remote != NULL && *remote != '\0', NULL);

    if (rclone == NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_FOUND,
                            "rclone is not installed. Run install-dependencies.sh to install current official rclone and FUSE.");
        return NULL;
    }

    mount_path = mount_path_for_remote(remote);
    cache_path = cache_path_for_remote(remote);
    if (g_mkdir_with_parents(mount_path, 0700) != 0 ||
        g_mkdir_with_parents(cache_path, 0700) != 0) {
        g_set_error(error,
                    G_IO_ERROR,
                    g_io_error_from_errno(errno),
                    "Could not create the cloud mount or cache directory: %s",
                    g_strerror(errno));
        return NULL;
    }

    result = g_new0(DOpenCloudMountResult, 1);
    result->mount_path = g_strdup(mount_path);
    if (path_is_mounted(mount_path)) {
        register_cloud_mount(mount_path, remote);
        return result;
    }

    source = g_strdup_printf("%s:", remote);
    {
        char *argv[] = {
            rclone,
            "mount",
            source,
            mount_path,
            "--daemon",
            "--daemon-wait=20s",
            "--ask-password=false",
            "--vfs-cache-mode=writes",
            "--vfs-write-back=2s",
            "--dir-cache-time=30s",
            "--poll-interval=15s",
            "--cache-dir", cache_path,
            "--umask=022",
            NULL
        };
        if (!g_spawn_sync(NULL,
                          argv,
                          NULL,
                          G_SPAWN_SEARCH_PATH,
                          NULL,
                          NULL,
                          &stdout_text,
                          &stderr_text,
                          &exit_status,
                          error)) {
            dopen_cloud_mount_result_free(result);
            return NULL;
        }
    }

    if (!g_spawn_check_wait_status(exit_status, error) ||
        !path_is_mounted(mount_path)) {
        if (error != NULL && *error == NULL) {
            g_set_error_literal(error,
                                G_IO_ERROR,
                                G_IO_ERROR_FAILED,
                                "rclone did not make the cloud mount available.");
        }
        if (error != NULL && *error != NULL && stderr_text != NULL && *stderr_text != '\0')
            g_prefix_error(error, "%s: ", g_strstrip(stderr_text));
        dopen_cloud_mount_result_free(result);
        return NULL;
    }

    register_cloud_mount(mount_path, remote);
    result->mounted_by_dopen = TRUE;
    return result;
}

gboolean
dopen_cloud_path_is_mount(const char *path)
{
    g_autofree char *root = cloud_mount_root();
    g_autofree char *canonical_path = NULL;
    g_autofree char *canonical_root = NULL;
    gsize root_length;

    if (path == NULL)
        return FALSE;
    canonical_path = g_canonicalize_filename(path, NULL);
    canonical_root = g_canonicalize_filename(root, NULL);
    root_length = strlen(canonical_root);
    return g_str_has_prefix(canonical_path, canonical_root) &&
           (canonical_path[root_length] == G_DIR_SEPARATOR ||
            canonical_path[root_length] == '\0');
}

char *
dopen_cloud_format_path(const char *path)
{
    g_autofree char *canonical = NULL;
    char *formatted = NULL;
    GHashTableIter iter;
    gpointer key;
    gpointer value;

    if (path == NULL)
        return NULL;
    canonical = g_canonicalize_filename(path, NULL);

    g_mutex_lock(&cloud_map_mutex);
    if (cloud_mount_labels != NULL) {
        g_hash_table_iter_init(&iter, cloud_mount_labels);
        while (g_hash_table_iter_next(&iter, &key, &value)) {
            const char *mount_path = key;
            const char *remote = value;
            gsize length = strlen(mount_path);

            if (!g_str_has_prefix(canonical, mount_path) ||
                (canonical[length] != '\0' && canonical[length] != G_DIR_SEPARATOR))
                continue;
            if (canonical[length] == '\0')
                formatted = g_strdup_printf("Cloud:%s", remote);
            else
                formatted = g_strdup_printf("Cloud:%s/%s", remote, canonical + length + 1);
            break;
        }
    }
    g_mutex_unlock(&cloud_map_mutex);
    return formatted;
}

char *
dopen_cloud_resolve_path(const char *display_path)
{
    g_autofree char *remote = NULL;
    const char *relative;
    const char *slash;
    char *resolved = NULL;
    GHashTableIter iter;
    gpointer key;
    gpointer value;

    if (display_path == NULL || !g_str_has_prefix(display_path, "Cloud:"))
        return NULL;
    relative = display_path + strlen("Cloud:");
    slash = strchr(relative, '/');
    remote = slash != NULL ? g_strndup(relative, slash - relative)
                           : g_strdup(relative);
    if (*remote == '\0')
        return NULL;

    g_mutex_lock(&cloud_map_mutex);
    if (cloud_mount_labels != NULL) {
        g_hash_table_iter_init(&iter, cloud_mount_labels);
        while (g_hash_table_iter_next(&iter, &key, &value)) {
            if (g_strcmp0(value, remote) != 0)
                continue;
            resolved = slash != NULL && slash[1] != '\0'
                ? g_build_filename((const char *)key, slash + 1, NULL)
                : g_strdup((const char *)key);
            break;
        }
    }
    g_mutex_unlock(&cloud_map_mutex);
    return resolved;
}

gboolean
dopen_cloud_unmount_path(const char *mount_path, GError **error)
{
    static const char *programs[] = {"fusermount3", "fusermount", "umount"};
    g_autofree char *program = NULL;
    gint exit_status = 0;

    if (mount_path == NULL || !path_is_mounted(mount_path))
        return TRUE;

    for (guint i = 0; i < G_N_ELEMENTS(programs); i++) {
        program = g_find_program_in_path(programs[i]);
        if (program != NULL)
            break;
    }
    if (program == NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_FOUND,
                            "No FUSE unmount helper was found.");
        return FALSE;
    }

    {
        g_autofree char *basename = g_path_get_basename(program);
        gboolean is_fuse = g_str_has_prefix(basename, "fusermount");
        char *argv_fuse[] = {program, "-u", (char *)mount_path, NULL};
        char *argv_umount[] = {program, (char *)mount_path, NULL};
        if (!g_spawn_sync(NULL,
                          is_fuse ? argv_fuse : argv_umount,
                          NULL,
                          G_SPAWN_SEARCH_PATH,
                          NULL,
                          NULL,
                          NULL,
                          NULL,
                          &exit_status,
                          error)) {
            return FALSE;
        }
    }
    return g_spawn_check_wait_status(exit_status, error);
}

char *
dopen_cloud_find_terminal(void)
{
    static const char *terminals[] = {
        "x-terminal-emulator",
        "lxterminal",
        "foot",
        "xfce4-terminal",
        "gnome-terminal",
        "konsole"
    };

    for (guint i = 0; i < G_N_ELEMENTS(terminals); i++) {
        char *program = g_find_program_in_path(terminals[i]);
        if (program != NULL)
            return program;
    }
    return NULL;
}
