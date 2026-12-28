#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#define FUSE_USE_VERSION 35

#include <fuse3/fuse.h>

#include "pfs3.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

struct dopen_pfs3fs {
    struct pfs3_image image;
    struct pfs3_volume volume;
    struct pfs3_open_options options;
    char image_path[PATH_MAX];
    char backup_path[PATH_MAX];
    bool read_only;
    int lock_fd;
    uid_t uid;
    gid_t gid;
    pthread_mutex_t mutex;
};

struct open_file {
    char path[PFS3_MAX_PATH];
    uint8_t *data;
    size_t size;
    size_t capacity;
    bool dirty;
};

static struct dopen_pfs3fs *fs_state(void)
{
    return fuse_get_context()->private_data;
}

static int pfs_error(const struct pfs3_error *error)
{
    const char *message = error != NULL ? error->message : "";
    if (strstr(message, "not found") || strstr(message, "was not found")) return -ENOENT;
    if (strstr(message, "already exists")) return -EEXIST;
    if (strstr(message, "not empty")) return -ENOTEMPTY;
    if (strstr(message, "not a directory")) return -ENOTDIR;
    if (strstr(message, "is a directory")) return -EISDIR;
    if (strstr(message, "no free") || strstr(message, "full") ||
        strstr(message, "allocation") || strstr(message, "not enough allocatable") ||
        strstr(message, "always-free reserve")) return -ENOSPC;
    if (strstr(message, "too long")) return -ENAMETOOLONG;
    if (strstr(message, "read-only") || strstr(message, "writable")) return -EROFS;
    if (strstr(message, "out of memory")) return -ENOMEM;
    return -EIO;
}

static mode_t entry_mode(const struct pfs3_dir_entry *entry, bool root)
{
    mode_t mode = (root || pfs3_type_is_directory(entry->type)) ? S_IFDIR : S_IFREG;
    uint8_t protection = entry->protection;
    if ((protection & 0x08u) == 0u) mode |= 0444;
    if ((protection & 0x04u) == 0u && (protection & 0x01u) == 0u) mode |= 0222;
    if (root || pfs3_type_is_directory(entry->type) || (protection & 0x02u) == 0u)
        mode |= 0111;
    return mode;
}

static time_t amiga_time(const struct pfs3_dir_entry *entry)
{
    /* AmigaDOS epoch: 1978-01-01. Ticks are 1/50 second. */
    const int64_t unix_to_amiga = 252460800LL;
    int64_t value = unix_to_amiga + (int64_t)entry->creation_day * 86400LL +
                    (int64_t)entry->creation_minute * 60LL +
                    (int64_t)entry->creation_tick / 50LL;
    return (time_t)value;
}

static int lookup_locked(struct dopen_pfs3fs *fs, const char *path,
                         struct pfs3_dir_entry *entry, bool *is_root)
{
    struct pfs3_error error = {{0}};
    if (!pfs3_lookup_path(&fs->volume, path, entry, is_root, &error))
        return pfs_error(&error);
    return 0;
}

static int fs_getattr(const char *path, struct stat *st, struct fuse_file_info *fi)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct pfs3_dir_entry entry;
    bool root = false;
    int rc;
    (void)fi;
    memset(st, 0, sizeof(*st));
    pthread_mutex_lock(&fs->mutex);
    rc = lookup_locked(fs, path, &entry, &root);
    if (rc == 0) {
        st->st_mode = entry_mode(&entry, root);
        if (fs->read_only) st->st_mode &= ~(mode_t)0222;
        st->st_nlink = root || pfs3_type_is_directory(entry.type) ? 2 : 1;
        st->st_size = (off_t)entry.size;
        st->st_blksize = (blksize_t)fs->volume.fs_block_size;
        st->st_blocks = (blkcnt_t)((entry.size + 511u) / 512u);
        st->st_uid = fs->uid;
        st->st_gid = fs->gid;
        st->st_mtime = st->st_ctime = st->st_atime = root ? time(NULL) : amiga_time(&entry);
    }
    pthread_mutex_unlock(&fs->mutex);
    return rc;
}

