/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "amiga_bridge.h"
#include "tar_safe.h"

#include <glib/gstdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char *name;
    char *path;
} TemporaryAssign;

static GPtrArray *temporary_assigns;

static void temporary_assign_free(TemporaryAssign *assign)
{
    if (assign == NULL) return;
    g_free(assign->name);
    g_free(assign->path);
    g_free(assign);
}

void dopen_register_temporary_assign(const char *name, const char *path)
{
    TemporaryAssign *assign;
    if (name == NULL || path == NULL) return;
    if (temporary_assigns == NULL)
        temporary_assigns = g_ptr_array_new_with_free_func(
            (GDestroyNotify)temporary_assign_free);
    dopen_unregister_temporary_assign(path);
    assign = g_new0(TemporaryAssign, 1);
    assign->name = g_strdup(name);
    while (g_str_has_suffix(assign->name, ":"))
        assign->name[strlen(assign->name) - 1] = '\0';
    assign->path = g_canonicalize_filename(path, NULL);
    g_ptr_array_add(temporary_assigns, assign);
}

void dopen_unregister_temporary_assign(const char *path)
{
    g_autofree char *canonical = NULL;
    if (temporary_assigns == NULL || path == NULL) return;
    canonical = g_canonicalize_filename(path, NULL);
    for (gint i = (gint)temporary_assigns->len - 1; i >= 0; i--) {
        TemporaryAssign *assign = g_ptr_array_index(temporary_assigns, (guint)i);
        if (g_strcmp0(assign->path, canonical) == 0)
            g_ptr_array_remove_index(temporary_assigns, (guint)i);
    }
}
#include <unistd.h>

static gboolean
has_suffix_ci(const char *name, const char *suffix)
{
    g_autofree char *lower_name = name != NULL ? g_ascii_strdown(name, -1) : NULL;
    g_autofree char *lower_suffix = g_ascii_strdown(suffix, -1);
    return lower_name != NULL && g_str_has_suffix(lower_name, lower_suffix);
}

GFile *
dopen_info_companion_for(GFile *file)
{
    g_autofree char *basename = NULL;
    g_autoptr(GFile) parent = NULL;
    g_autofree char *info_name = NULL;
    g_autoptr(GFile) info = NULL;

    g_return_val_if_fail(G_IS_FILE(file), NULL);

    basename = g_file_get_basename(file);
    if (basename == NULL)
        return NULL;

    if (has_suffix_ci(basename, ".info"))
        return g_file_query_exists(file, NULL) ? g_object_ref(file) : NULL;

    parent = g_file_get_parent(file);
    if (parent == NULL)
        return NULL;

    info_name = g_strconcat(basename, ".info", NULL);
    info = g_file_get_child(parent, info_name);
    return g_file_query_exists(info, NULL) ? g_steal_pointer(&info) : NULL;
}

GFile *
dopen_info_target_for(GFile *file)
{
    g_autofree char *basename = NULL;
    g_autoptr(GFile) parent = NULL;
    g_autofree char *base_name = NULL;
    g_autoptr(GFile) base = NULL;

    g_return_val_if_fail(G_IS_FILE(file), NULL);

    basename = g_file_get_basename(file);
    if (basename == NULL || !has_suffix_ci(basename, ".info"))
        return g_object_ref(file);

    parent = g_file_get_parent(file);
    if (parent == NULL)
        return g_object_ref(file);

    base_name = g_strndup(basename, strlen(basename) - strlen(".info"));
    base = g_file_get_child(parent, base_name);
    return g_file_query_exists(base, NULL) ? g_steal_pointer(&base)
                                           : g_object_ref(file);
}

static gboolean
read_icon_header(GFile *file, guint8 header[78])
{
    g_autofree char *path = g_file_get_path(file);
    FILE *stream;
    size_t read_size;

    if (path == NULL)
        return FALSE;

    stream = g_fopen(path, "rb");
    if (stream == NULL)
        return FALSE;

    read_size = fread(header, 1, 78, stream);
    fclose(stream);
    return read_size == 78 && header[0] == 0xe3 && header[1] == 0x10;
}

