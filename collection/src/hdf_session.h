#ifndef WHDGET_HDF_SESSION_H
#define WHDGET_HDF_SESSION_H
#include <gio/gio.h>
#include <stdint.h>
typedef struct {
    char *image,*mount,*partition;
    GSubprocess *process;
    GDataInputStream *output;
    int fd;
    uint64_t mount_id,dev,ino;
} HdfSession;
/* The helper owns the mount and filesystem lock until EOF on its stdin.
 * Directory descriptor pins the actual FUSE mount for all publications. */
HdfSession *hdf_session_open(const char *,const char *,const char *,gboolean,unsigned,GCancellable *,GError **);
gboolean hdf_session_check(const HdfSession *);
gboolean hdf_session_close(HdfSession *,GError **);
void hdf_session_free(HdfSession *);
#endif