struct readdir_context {
    void *buffer;
    fuse_fill_dir_t filler;
};

static int add_directory_entry(const struct pfs3_dir_entry *entry, void *userdata)
{
    struct readdir_context *ctx = userdata;
    struct stat st;
    memset(&st, 0, sizeof(st));
    st.st_mode = entry_mode(entry, false);
    st.st_size = (off_t)entry->size;
    return ctx->filler(ctx->buffer, entry->name, &st, 0, 0) != 0 ? 1 : 0;
}

static int fs_readdir(const char *path, void *buffer, fuse_fill_dir_t filler,
                      off_t offset, struct fuse_file_info *fi,
                      enum fuse_readdir_flags flags)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct pfs3_dir_entry entry;
    struct pfs3_error error = {{0}};
    struct readdir_context context = { buffer, filler };
    bool root = false;
    int rc;
    (void)offset; (void)fi; (void)flags;
    pthread_mutex_lock(&fs->mutex);
    rc = lookup_locked(fs, path, &entry, &root);
    if (rc == 0 && !root && !pfs3_type_is_directory(entry.type)) rc = -ENOTDIR;
    if (rc == 0) {
        filler(buffer, ".", NULL, 0, 0);
        filler(buffer, "..", NULL, 0, 0);
        if (!pfs3_list_directory(&fs->volume,
                                 root ? PFS3_ANODE_ROOTDIR : entry.anode,
                                 add_directory_entry, &context, &error))
            rc = pfs_error(&error);
    }
    pthread_mutex_unlock(&fs->mutex);
    return rc;
}

static int load_open_file_locked(struct dopen_pfs3fs *fs, const char *path,
                                 struct open_file **result)
{
    struct open_file *handle = calloc(1, sizeof(*handle));
    struct pfs3_error error = {{0}};
    if (handle == NULL) return -ENOMEM;
    if (snprintf(handle->path, sizeof(handle->path), "%s", path) >= (int)sizeof(handle->path)) {
        free(handle);
        return -ENAMETOOLONG;
    }
    if (!pfs3_read_file(&fs->volume, path, &handle->data, &handle->size, &error)) {
        free(handle);
        return pfs_error(&error);
    }
    handle->capacity = handle->size;
    *result = handle;
    return 0;
}

static int fs_open(const char *path, struct fuse_file_info *fi)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct pfs3_dir_entry entry;
    struct open_file *handle = NULL;
    bool root = false;
    int rc;
    pthread_mutex_lock(&fs->mutex);
    rc = lookup_locked(fs, path, &entry, &root);
    if (rc == 0 && (root || !pfs3_type_is_file(entry.type))) rc = -EISDIR;
    if (rc == 0 && fs->read_only && (fi->flags & O_ACCMODE) != O_RDONLY) rc = -EROFS;
    if (rc == 0) rc = load_open_file_locked(fs, path, &handle);
    if (rc == 0 && (fi->flags & O_TRUNC) != 0 && (fi->flags & O_ACCMODE) != O_RDONLY) {
        handle->size = 0;
        handle->dirty = true;
    }
    pthread_mutex_unlock(&fs->mutex);
    if (rc == 0) fi->fh = (uint64_t)(uintptr_t)handle;
    return rc;
}

static int fs_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct open_file *handle;
    struct pfs3_error error = {{0}};
    int rc = 0;
    (void)mode;
    if (fs->read_only) return -EROFS;
    handle = calloc(1, sizeof(*handle));
    if (handle == NULL) return -ENOMEM;
    if (snprintf(handle->path, sizeof(handle->path), "%s", path) >= (int)sizeof(handle->path)) {
        free(handle);
        return -ENAMETOOLONG;
    }
    pthread_mutex_lock(&fs->mutex);
    if (!pfs3_write_file(&fs->volume, path, NULL, 0, false, &error) ||
        !pfs3_sync(&fs->volume, &error)) rc = pfs_error(&error);
    pthread_mutex_unlock(&fs->mutex);
    if (rc != 0) { free(handle); return rc; }
    fi->fh = (uint64_t)(uintptr_t)handle;
    return 0;
}

