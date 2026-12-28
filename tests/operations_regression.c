/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <string.h>

static gboolean regression_g_file_copy(GFile *source,
                                       GFile *destination,
                                       GFileCopyFlags flags,
                                       GCancellable *cancellable,
                                       GFileProgressCallback progress_callback,
                                       gpointer progress_data,
                                       GError **error);

#define g_file_copy regression_g_file_copy
#include "../src/operations.c"
#undef g_file_copy

static gboolean fail_main_copy_and_create_sidecar = FALSE;

static gboolean
regression_g_file_copy(GFile *source,
                       GFile *destination,
                       GFileCopyFlags flags,
                       GCancellable *cancellable,
                       GFileProgressCallback progress_callback,
                       gpointer progress_data,
                       GError **error)
{
    g_autofree char *destination_basename = g_file_get_basename(destination);

    if (fail_main_copy_and_create_sidecar &&
        g_strcmp0(destination_basename, "target") == 0) {
        g_autofree char *destination_path = g_file_get_path(destination);
        g_autofree char *sidecar_path = g_strconcat(destination_path, ".uaem", NULL);
        GError *sidecar_error = NULL;

        fail_main_copy_and_create_sidecar = FALSE;
        g_assert_true(g_file_set_contents(sidecar_path,
                                          "concurrent metadata",
                                          -1,
                                          &sidecar_error));
        g_assert_no_error(sidecar_error);
        g_set_error_literal(error,
                            G_IO_ERROR,
                            G_IO_ERROR_FAILED,
                            "injected main copy failure");
        return FALSE;
    }

    return g_file_copy(source,
                       destination,
                       flags,
                       cancellable,
                       progress_callback,
                       progress_data,
                       error);
}

static char *
make_test_dir(void)
{
    GError *error = NULL;
    char *path = g_dir_make_tmp("dopen-operations-test-XXXXXX", &error);
    g_assert_no_error(error);
    g_assert_nonnull(path);
    return path;
}

static void
assert_file_contents(const char *path, const char *expected)
{
    g_autofree char *contents = NULL;
    gsize length = 0;
    GError *error = NULL;

    g_assert_true(g_file_get_contents(path, &contents, &length, &error));
    g_assert_no_error(error);
    g_assert_cmpstr(contents, ==, expected);
}

static void
test_regular_file_inside_target_and_alias(void)
{
    g_autofree char *root = make_test_dir();
    g_autofree char *target_path = g_build_filename(root, "target", NULL);
    g_autofree char *alias_path = g_build_filename(root, "target-alias", NULL);
    g_autofree char *source_path = g_build_filename(target_path, "item", NULL);
    g_autofree char *alias_source_path = g_build_filename(alias_path, "item", NULL);
    g_autoptr(GFile) target = NULL;
    g_autoptr(GFile) source = NULL;
    g_autoptr(GFile) alias_source = NULL;
    GError *error = NULL;

    g_assert_cmpint(g_mkdir(target_path, 0700), ==, 0);
    g_assert_cmpint(symlink(target_path, alias_path), ==, 0);
    g_assert_true(g_file_set_contents(source_path, "data", -1, &error));
    g_assert_no_error(error);

    source = g_file_new_for_path(source_path);
    target = g_file_new_for_path(target_path);
    alias_source = g_file_new_for_path(alias_source_path);

    g_assert_true(transfer_overlaps(source, target, FALSE));
    g_assert_true(transfer_overlaps(alias_source, target, FALSE));

    g_assert_cmpint(g_remove(source_path), ==, 0);
    g_assert_cmpint(g_remove(alias_path), ==, 0);
    g_assert_cmpint(g_rmdir(target_path), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

static void
test_failed_main_copy_keeps_concurrent_sidecar(void)
{
    g_autofree char *root = make_test_dir();
    g_autofree char *source_path = g_build_filename(root, "source", NULL);
    g_autofree char *target_path = g_build_filename(root, "target", NULL);
    g_autofree char *sidecar_path = g_strconcat(target_path, ".uaem", NULL);
    g_autoptr(GFile) source = g_file_new_for_path(source_path);
    g_autoptr(GFile) target = g_file_new_for_path(target_path);
    ConflictState conflicts = {0};
    GError *error = NULL;

    g_assert_true(g_file_set_contents(source_path, "source data", -1, &error));
    g_assert_no_error(error);
    fail_main_copy_and_create_sidecar = TRUE;

    g_assert_cmpint(transfer_one_to_target(NULL,
                                           source,
                                           target,
                                           FALSE,
                                           FALSE,
                                           "Copy",
                                           &conflicts,
                                           NULL,
                                           &error),
                    ==,
                    TRANSFER_FAILED);
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_FAILED);
    g_clear_error(&error);
    g_assert_true(g_file_test(sidecar_path, G_FILE_TEST_EXISTS));
    assert_file_contents(sidecar_path, "concurrent metadata");

    g_assert_cmpint(g_remove(sidecar_path), ==, 0);
    g_assert_cmpint(g_remove(source_path), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

static void
test_restore_backup_ignores_cancelled_transfer(void)
{
    g_autofree char *root = make_test_dir();
    g_autofree char *backup_path = g_build_filename(root, "backup", NULL);
    g_autofree char *target_path = g_build_filename(root, "target", NULL);
    g_autoptr(GFile) backup = g_file_new_for_path(backup_path);
    g_autoptr(GFile) target = g_file_new_for_path(target_path);
    g_autoptr(GCancellable) cancellable = g_cancellable_new();
    TransferProgress progress = {0};
    GError *error = NULL;

    g_assert_true(g_file_set_contents(backup_path, "recovered", -1, &error));
    g_assert_no_error(error);
    g_assert_true(g_file_set_contents(target_path, "partial", -1, &error));
    g_assert_no_error(error);

    progress.cancellable = cancellable;
    g_cancellable_cancel(cancellable);
    active_progress = &progress;

    g_assert_true(restore_backup_now(backup, target, &error));
    g_assert_no_error(error);
    g_assert_true(active_progress == &progress);
    assert_file_contents(target_path, "recovered");
    g_assert_false(g_file_query_exists(backup, NULL));

    active_progress = NULL;
    g_assert_cmpint(g_remove(target_path), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

static void
test_preserved_undo_backup_survives_action_free(void)
{
    g_autofree char *root = make_test_dir();
    g_autofree char *backup_path = g_build_filename(root, "undo-backup", NULL);
    UndoAction *action = g_new0(UndoAction, 1);
    GError *error = NULL;

    g_assert_true(g_file_set_contents(backup_path, "original", -1, &error));
    g_assert_no_error(error);
    action->type = UNDO_RESTORE_BACKUP;
    action->path = g_strdup("target");
    action->other_path = g_strdup(backup_path);
    action->preserve_backup = TRUE;

    undo_action_free(action);

    g_assert_true(g_file_test(backup_path, G_FILE_TEST_EXISTS));
    g_assert_cmpint(g_remove(backup_path), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
}

int
main(void)
{
    test_regular_file_inside_target_and_alias();
    test_restore_backup_ignores_cancelled_transfer();
    test_preserved_undo_backup_survives_action_free();
    test_failed_main_copy_keeps_concurrent_sidecar();
    g_print("PASS operations regression cases\n");
    return 0;
}
