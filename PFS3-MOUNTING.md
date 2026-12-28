# DOpen 1.0.2 development build

Work on copies. Close Amiberry first. Neither program can guarantee that an
uncooperative emulator will respect a Linux file lock.

Double-click an HDF to open it in this pane or use the opposite-pane action.
Writable files get a verified backup by default. Select a partition if asked.
Image Actions also lets you open read-only or explicitly skip the additional
backup on a disposable copy. Reopening a mounted image reuses its partition.
Eject before switching partitions, changing access or starting the emulator.

Backups are stored under $XDG_DATA_HOME/dopen/hdf-backups (normally
~/.local/share/dopen/hdf-backups). Large backups compare all bytes and may
take time. Use a fresh filename for restore. Do not discard undo journals.

DOpen ships its own dopen-pfs3fs built from das-portal/LibPFS3 commit
63a92143eaa5d937f0b8a7197bfcff18ed2d1246. AmiDisk is optional. For a volume
already mounted by AmiDisk, navigate to its Linux mount directory. Eject
using the program that mounted it. The helper supports individual files up
to 2 GiB minus one byte. Indexed or large-file mode volumes require read-only.