static int fs_read(const char *path, char *buffer, size_t size, off_t offset,
                   struct fuse_file_info *fi)
{
    struct open_file *handle = (struct open_file *)(uintptr_t)fi->fh;
    (void)path;
    if (handle == NULL || offset < 0) return -EBADF;
    if ((uint64_t)offset >= handle->size) return 0;
    if (size > handle->size - (size_t)offset) size = handle->size - (size_t)offset;
    if (size > (size_t)INT_MAX) size = (size_t)INT_MAX;
    memcpy(buffer, handle->data + offset, size);
    return (int)size;
}

static int reserve_buffer(struct open_file *handle, size_t wanted)
{
    size_t capacity;
    uint8_t *next;
    if (wanted <= handle->capacity) return 0;
    capacity = handle->capacity ? handle->capacity : 4096u;
    while (capacity < wanted) {
        if (capacity > SIZE_MAX / 2u) { capacity = wanted; break; }
        capacity *= 2u;
    }
    next = realloc(handle->data, capacity);
    if (next == NULL) return -ENOMEM;
    handle->data = next;
    handle->capacity = capacity;
    return 0;
}

static int fs_write(const char *path, const char *buffer, size_t size, off_t offset,
                    struct fuse_file_info *fi)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct open_file *handle = (struct open_file *)(uintptr_t)fi->fh;
    size_t end;
    int rc;
    (void)path;
    if (fs->read_only) return -EROFS;
    if (handle == NULL || offset < 0) return -EBADF;
    if (size > (size_t)INT_MAX ||
        (uint64_t)offset > UINT32_MAX ||
        size > (size_t)(UINT32_MAX - (uint64_t)offset))
        return -EFBIG;
    end = (size_t)offset + size;
    rc = reserve_buffer(handle, end);
    if (rc != 0) return rc;
    if ((size_t)offset > handle->size)
        memset(handle->data + handle->size, 0, (size_t)offset - handle->size);
    memcpy(handle->data + offset, buffer, size);
    if (end > handle->size) handle->size = end;
    handle->dirty = true;
    return (int)size;
}

static int commit_handle(struct dopen_pfs3fs *fs, struct open_file *handle)
{
    struct pfs3_error error = {{0}};
    int rc = 0;
    if (handle == NULL || !handle->dirty) return 0;
    pthread_mutex_lock(&fs->mutex);
    if (!pfs3_write_file(&fs->volume, handle->path, handle->data,
                         handle->size, true, &error) ||
        !pfs3_sync(&fs->volume, &error)) rc = pfs_error(&error);
    pthread_mutex_unlock(&fs->mutex);
    if (rc == 0) handle->dirty = false;
    return rc;
}

static int fs_flush(const char *path, struct fuse_file_info *fi)
{
    (void)path;
    return commit_handle(fs_state(), (struct open_file *)(uintptr_t)fi->fh);
}

static int fs_fsync(const char *path, int datasync, struct fuse_file_info *fi)
{
    (void)path; (void)datasync;
    return commit_handle(fs_state(), (struct open_file *)(uintptr_t)fi->fh);
}

static int fs_release(const char *path, struct fuse_file_info *fi)
{
    struct open_file *handle = (struct open_file *)(uintptr_t)fi->fh;
    int rc = commit_handle(fs_state(), handle);
    (void)path;
    if (handle != NULL) { free(handle->data); free(handle); }
    fi->fh = 0;
    return rc;
}