char *
dopen_amiga_icon_type_label(GFile *info_file)
{
    guint8 header[78];

    if (!read_icon_header(info_file, header))
        return g_strdup("Amiga Icon");

    switch (header[48]) {
    case 1: return g_strdup("Amiga Volume");
    case 2: return g_strdup("Amiga Drawer");
    case 3: return g_strdup("Amiga Tool");
    case 4: return g_strdup("Amiga Project");
    case 5: return g_strdup("Amiga Trash");
    case 6: return g_strdup("Amiga Device");
    case 7: return g_strdup("Amiga Kick");
    case 8: return g_strdup("Amiga AppIcon");
    default: return g_strdup("Amiga Icon");
    }
}

char *
dopen_find_icon_helper(void)
{
    const char *environment = g_getenv("DOPEN_ICON_HELPER");
    g_autofree char *program = NULL;
    char executable[4096];
    ssize_t length;

    if (environment != NULL && g_file_test(environment, G_FILE_TEST_IS_EXECUTABLE))
        return g_strdup(environment);

    length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (length > 0) {
        g_autofree char *directory = NULL;
        g_autofree char *candidate = NULL;

        executable[length] = '\0';
        directory = g_path_get_dirname(executable);

        /* Installed builds place the helper beside the DOpen executable. */
        candidate = g_build_filename(directory, "dopen-icon-helper", NULL);
        if (g_file_test(candidate, G_FILE_TEST_IS_EXECUTABLE))
            return g_canonicalize_filename(candidate, NULL);

        g_clear_pointer(&candidate, g_free);
        /* Source-tree builds run ./build/dopen with the helper in ../tools. */
        candidate = g_build_filename(directory, "..", "tools", "dopen-icon-helper", NULL);
        if (g_file_test(candidate, G_FILE_TEST_IS_EXECUTABLE))
            return g_canonicalize_filename(candidate, NULL);
    }

    {
        g_autofree char *current = g_get_current_dir();
        g_autofree char *candidate = g_build_filename(current,
                                                       "tools",
                                                       "dopen-icon-helper",
                                                       NULL);
        if (g_file_test(candidate, G_FILE_TEST_IS_EXECUTABLE))
            return g_steal_pointer(&candidate);
    }

    /* Keep PATH as the final fallback.  Source-tree builds must use the
     * helper shipped with the source being tested, rather than an older
     * dopen-icon-helper left behind by a previously installed package. */
    program = g_find_program_in_path("dopen-icon-helper");
    if (program != NULL)
        return g_steal_pointer(&program);

    return NULL;
}

char *
dopen_amiga_icon_preview_path(GFile *info_file, gboolean *needs_render)
{
    g_autofree char *path = NULL;
    g_autoptr(GFileInfo) info = NULL;
    g_autofree char *identity = NULL;
    g_autofree char *hash = NULL;
    g_autofree char *cache_dir = NULL;
    g_autofree char *preview = NULL;

    g_return_val_if_fail(G_IS_FILE(info_file), NULL);

    if (needs_render != NULL)
        *needs_render = FALSE;

    path = g_file_get_path(info_file);
    if (path == NULL)
        return NULL;

    info = g_file_query_info(info_file,
                             G_FILE_ATTRIBUTE_TIME_MODIFIED ","
                             G_FILE_ATTRIBUTE_STANDARD_SIZE,
                             G_FILE_QUERY_INFO_NONE,
                             NULL,
                             NULL);
    identity = g_strdup_printf("%s:%" G_GUINT64_FORMAT ":%" G_GOFFSET_FORMAT,
                               path,
                               info != NULL ? g_file_info_get_attribute_uint64(info,
                                   G_FILE_ATTRIBUTE_TIME_MODIFIED) : 0,
                               info != NULL ? g_file_info_get_size(info) : 0);
    hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, identity, -1);
    cache_dir = g_build_filename(g_get_user_cache_dir(), "dopen", "icons", NULL);
    preview = g_build_filename(cache_dir, hash, NULL);
    {
        g_autofree char *with_extension = g_strconcat(preview, ".png", NULL);
        g_free(preview);
        preview = g_steal_pointer(&with_extension);
    }

    if (needs_render != NULL)
        *needs_render = !g_file_test(preview, G_FILE_TEST_IS_REGULAR);
    return g_steal_pointer(&preview);
}

