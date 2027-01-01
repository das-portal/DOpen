/* Actual production FUSE callbacks, either real libfuse API or upstream's
 * test shim. No kernel mount is claimed by this test. It runs on disposable
 * images; real mounted regression is separate. */
#define main dopen_fuse_main
#include "../src/pfs3fs.c"
#undef main
static struct fuse_context test_context;
struct fuse_context *fuse_get_context(void) { return &test_context; }
int fuse_main_real(int argc, char **argv, const struct fuse_operations *op,
                   size_t op_size, void *data) {
    (void)argc; (void)argv; (void)op; (void)op_size; (void)data; return 0;
}
#ifndef FUSE_MAJOR_VERSION
int fuse_main(int argc, char **argv, const struct fuse_operations *op, void *data) {
    (void)argc; (void)argv; (void)op; (void)data; return 0;
}
#endif
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#x); exit(1); } } while(0)
static void assert_timestamp(const char *path, struct fuse_file_info *fi, time_t sec, long ns) {
    struct stat st;
    CHECK(fs_getattr(path,&st,fi)==0);
    CHECK(st.st_mtim.tv_sec==sec);
    CHECK(st.st_mtim.tv_nsec==ns);
}
int main(int argc,char **argv) {
    CHECK(argc==2 || argc==3);
    struct fusepfs3 fs={0};
    struct pfs3_error err={{0}};
    struct fuse_file_info fi={.flags=O_RDWR};
    const unsigned partition=argc==3?(unsigned)strtoul(argv[2],NULL,10):0;
    fs.options.raw=partition==0;
    fs.options.partition_set=partition!=0;
    fs.options.partition_index=partition;
    CHECK(pthread_mutex_init(&fs.mutex,NULL)==0);
    fs.uid=getuid(); fs.gid=getgid(); test_context.private_data=&fs;
    CHECK(pfs3_image_open_rw(&fs.image,argv[1],&err));
    CHECK(pfs3_volume_open(&fs.volume,&fs.image,&fs.options,&err));
    CHECK(pfs3_write_file(&fs.volume,"/Stamp.txt","timestamp",9,false,&err));
    CHECK(pfs3_make_directory(&fs.volume,"/StampDir",&err));
    CHECK(pfs3_set_comment(&fs.volume,"/Stamp.txt","keep comment",&err));
    CHECK(pfs3_set_protection(&fs.volume,"/Stamp.txt",0x40,&err));
    CHECK(operations.utimens != NULL);
    struct timespec stamp[2]={{.tv_nsec=UTIME_OMIT},{.tv_sec=946684800,.tv_nsec=340000000}};
    CHECK(operations.utimens("/Stamp.txt",stamp,NULL)==0);
    assert_timestamp("/Stamp.txt",NULL,946684800,340000000);
    CHECK(operations.utimens("/StampDir",stamp,NULL)==0);
    assert_timestamp("/StampDir",NULL,946684800,340000000);
    CHECK(fs_open("/Stamp.txt",&fi)==0);
    stamp[1].tv_sec=252460800; stamp[1].tv_nsec=999999999;
    CHECK(operations.utimens(NULL,stamp,&fi)==0);
    assert_timestamp(NULL,&fi,252460800,980000000);
    CHECK(fs_rename("/Stamp.txt","/Renamed.txt",0)==0);
    stamp[1].tv_sec=1609459200; stamp[1].tv_nsec=220000000;
    CHECK(operations.utimens(NULL,stamp,&fi)==0);
    assert_timestamp("/Renamed.txt",NULL,1609459200,220000000);
    CHECK(fs_release(NULL,&fi)==0);
    stamp[1].tv_sec=252460799;
    CHECK(operations.utimens("/Renamed.txt",stamp,NULL)<0);
    stamp[1].tv_sec=252460800LL+65536LL*86400LL;
    CHECK(operations.utimens("/Renamed.txt",stamp,NULL)<0);
    stamp[1].tv_nsec=UTIME_OMIT;
    CHECK(operations.utimens("/Renamed.txt",stamp,NULL)==0);
    assert_timestamp("/Renamed.txt",NULL,1609459200,220000000);
    CHECK(operations.utimens("/unknown",stamp,NULL)==-ENOENT);
    CHECK(operations.utimens("/dir/foreign:Renamed.txt",stamp,NULL)==-EINVAL);
    stamp[1].tv_nsec=UTIME_NOW;
    fs.read_only=true;
    CHECK(operations.utimens("/Renamed.txt",stamp,NULL)==-EROFS);
    fs.read_only=false;
    CHECK(pfs3_sync(&fs.volume,&err));
    pfs3_image_close(&fs.image);
    CHECK(pfs3_image_open(&fs.image,argv[1],&err));
    CHECK(pfs3_volume_open(&fs.volume,&fs.image,&fs.options,&err));
    assert_timestamp("/Renamed.txt",NULL,1609459200,220000000);
    struct pfs3_dir_entry entry; bool root=false;
    CHECK(pfs3_lookup_path(&fs.volume,"/Renamed.txt",&entry,&root,&err));
    CHECK(!root && strcmp(entry.comment,"keep comment")==0 && entry.protection==0x40);
    uint8_t *data=NULL; size_t size=0;
    CHECK(pfs3_read_file(&fs.volume,"/Renamed.txt",&data,&size,&err));
    CHECK(size==9 && memcmp(data,"timestamp",9)==0);free(data);
    CHECK(pfs3_verify(&fs.volume,&err));pfs3_image_close(&fs.image);
    pthread_mutex_destroy(&fs.mutex);
    printf("PASS native DateStamp persistence and validation (partition %u)\n",partition);
    return 0;
}