static int fs_truncate(const char *path, off_t size, struct fuse_file_info *fi)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct open_file *handle = fi != NULL ? (struct open_file *)(uintptr_t)fi->fh : NULL;
    struct pfs3_error error = {{0}};
    int rc = 0;
    if (fs->read_only) return -EROFS;
    if (size < 0 || (uint64_t)size > UINT32_MAX) return -EFBIG;
    if (handle != NULL) {
        rc = reserve_buffer(handle, (size_t)size);
        if (rc != 0) return rc;
        if ((size_t)size > handle->size)
            memset(handle->data + handle->size, 0, (size_t)size - handle->size);
        handle->size = (size_t)size;
        handle->dirty = true;
        return 0;
    }
    pthread_mutex_lock(&fs->mutex);
    if (!pfs3_truncate_file(&fs->volume, path, (uint64_t)size, &error) ||
        !pfs3_sync(&fs->volume, &error)) rc = pfs_error(&error);
    pthread_mutex_unlock(&fs->mutex);
    return rc;
}

static int simple_mutation(bool (*operation)(struct pfs3_volume *, const char *,
                                              struct pfs3_error *),
                           const char *path)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct pfs3_error error = {{0}};
    int rc = 0;
    if (fs->read_only) return -EROFS;
    pthread_mutex_lock(&fs->mutex);
    if (!operation(&fs->volume, path, &error) || !pfs3_sync(&fs->volume, &error))
        rc = pfs_error(&error);
    pthread_mutex_unlock(&fs->mutex);
    return rc;
}

static int fs_mkdir(const char *path, mode_t mode)
{
    (void)mode;
    return simple_mutation(pfs3_make_directory, path);
}

static int remove_path(const char *path, bool directory)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct pfs3_error error = {{0}};
    struct pfs3_dir_entry entry;
    bool root = false;
    int rc;
    if (fs->read_only) return -EROFS;
    pthread_mutex_lock(&fs->mutex);
    rc = lookup_locked(fs, path, &entry, &root);
    if (rc == 0 && root) rc = -EBUSY;
    if (rc == 0 && directory != pfs3_type_is_directory(entry.type))
        rc = directory ? -ENOTDIR : -EISDIR;
    if (rc == 0 && (!pfs3_remove_object(&fs->volume, path, false, &error) ||
                    !pfs3_sync(&fs->volume, &error))) rc = pfs_error(&error);
    pthread_mutex_unlock(&fs->mutex);
    return rc;
}

static int fs_unlink(const char *path) { return remove_path(path, false); }
static int fs_rmdir(const char *path) { return remove_path(path, true); }

static int fs_rename(const char *from, const char *to, unsigned int flags)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct pfs3_error error = {{0}};
    int rc = 0;
    if (fs->read_only) return -EROFS;
    if (flags != 0u) return -EINVAL;
    pthread_mutex_lock(&fs->mutex);
    if (!pfs3_rename_object(&fs->volume, from, to, &error) ||
        !pfs3_sync(&fs->volume, &error)) rc = pfs_error(&error);
    pthread_mutex_unlock(&fs->mutex);
    return rc;
}

static int fs_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct pfs3_dir_entry entry;
    struct pfs3_error error = {{0}};
    bool root = false;
    uint8_t protection;
    int rc;
    (void)fi;
    if (fs->read_only) return -EROFS;
    pthread_mutex_lock(&fs->mutex);
    rc = lookup_locked(fs, path, &entry, &root);
    if (rc == 0 && root) rc = -EPERM;
    if (rc == 0) {
        protection = entry.protection;
        if (mode & 0444) protection &= (uint8_t)~0x08u; else protection |= 0x08u;
        if (mode & 0222) protection &= (uint8_t)~0x05u; else protection |= 0x05u;
        if (mode & 0111) protection &= (uint8_t)~0x02u; else protection |= 0x02u;
        if (!pfs3_set_protection(&fs->volume, path, protection, &error) ||
            !pfs3_sync(&fs->volume, &error)) rc = pfs_error(&error);
    }
    pthread_mutex_unlock(&fs->mutex);
    return rc;
}

static int fs_access(const char *path, int mask)
{
    struct stat st;
    int rc = fs_getattr(path, &st, NULL);
    if (rc != 0) return rc;
    if ((mask & W_OK) && fs_state()->read_only) return -EROFS;
    return 0;
}