gboolean
dopen_amiga_icon_render_manifest(const char *manifest_path)
{
    g_autofree char *helper = NULL;
    g_autoptr(GError) error = NULL;
    gint wait_status = 0;
    char *argv[4];

    if (manifest_path == NULL)
        return FALSE;

    helper = dopen_find_icon_helper();
    if (helper == NULL)
        return FALSE;

    argv[0] = helper;
    argv[1] = "render-list";
    argv[2] = (char *)manifest_path;
    argv[3] = NULL;

    return g_spawn_sync(NULL,
                        argv,
                        NULL,
                        G_SPAWN_SEARCH_PATH,
                        NULL,
                        NULL,
                        NULL,
                        NULL,
                        &wait_status,
                        &error) &&
           g_spawn_check_wait_status(wait_status, &error);
}

char *
dopen_amiga_icon_preview(GFile *info_file)
{
    g_autofree char *path = NULL;
    g_autofree char *helper = NULL;
    g_autofree char *preview = NULL;
    g_autoptr(GError) error = NULL;
    gboolean needs_render = FALSE;
    gint wait_status = 0;

    g_return_val_if_fail(G_IS_FILE(info_file), NULL);

    preview = dopen_amiga_icon_preview_path(info_file, &needs_render);
    if (preview == NULL || !needs_render)
        return g_steal_pointer(&preview);

    path = g_file_get_path(info_file);
    helper = dopen_find_icon_helper();
    if (path == NULL || helper == NULL)
        return NULL;

    {
        g_autofree char *preview_dir = g_path_get_dirname(preview);
        g_mkdir_with_parents(preview_dir, 0700);
    }
    {
        char *argv[] = { helper, "render", path, preview, NULL };
        if (!g_spawn_sync(NULL,
                          argv,
                          NULL,
                          G_SPAWN_SEARCH_PATH,
                          NULL,
                          NULL,
                          NULL,
                          NULL,
                          &wait_status,
                          &error) ||
            !g_spawn_check_wait_status(wait_status, &error)) {
            g_remove(preview);
            return NULL;
        }
    }

    return g_file_test(preview, G_FILE_TEST_IS_REGULAR)
        ? g_steal_pointer(&preview)
        : NULL;
}

gboolean
dopen_is_lha_file(GFile *file)
{
    g_autofree char *basename = NULL;

    g_return_val_if_fail(G_IS_FILE(file), FALSE);
    basename = g_file_get_basename(file);
    return basename != NULL &&
           (has_suffix_ci(basename, ".lha") || has_suffix_ci(basename, ".lzh"));
}

gboolean
dopen_is_archive_file(GFile *file)
{
    static const char *suffixes[] = {
        ".lha", ".lzh", ".zip", ".7z", ".rar", ".tar",
        ".tar.gz", ".tgz", ".tar.bz2", ".tbz2",
        ".tar.xz", ".txz", ".tar.zst", ".tzst",
        ".gz", ".bz2", ".xz", ".zst", ".jar", ".cbz", NULL
    };
    g_autofree char *basename = NULL;

    g_return_val_if_fail(G_IS_FILE(file), FALSE);
    basename = g_file_get_basename(file);
    if (basename == NULL)
        return FALSE;

    for (guint i = 0; suffixes[i] != NULL; i++) {
        if (has_suffix_ci(basename, suffixes[i]))
            return TRUE;
    }
    return FALSE;
}

static gboolean
spawn_capture(char **argv, char **output, GError **error)
{
    g_autofree char *standard_output = NULL;
    g_autofree char *standard_error = NULL;
    gint status = 0;

    if (!g_spawn_sync(NULL,
                      argv,
                      NULL,
                      G_SPAWN_SEARCH_PATH,
                      NULL,
                      NULL,
                      &standard_output,
                      &standard_error,
                      &status,
                      error)) {
        return FALSE;
    }

    if (!g_spawn_check_wait_status(status, error)) {
        if (standard_error != NULL && *standard_error != '\0') {
            g_prefix_error(error, "%s\n", standard_error);
        }
        return FALSE;
    }

    if (output != NULL) {
        *output = standard_output != NULL && *standard_output != '\0'
            ? g_steal_pointer(&standard_output)
            : g_steal_pointer(&standard_error);
    }
    return TRUE;
}

