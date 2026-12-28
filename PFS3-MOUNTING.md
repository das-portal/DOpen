# PFS3 HDF mounting in Directory Open 1.0.1

Directory Open 1.0.1 includes `dopen-pfs3fs`, a FUSE3 filesystem built from
the qualified libPFS3 0.14.0 reader/writer.

## Normal use

- Double-click a `.hdf`, `.pfs` or `.pfs3` file to browse it read-only in the
  active lister.
- Right-click the image to browse it in the opposite lister.
- Select the image and press **Image Actions** to choose a partition, target
  lister and read-only or writable access.
- Use the eject icon beside the temporary drive before opening the HDF in
  Amiberry, WinUAE or another program.
- If eject reports that the HDF is still in use, close the program or files
  using it and choose eject again.  DOpen deliberately leaves the drive and
  helper in place rather than force-killing a live writable mount.

RDB images with several PFS3 partitions show a partition picker. Raw PFS3
partition images are detected automatically.

## Writable safety policy

Before every writable mount, DOpen:

1. acquires an exclusive cooperative lock on the HDF;
2. copies the complete image to the user's DOpen backup directory;
3. flushes the backup to storage;
4. compares the backup byte-for-byte with the source;
5. starts the writable FUSE mount only after every check passes.

The backup copier uses bounded heap buffers. It does not depend on the desktop
session providing a multi-megabyte process stack.

Backups are retained in:

```text
~/.local/share/dopen/hdf-backups/
```

Filling a PFS3 volume to its allocation limit is supported. New or growing
writes return a normal disk-full error; existing data remains available,
deletion still works and released blocks can be reused.

Read-only PFS3 mounts are shown as read-only locations to DOpen itself.  Its
file-operation controls therefore refuse a write before asking FUSE to do it.

The lock prevents another cooperating DOpen/libPFS3 process from writing the
same HDF. Amiberry and WinUAE do not honour this Linux lock, so never attach an
HDF to an emulator while its temporary DOpen drive is present.

## Supported scope

- PFS\1 and PFS\2/PFS\3-family volumes supported by libPFS3 0.14.0.
- Raw partition images and RDB-partitioned HDFs.
- Read, create, overwrite, append, truncate, rename, move, delete and mkdir.
- Amiga comments and protection bits through `user.amiga.comment` and
  `user.amiga.protection` extended attributes.
- Linux mode changes mapped to Amiga R/W/E/D protection flags.

This release does not mount ADF, FFS/OFS, FAT or ext filesystems. `.img` is not
claimed automatically because that extension is ambiguous.

## Command-line diagnostics

```bash
dopen-pfs3fs --probe Work.hdf
mkdir -p /tmp/work-hdf
dopen-pfs3fs --image Work.hdf --mountpoint /tmp/work-hdf --read-only
```

Writable command-line mounts must also provide an existing backup directory:

```bash
mkdir -p "$HOME/.local/share/dopen/hdf-backups"
dopen-pfs3fs --image Work.hdf --mountpoint /tmp/work-hdf \
  --backup-dir "$HOME/.local/share/dopen/hdf-backups"
```

Unmount with `fusermount3 -u /tmp/work-hdf`.
### Writable testing on disposable copies

Image Actions includes **Test copy — skip backup (disposable HDFs only)**.
Select it only when the HDF itself is already a throwaway test copy. This skips
the otherwise mandatory full copy, sync and byte-for-byte verification, making
iterative writable-mount testing start immediately. Normal writable mounting
continues to create a verified backup by default.
