# DOpen 2.0 development integration

Files keeps the original DOpen dual-pane file operations. Disk Manager adds a
full-width view and uses AmiDisk's verified GTK4 image-creation wizard: raw
classic images or partitioned PFS1, PFS2, indexed PFS3 and indexed PFS3 with
large files. As in the upstream wizard, the profile is selected for the
whole image. It supports one to eight partitions, verified embedded handlers,
boot flags and first DH number, within the existing profile/size restrictions.

Disk inspection and validation are read-only. The selected partition opens
in Files via DOpen's own FUSE manager, with read-only and explicit write
options. The shared image locks and transaction journals are retained. A
mounted image may need ejecting before the independent inspector can read it.
No automatic full image backups are made. Close emulators and keep a
user-created verified backup before writable access.

## Resize audit

LibPFS3 at 60e9440c33468e4c705920af7bd20125000b5108 exposes creation, file
truncation, read/write, metadata, sync and verification APIs; no existing
HDF container resize, RDB repartition, volume shrink/grow, move or repair API
exists. AmiDisk's resize_row only edits the proposed new-image layout.
The current GUI makes this limitation explicit; it never calls truncate on
an existing image. A replacement image can be created and the files copied
using Files. This is not an in-place resize and does not guarantee identical
boot metadata. In-place resizing requires a separate, independently
qualified format/geometry/bitmap migration implementation.

## Collection component

The WHDGet integrated component source is published on this development
branch with the owner's explicit permission, under collection/. Its original
repository history and unrelated material remain separate. DOpen's host
loads the installed versioned GTK module from /usr/lib/dopen/whdget.so.
The combined build supplies the module, drive export script and copy helper
in the same package; all image tools
resolve to DOpen's pinned LibPFS3 build. WHDGet's own writable sessions close
before DOpen can quit. Eject a drive from Files before opening it as an HDF
destination in WHDGet. Advisory locks cannot arbitrate against emulators that
ignore them.