static int fs_statfs(const char *path, struct statvfs *st)
{
    struct dopen_pfs3fs *fs = fs_state();
    (void)path;
    memset(st, 0, sizeof(*st));
    pthread_mutex_lock(&fs->mutex);
    st->f_bsize = st->f_frsize = fs->volume.fs_block_size;
    st->f_blocks = fs->volume.root.disksize_blocks;
    st->f_bfree = fs->volume.root.blocks_free;
    st->f_bavail = fs->volume.root.blocks_free > fs->volume.root.always_free
        ? fs->volume.root.blocks_free - fs->volume.root.always_free : 0;
    st->f_namemax = PFS3_MAX_NAME;
    st->f_flag = fs->read_only ? ST_RDONLY : 0;
    pthread_mutex_unlock(&fs->mutex);
    return 0;
}

static int fs_getxattr(const char *path, const char *name, char *value, size_t size)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct pfs3_dir_entry entry;
    bool root = false;
    const void *source;
    size_t length;
    uint8_t protection;
    int rc;
    pthread_mutex_lock(&fs->mutex);
    rc = lookup_locked(fs, path, &entry, &root);
    if (rc == 0 && strcmp(name, "user.amiga.comment") == 0) {
        source = entry.comment; length = strlen(entry.comment);
    } else if (rc == 0 && strcmp(name, "user.amiga.protection") == 0) {
        protection = entry.protection; source = &protection; length = 1;
    } else if (rc == 0) {
        rc = -ENODATA; source = NULL; length = 0;
    } else { source = NULL; length = 0; }
    if (rc == 0 && value != NULL) {
        if (size < length) rc = -ERANGE; else memcpy(value, source, length);
    }
    pthread_mutex_unlock(&fs->mutex);
    return rc != 0 ? rc : (int)length;
}

static int fs_listxattr(const char *path, char *list, size_t size)
{
    static const char names[] = "user.amiga.comment\0user.amiga.protection";
    struct stat st;
    int rc = fs_getattr(path, &st, NULL);
    if (rc != 0) return rc;
    if (list == NULL) return (int)sizeof(names);
    if (size < sizeof(names)) return -ERANGE;
    memcpy(list, names, sizeof(names));
    return (int)sizeof(names);
}

static int fs_setxattr(const char *path, const char *name, const char *value,
                       size_t size, int flags)
{
    struct dopen_pfs3fs *fs = fs_state();
    struct pfs3_error error = {{0}};
    char comment[256];
    bool ok = false;
    int rc = 0;
    (void)flags;
    if (fs->read_only) return -EROFS;
    pthread_mutex_lock(&fs->mutex);
    if (strcmp(name, "user.amiga.comment") == 0) {
        if (size > 255u) rc = -E2BIG;
        else {
            memcpy(comment, value, size); comment[size] = '\0';
            ok = pfs3_set_comment(&fs->volume, path, comment, &error);
        }
    } else if (strcmp(name, "user.amiga.protection") == 0) {
        if (size != 1u) rc = -EINVAL;
        else ok = pfs3_set_protection(&fs->volume, path, (uint8_t)value[0], &error);
    } else rc = -EOPNOTSUPP;
    if (rc == 0 && (!ok || !pfs3_sync(&fs->volume, &error))) rc = pfs_error(&error);
    pthread_mutex_unlock(&fs->mutex);
    return rc;
}

static void fs_destroy(void *private_data)
{
    struct dopen_pfs3fs *fs = private_data;
    struct pfs3_error error = {{0}};
    pthread_mutex_lock(&fs->mutex);
    if (!fs->read_only) (void)pfs3_sync(&fs->volume, &error);
    pfs3_image_close(&fs->image);
    pthread_mutex_unlock(&fs->mutex);
    if (fs->lock_fd >= 0) { flock(fs->lock_fd, LOCK_UN); close(fs->lock_fd); }
    pthread_mutex_destroy(&fs->mutex);
}

