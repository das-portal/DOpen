/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* Amiga .info companion helpers. Returned GFiles/strings are newly allocated. */
GFile *dopen_info_companion_for(GFile *file);
GFile *dopen_info_target_for(GFile *file);
char  *dopen_amiga_icon_type_label(GFile *info_file);
char  *dopen_amiga_icon_preview(GFile *info_file);
char  *dopen_amiga_icon_preview_path(GFile *info_file, gboolean *needs_render);
gboolean dopen_amiga_icon_render_manifest(const char *manifest_path);
char  *dopen_find_icon_helper(void);

/* Archive integration used by listers and archive operations. */
gboolean dopen_is_lha_file(GFile *file);
gboolean dopen_is_archive_file(GFile *file);
gboolean dopen_extract_lha_to(GFile *archive,
                             const char *destination,
                             char **output,
                             GError **error);
gboolean dopen_extract_archive_to(GFile *archive,
                                  const char *destination,
                                  char **output,
                                  GError **error);

/* Resolve Amiga-style NAME: paths from ~/.config/dopen/drives.ini. */
char *dopen_resolve_assign_path(const char *text);
/* Convert a local path beneath the longest configured drive into NAME:relative/path. */
char *dopen_format_amiga_path(GFile *file);
/* Runtime-only assign names used by mounted images; never saved to drives.ini. */
void dopen_register_temporary_assign(const char *name, const char *path);
void dopen_unregister_temporary_assign(const char *path);
/* Launch all files in one detached default-application request. */
gboolean dopen_launch_files_default_detached(GPtrArray *files, GError **error);

G_END_DECLS
