#ifndef WHDGET_CORE_H
#define WHDGET_CORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
    char *name, *local_path, *remote_folder;
    uint64_t size;
    uint32_t crc, observed_crc;
    unsigned matches, category;
    int status;
    bool has_observed_crc,dat_changed;
    /* Fingerprint of the file when its CRC was calculated. */
    uint64_t file_dev,file_ino,file_size,mtime_sec,mtime_ns,ctime_sec,ctime_ns;
    bool fingerprint,dat_new;
} Record;
typedef struct { Record *records; size_t len, cap; char **unknown; size_t unknown_len, unknown_cap;
    char *scan_root;
    uint64_t root_dev,root_ino,scan_time;
    size_t reused,checked;
    unsigned loaded_mask,inferred_mask; uint64_t refreshed_at;
} Catalogue;
enum { MISSING, VALID, WRONG_SIZE, WRONG_CRC, UNREADABLE, DUPLICATE };
typedef struct {
    bool (*cancel)(void *data);
    void (*progress)(size_t count,void *data);
    void *data;
} CoreJob;
/* Zero-initialise Catalogue before use. Successful operations replace its
 * contents; failed or cancelled operations leave the original unchanged. */
int core_load(Catalogue *,const char *path,const CoreJob *);
int core_load_category(Catalogue *,const char *,unsigned,const CoreJob *);
int core_scan(Catalogue *,const char *root,const CoreJob *);
int core_scan_quick(Catalogue *,const char *root,const CoreJob *);
int core_snapshot_save(const Catalogue *,const char *path);
int core_snapshot_load(Catalogue *,const char *path,const char *root,const CoreJob *);
void core_forget_inventory(Catalogue *);
int core_clone(Catalogue *,const Catalogue *);
void core_clear(Catalogue *);
const char *core_error(void);
const char *core_status(int);
int core_verify_fd(int,const Record *,uint32_t *,const CoreJob *);
bool core_category(const char *);
int core_plan_path(const Record *,const char *category,bool alphabetical,char *,size_t);
#endif