static const struct fuse_operations operations = {
    .getattr = fs_getattr, .readdir = fs_readdir, .open = fs_open,
    .create = fs_create, .read = fs_read, .write = fs_write,
    .flush = fs_flush, .fsync = fs_fsync, .release = fs_release,
    .truncate = fs_truncate, .mkdir = fs_mkdir, .unlink = fs_unlink,
    .rmdir = fs_rmdir, .rename = fs_rename, .chmod = fs_chmod,
    .access = fs_access, .statfs = fs_statfs,
    .getxattr = fs_getxattr, .listxattr = fs_listxattr, .setxattr = fs_setxattr,
    .destroy = fs_destroy,
};

#define BACKUP_IO_CHUNK (256u * 1024u)

static ssize_t read_retry(int fd, void *buffer, size_t size)
{
    ssize_t result;
    do {
        result = read(fd, buffer, size);
    } while (result < 0 && errno == EINTR);
    return result;
}

static bool copy_all(int source, int destination)
{
    unsigned char *buffer = malloc(BACKUP_IO_CHUNK);
    bool ok = false;
    int saved;

    if (buffer == NULL) {
        errno = ENOMEM;
        return false;
    }
    for (;;) {
        ssize_t got = read_retry(source, buffer, BACKUP_IO_CHUNK);
        ssize_t written = 0;
        if (got < 0) break;
        if (got == 0) { ok = true; break; }
        while (written < got) {
            ssize_t rc = write(destination, buffer + written,
                               (size_t)(got - written));
            if (rc < 0 && errno == EINTR) continue;
            if (rc <= 0) goto done;
            written += rc;
        }
    }
done:
    saved = errno;
    free(buffer);
    errno = saved;
    return ok;
}

static bool files_equal(int a, int b)
{
    unsigned char *buffers = malloc(BACKUP_IO_CHUNK * 2u);
    unsigned char *aa;
    unsigned char *bb;
    bool equal = false;
    int saved;

    if (buffers == NULL) {
        errno = ENOMEM;
        return false;
    }
    aa = buffers;
    bb = buffers + BACKUP_IO_CHUNK;
    if (lseek(a, 0, SEEK_SET) < 0 || lseek(b, 0, SEEK_SET) < 0) goto done;
    for (;;) {
        ssize_t na = read_retry(a, aa, BACKUP_IO_CHUNK);
        ssize_t nb;
        if (na < 0) break;
        nb = read_retry(b, bb, BACKUP_IO_CHUNK);
        if (nb < 0 || na != nb) break;
        if (na == 0) { equal = true; break; }
        if (memcmp(aa, bb, (size_t)na) != 0) break;
    }
done:
    saved = errno;
    free(buffers);
    errno = saved;
    return equal;
}

static bool make_verified_backup(struct dopen_pfs3fs *fs, const char *directory,
                                 char *message, size_t message_size)
{
    const char *leaf = strrchr(fs->image_path, '/');
    char stamp[48];
    struct tm now_tm;
    time_t now = time(NULL);
    struct timespec precise;
    char temporary_path[PATH_MAX];
    int source = -1, destination = -1, directory_fd = -1;
    bool ok = false;
    bool published = false;
    leaf = leaf != NULL ? leaf + 1 : fs->image_path;
    localtime_r(&now, &now_tm);
    clock_gettime(CLOCK_REALTIME, &precise);
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &now_tm);
    if (snprintf(fs->backup_path, sizeof(fs->backup_path), "%s/%s.%s.%ld.bak",
                 directory, leaf, stamp,
                 (long)(precise.tv_nsec ^ (long)getpid())) >= (int)sizeof(fs->backup_path)) {
        snprintf(message, message_size, "backup path is too long"); return false;
    }
    if (snprintf(temporary_path, sizeof(temporary_path), "%s.partial",
                 fs->backup_path) >= (int)sizeof(temporary_path)) {
        snprintf(message, message_size, "temporary backup path is too long"); return false;
    }
    source = open(fs->image_path, O_RDONLY | O_CLOEXEC);
    destination = open(temporary_path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (source < 0 || destination < 0) goto done;
    if (!copy_all(source, destination) || fsync(destination) != 0 ||
        !files_equal(source, destination)) goto done;
    if (rename(temporary_path, fs->backup_path) != 0) goto done;
    published = true;
    directory_fd = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory_fd < 0 || fsync(directory_fd) != 0) goto done;
    ok = true;
