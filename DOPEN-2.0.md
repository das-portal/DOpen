# DOpen 2.0 development integration

Files keeps the original DOpen dual-pane file operations. Amiga drives adds a
full-width view and uses AmiDisk's verified GTK4 image-creation wizard: raw
classic images or partitioned PFS1, PFS2, indexed PFS3 and indexed PFS3 with
large files. As in the upstream wizard, the profile is selected for the
whole image. It supports one to eight partitions, verified embedded handlers,
boot flags and first DH number, within the existing profile/size restrictions.
Creation starts with one volume; add additional partitions if required.
Capacity shortcuts select 4, 8, 16, 32 and 64 GiB total images.

Disk inspection and validation are read-only. The selected partition opens
in Files via **Open in DOpen**, or the system's default file manager via
**Open in Linux**. Both offer read-only and explicit read/write modes, and
share DOpen's single FUSE mount manager. A previously mounted image can be
shown in Linux without remounting or changing its access mode. Eject in
DOpen when finished; close Linux file-manager windows and files first. The shared image locks and transaction journals are retained. A
mounted image may need ejecting before the independent inspector can read it.
No automatic full image backups are made. Close emulators and keep a
user-created verified backup before writable access.

## Resize audit

LibPFS3 at 4c16897793c22fa4dcd8fa3d977c0a0227e6f74d exposes creation, file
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

Games & demos can select an existing raw volume or an explicit RDB partition
with classic PFS1, large-file PFS2 or indexed PFS3. A multi-partition image
requires an explicit selection; new images created by WHDGet itself remain
classic single-partition archive drives. The collection cache is partition-aware.
Both mount owners are shown in the common status line. First use reads existing
standalone WHDGet preferences only if no integrated settings exist; it saves
to DOpen’s separate settings file. Existing mount locks prevent concurrent writes.
The Files mount layer protects the hidden Linux directory and rejects stale
mount paths if a helper disconnects. Always check the HDF after unexpected loss.

## DOpus 4-oriented workflow (dev7 candidate)

The Files workspace uses the classic command shortcuts as defaults. Space
switches the active lister, Enter focuses its path, Alt+Left/Right navigates
directory history, and arrows scroll rather than changing selection. Click
an item to toggle selection, double-click to open, or paint across multiple
rows. Ctrl-drag copies, Ctrl+Shift-drag requests a move; horizontal drawer
gesture opens a drawer in the other lister. The two button banks offer a
left/right action and live shortcuts in the tooltip. Configure (F10) edits
shortcuts and banks; conflicts are rejected and old custom button definitions
are kept in an imported bank. Linux-specific extras remain available.

This is a candidate, not a claim of identical behaviour to every DOpus 4
configuration. Add Icon uses a user-supplied compatible .info template;
Play and Show use configured Linux applications and Loop Play uses ffplay.
Check Fit is an approximate content-byte comparison, not a guarantee of
allocation. The native DateStamp extension is a tracked patch over the same
qualified 0.20.0-dev1 source pin; the actual '26 native handler bytes are
unchanged. All workflows must pass elementary qualification before installing
the dev6 package. The unpatched dev5 remains separate.

Dev7 retains the dev6 qualified backend. See [Dev7 application review](DEV7-APP-REVIEW.md) for the recursive operation filter, named batches, lister input, cloud guard, archive and Trash changes. No PFS backend requalification is part of dev7.

### Dev8 drag-transfer repair

Dev8 uses DOpen's internal pointer gesture for Ctrl copies and Ctrl+Shift moves
between the two listers, independently of desktop drag-action negotiation.
A drawer-row release transfers into that drawer; a file row or empty file
viewport transfers into the current drawer. Other releases and Escape cancel.
The existing source-operation filter, cloud Copy-only drag safeguard, conflict
handling and Undo remain in the transfer engine. The qualified backend and both
integrated tools are unchanged.