gboolean
dopen_extract_lha_to(GFile *archive,
                    const char *destination,
                    char **output,
                    GError **error)
{
    g_autofree char *path = NULL;
    g_autofree char *lha = NULL;
    g_autofree char *seven_zip = NULL;
    g_autofree char *bsdtar = NULL;

    g_return_val_if_fail(G_IS_FILE(archive), FALSE);
    g_return_val_if_fail(destination != NULL, FALSE);

    path = g_file_get_path(archive);
    if (path == NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_SUPPORTED,
                            "LHA browsing requires a local archive file.");
        return FALSE;
    }

    lha = g_find_program_in_path("lha");
    if (lha == NULL)
        lha = g_find_program_in_path("jlha");
    if (lha != NULL) {
        g_autofree char *command = g_strdup_printf("xq2fw=%s", destination);
        char *argv[] = { lha, command, path, NULL };
        return spawn_capture(argv, output, error);
    }

    seven_zip = g_find_program_in_path("7zz");
    if (seven_zip == NULL)
        seven_zip = g_find_program_in_path("7z");
    if (seven_zip != NULL) {
        g_autofree char *option = g_strdup_printf("-o%s", destination);
        char *argv[] = { seven_zip, "x", "-y", option, path, NULL };
        return spawn_capture(argv, output, error);
    }

    bsdtar = g_find_program_in_path("bsdtar");
    if (bsdtar != NULL) {
        char *argv[] = { bsdtar, "-xf", path, "-C", (char *)destination, NULL };
        return spawn_capture(argv, output, error);
    }

    g_set_error_literal(error,
                        G_IO_ERROR,
                        G_IO_ERROR_NOT_FOUND,
                        "Install lhasa, 7zip or libarchive-tools to browse LHA archives.");
    return FALSE;
}


gboolean
dopen_extract_archive_to(GFile *archive,
                         const char *destination,
                         char **output,
                         GError **error)
{
    g_autofree char *path = NULL;
    g_autofree char *basename = NULL;
    g_autofree char *seven_zip = NULL;
    g_autofree char *bsdtar = NULL;
    g_autofree char *unzip = NULL;
    g_autofree char *tar = NULL;

    g_return_val_if_fail(G_IS_FILE(archive), FALSE);
    g_return_val_if_fail(destination != NULL, FALSE);

    if (!dopen_is_archive_file(archive)) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_SUPPORTED,
                            "The selected file is not a supported archive.");
        return FALSE;
    }

    if (dopen_is_lha_file(archive))
        return dopen_extract_lha_to(archive, destination, output, error);

    path = g_file_get_path(archive);
    basename = g_file_get_basename(archive);
    if (path == NULL) {
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_NOT_SUPPORTED,
                            "Archive browsing requires a local archive file.");
        return FALSE;
    }

    if (dopen_safe_tar_name(path)) {
        g_autofree char *python=g_find_program_in_path("python3");
        if(!python){
            g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_NOT_FOUND,"Python 3 is required for safe TAR browsing.");
            return FALSE;
        }
        char *argv[]={python,"-c",(char *)dopen_tar_script,path,(char *)destination,"extract",NULL};
        return spawn_capture(argv,output,error);
    }

    seven_zip = g_find_program_in_path("7zz");
    if (seven_zip == NULL)
        seven_zip = g_find_program_in_path("7z");
    if (seven_zip != NULL) {
        g_autofree char *option = g_strdup_printf("-o%s", destination);
        char *argv[] = { seven_zip, "x", "-y", option, path, NULL };
        return spawn_capture(argv, output, error);
    }

    bsdtar = g_find_program_in_path("bsdtar");
    if (bsdtar != NULL) {
        char *argv[] = { bsdtar, "-xf", path, "-C", (char *)destination, NULL };
        return spawn_capture(argv, output, error);
    }

    if (basename != NULL &&
        (has_suffix_ci(basename, ".zip") ||
         has_suffix_ci(basename, ".jar") ||
         has_suffix_ci(basename, ".cbz"))) {
        unzip = g_find_program_in_path("unzip");
        if (unzip != NULL) {
            char *argv[] = { unzip, "-o", path, "-d", (char *)destination, NULL };
            return spawn_capture(argv, output, error);
        }
    }

    if (basename != NULL &&
        (has_suffix_ci(basename, ".tar") ||
         has_suffix_ci(basename, ".tar.gz") ||
         has_suffix_ci(basename, ".tgz") ||
         has_suffix_ci(basename, ".tar.bz2") ||
         has_suffix_ci(basename, ".tbz2") ||
         has_suffix_ci(basename, ".tar.xz") ||
         has_suffix_ci(basename, ".txz") ||
         has_suffix_ci(basename, ".tar.zst") ||
         has_suffix_ci(basename, ".tzst"))) {
        tar = g_find_program_in_path("tar");
        if (tar != NULL) {
            char *argv[] = { tar, "-xf", path, "-C", (char *)destination, NULL };
            return spawn_capture(argv, output, error);
        }
    }

    g_set_error_literal(error,
                        G_IO_ERROR,
                        G_IO_ERROR_NOT_FOUND,
                        "Install 7zip or libarchive-tools to browse this archive type.");
    return FALSE;
}