done:
    if (directory_fd >= 0) close(directory_fd);
    if (destination >= 0) close(destination);
    if (source >= 0) close(source);
    if (!ok) {
        int saved = errno;
        unlink(temporary_path);
        if (published) unlink(fs->backup_path);
        snprintf(message, message_size, "verified backup failed: %s", strerror(saved));
    }
    return ok;
}

static int probe_image(const char *path)
{
    struct pfs3_image image = {0};
    struct pfs3_partition partitions[PFS3_MAX_PARTITIONS];
    struct pfs3_error error = {{0}};
    struct pfs3_volume volume;
    struct pfs3_open_options options = {0};
    int count;
    if (!pfs3_image_open(&image, path, &error)) {
        fprintf(stderr, "error: %s\n", error.message); return 1;
    }
    count = pfs3_scan_partitions(&image, partitions, PFS3_MAX_PARTITIONS, &error);
    if (count > 0) {
        int supported = 0;
        for (int i = 0; i < count; i++) {
            char type[16];
            struct pfs3_open_options partition_options = {0};
            struct pfs3_volume partition_volume;
            memset(&error, 0, sizeof(error));
            partition_options.partition_set = true;
            partition_options.partition_index = partitions[i].index;
            /* Real RDBs commonly advertise PDS\0 in the partition table even
             * though the mounted root is PFS\1/PFS\2. Probe the volume rather
             * than trusting the outer DosType label. */
            if (!pfs3_volume_open(&partition_volume, &image,
                                  &partition_options, &error)) continue;
            pfs3_format_dostype(partition_volume.root.disk_type, type);
            printf("%u\t%s\t%s\t%" PRIu64 "\n", partitions[i].index,
                   partitions[i].name, type, partitions[i].size_bytes);
            supported++;
        }
        pfs3_image_close(&image);
        if (supported > 0) return 0;
        fprintf(stderr, "error: no supported PFS3 partition was found\n");
        return 1;
    }
    memset(&error, 0, sizeof(error));
    if (pfs3_volume_open(&volume, &image, &options, &error)) {
        char type[16];
        pfs3_format_dostype(volume.root.disk_type, type);
        printf("raw\t%s\t%s\t%" PRIu64 "\n", volume.root.volume_name,
               type, image.size_bytes);
        pfs3_image_close(&image); return 0;
    }
    fprintf(stderr, "error: no supported PFS3 volume: %s\n", error.message);
    pfs3_image_close(&image);
    return 1;
}

static void usage(const char *program)
{
    fprintf(stderr,
        "DOpen PFS3 mount helper 1.0.1 (libPFS3 0.14.0)\n"
        "Usage:\n"
        "  %s --probe IMAGE\n"
        "  %s --image IMAGE --mountpoint DIR [--read-only] [--partition N]\n"
        "     [--backup-dir DIR | --no-backup]\n", program, program);
}

int main(int argc, char **argv)
{
    struct dopen_pfs3fs fs;
    struct pfs3_error error = {{0}};
    char *image = NULL, *mountpoint = NULL, *backup_dir = NULL;
    bool probe = false, skip_backup = false;
    char message[512] = {0};
    char foreground_option[] = "-f";
    char single_thread_option[] = "-s";
    char option_marker[] = "-o";
    char read_only_options[] =
        "ro,auto_unmount,default_permissions,fsname=DOpen-PFS3";
    char writable_options[] =
        "rw,auto_unmount,default_permissions,fsname=DOpen-PFS3";
    int partition = -1;
    int fuse_argc;
    char *fuse_argv[9];
    memset(&fs, 0, sizeof(fs));
    fs.lock_fd = -1; fs.uid = getuid(); fs.gid = getgid();
    pthread_mutex_init(&fs.mutex, NULL);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--probe") == 0 && i + 1 < argc) { probe = true; image = argv[++i]; }
        else if (strcmp(argv[i], "--image") == 0 && i + 1 < argc) image = argv[++i];
        else if (strcmp(argv[i], "--mountpoint") == 0 && i + 1 < argc) mountpoint = argv[++i];
        else if (strcmp(argv[i], "--backup-dir") == 0 && i + 1 < argc) backup_dir = argv[++i];
        else if (strcmp(argv[i], "--no-backup") == 0) skip_backup = true;
        else if (strcmp(argv[i], "--partition") == 0 && i + 1 < argc) partition = atoi(argv[++i]);
        else if (strcmp(argv[i], "--read-only") == 0) fs.read_only = true;
        else { usage(argv[0]); return 2; }
    }
    if (probe && image != NULL) return probe_image(image);
    if (image == NULL || mountpoint == NULL) { usage(argv[0]); return 2; }
    if (skip_backup && backup_dir != NULL) {
        fprintf(stderr, "error: choose either --backup-dir or --no-backup\n"); return 2;
    }
    if (fs.read_only && skip_backup) {
        fprintf(stderr, "error: --no-backup applies only to writable mounts\n"); return 2;
    }
    if (snprintf(fs.image_path, sizeof(fs.image_path), "%s", image) >= (int)sizeof(fs.image_path)) {
        fprintf(stderr, "error: image path is too long\n"); return 1;
    }
    fs.lock_fd = open(image, fs.read_only ? O_RDONLY | O_CLOEXEC : O_RDWR | O_CLOEXEC);
    if (fs.lock_fd < 0 || flock(fs.lock_fd, (fs.read_only ? LOCK_SH : LOCK_EX) | LOCK_NB) != 0) {
        fprintf(stderr, "error: image is already mounted or in use\n"); return 1;
    }
    if (!fs.read_only) {
        if (!skip_backup &&
            (backup_dir == NULL || !make_verified_backup(&fs, backup_dir, message, sizeof(message)))) {
            fprintf(stderr, "error: %s\n", backup_dir == NULL ?
                    "writable mount requires --backup-dir" : message); return 1;
        }
        if (!pfs3_image_open_rw(&fs.image, image, &error)) {
            fprintf(stderr, "error: %s\n", error.message); return 1;
        }
    } else if (!pfs3_image_open(&fs.image, image, &error)) {
        fprintf(stderr, "error: %s\n", error.message); return 1;
    }
    if (partition >= 0) {
        fs.options.partition_set = true;
        fs.options.partition_index = (unsigned)partition;
    }
    if (!pfs3_volume_open(&fs.volume, &fs.image, &fs.options, &error)) {
        fprintf(stderr, "error: %s\n", error.message);
        pfs3_image_close(&fs.image); return 1;
    }
    fuse_argc = 0;
    fuse_argv[fuse_argc++] = argv[0];
    fuse_argv[fuse_argc++] = foreground_option;
    fuse_argv[fuse_argc++] = single_thread_option;
    fuse_argv[fuse_argc++] = option_marker;
    fuse_argv[fuse_argc++] = fs.read_only
        ? read_only_options : writable_options;
    fuse_argv[fuse_argc++] = mountpoint;
    fuse_argv[fuse_argc] = NULL;
    fprintf(stdout, "DOpen PFS3 %s mount: %s (%s)%s%s\n",
            fs.read_only ? "read-only" : "writable", image,
            fs.volume.root.volume_name,
            fs.read_only ? "" : (skip_backup ? "\nBackup: skipped for disposable test copy" : "\nVerified backup: "),
            fs.read_only || skip_backup ? "" : fs.backup_path);
    fflush(stdout);
    return fuse_main(fuse_argc, fuse_argv, &operations, &fs);
}