char *
dopen_resolve_assign_path(const char *text)
{
    const char *colon;
    g_autofree char *assign_name = NULL;
    g_autofree char *config_path = NULL;
    g_autoptr(GKeyFile) key = NULL;
    gint count;

    if (text == NULL || (colon = strchr(text, ':')) == NULL || colon == text)
        return NULL;

    /* Do not interpret URI schemes (trash://, file://, etc.) as assigns. */
    if (colon[1] == '/' && colon[2] == '/')
        return NULL;

    assign_name = g_strndup(text, (gsize)(colon - text));
    if (temporary_assigns != NULL) {
        for (guint i = 0; i < temporary_assigns->len; i++) {
            TemporaryAssign *assign = g_ptr_array_index(temporary_assigns, i);
            if (g_ascii_strcasecmp(assign->name, assign_name) == 0) {
                const char *remainder = colon + 1;
                while (*remainder == '/') remainder++;
                return *remainder == '\0'
                    ? g_strdup(assign->path)
                    : g_build_filename(assign->path, remainder, NULL);
            }
        }
    }
    config_path = g_build_filename(g_get_user_config_dir(),
                                   "dopen",
                                   "drives.ini",
                                   NULL);
    key = g_key_file_new();
    if (!g_key_file_load_from_file(key, config_path, G_KEY_FILE_NONE, NULL))
        return NULL;

    count = g_key_file_get_integer(key, "General", "Count", NULL);
    for (gint i = 0; i < MAX(count, 0); i++) {
        g_autofree char *group = g_strdup_printf("Drive %d", i);
        g_autofree char *name = g_key_file_get_string(key, group, "Name", NULL);
        g_autofree char *path = g_key_file_get_string(key, group, "Path", NULL);

        if (name == NULL || path == NULL)
            continue;

        {
            gsize name_length = strlen(name);
            if (name_length > 0 && name[name_length - 1] == ':')
                name[name_length - 1] = '\0';
        }

        if (g_ascii_strcasecmp(name, assign_name) == 0) {
            const char *remainder = colon + 1;
            while (*remainder == '/')
                remainder++;
            return *remainder == '\0'
                ? g_strdup(path)
                : g_build_filename(path, remainder, NULL);
        }
    }

    return NULL;
}


char *
dopen_format_amiga_path(GFile *file)
{
    g_autofree char *path = NULL;
    g_autofree char *canonical_path = NULL;
    g_autofree char *config_path = NULL;
    g_autoptr(GKeyFile) key = NULL;
    char *best = NULL;
    gsize best_length = 0;
    gint count;

    g_return_val_if_fail(G_IS_FILE(file), NULL);
    path = g_file_get_path(file);
    if (path == NULL)
        return NULL;
    canonical_path = g_canonicalize_filename(path, NULL);
    if (temporary_assigns != NULL) {
        for (guint i = 0; i < temporary_assigns->len; i++) {
            TemporaryAssign *assign = g_ptr_array_index(temporary_assigns, i);
            gsize base_length = strlen(assign->path);
            const char *relative;
            if (base_length < best_length ||
                strncmp(canonical_path, assign->path, base_length) != 0 ||
                (canonical_path[base_length] != '\0' &&
                 canonical_path[base_length] != G_DIR_SEPARATOR)) continue;
            relative = canonical_path + base_length;
            while (*relative == G_DIR_SEPARATOR) relative++;
            g_free(best);
            best = *relative == '\0'
                ? g_strdup_printf("%s:", assign->name)
                : g_strdup_printf("%s:%s", assign->name, relative);
            best_length = base_length;
        }
    }
    config_path = g_build_filename(g_get_user_config_dir(), "dopen", "drives.ini", NULL);
    key = g_key_file_new();
    if (!g_key_file_load_from_file(key, config_path, G_KEY_FILE_NONE, NULL))
        return best;

    count = g_key_file_get_integer(key, "General", "Count", NULL);
    for (gint i = 0; i < MAX(count, 0); i++) {
        g_autofree char *group = g_strdup_printf("Drive %d", i);
        g_autofree char *name = g_key_file_get_string(key, group, "Name", NULL);
        g_autofree char *base = g_key_file_get_string(key, group, "Path", NULL);
        g_autofree char *canonical_base = NULL;
        gsize base_length;

        if (name == NULL || base == NULL)
            continue;
        while (g_str_has_suffix(name, ":"))
            name[strlen(name) - 1] = '\0';
        canonical_base = g_canonicalize_filename(base, NULL);
        base_length = strlen(canonical_base);
        if (base_length < best_length || strncmp(canonical_path, canonical_base, base_length) != 0)
            continue;
        if (canonical_path[base_length] != '\0' && canonical_path[base_length] != G_DIR_SEPARATOR)
            continue;

        const char *relative = canonical_path + base_length;
        while (*relative == G_DIR_SEPARATOR)
            relative++;
        g_free(best);
        best = *relative == '\0'
            ? g_strdup_printf("%s:", name)
            : g_strdup_printf("%s:%s", name, relative);
        best_length = base_length;
    }
    return best;
}

static gboolean
launch_with_quiet_stdio(GAppInfo *application, GList *files, GError **error)
{
    int null_fd = -1;
    int saved_out = -1;
    int saved_err = -1;
    gboolean result;

    null_fd = open("/dev/null", O_WRONLY);
    if (null_fd >= 0) {
        saved_out = dup(STDOUT_FILENO);
        saved_err = dup(STDERR_FILENO);
        if (saved_out >= 0)
            dup2(null_fd, STDOUT_FILENO);
        if (saved_err >= 0)
            dup2(null_fd, STDERR_FILENO);
    }

    result = g_app_info_launch(application, files, NULL, error);

    if (saved_out >= 0) {
        dup2(saved_out, STDOUT_FILENO);
        close(saved_out);
    }
    if (saved_err >= 0) {
        dup2(saved_err, STDERR_FILENO);
        close(saved_err);
    }
    if (null_fd >= 0)
        close(null_fd);
    return result;
}

gboolean
dopen_launch_files_default_detached(GPtrArray *files, GError **error)
{
    g_autoptr(GFileInfo) info = NULL;
    g_autoptr(GAppInfo) application = NULL;
    GList *list = NULL;
    const char *content_type;
    gboolean result;

    g_return_val_if_fail(files != NULL && files->len > 0, FALSE);
    info = g_file_query_info(g_ptr_array_index(files, 0),
                             G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
                             G_FILE_QUERY_INFO_NONE, NULL, error);
    if (info == NULL)
        return FALSE;
    content_type = g_file_info_get_content_type(info);
    application = content_type != NULL
        ? g_app_info_get_default_for_type(content_type, FALSE)
        : NULL;
    if (application == NULL) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                            "No default application is available for this file type.");
        return FALSE;
    }

    for (guint i = 0; i < files->len; i++)
        list = g_list_append(list, g_ptr_array_index(files, i));
    result = launch_with_quiet_stdio(application, list, error);
    g_list_free(list);
    return result;
}
