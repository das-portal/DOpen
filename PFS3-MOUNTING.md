# DOpen 1.0.2 development build

DOpen can browse PFS3 HDF images and raw PFS3 partitions on Linux. Writable
mounts use LibPFS3 transactions and its `.pfs3-undo` journal for interrupted
writes. DOpen does not create a full HDF copy before mounting. Keep a separate
copy of valuable images before editing them.

Choose **Read-only** in Image Actions to browse without modifying the image.
Writable mounts are opened with LibPFS3's `--no-backup` option; this disables
the helper's optional full-image backup only. It does not disable transaction
journals, normal operation undo, or metadata backup behavior.

The standalone `dopen-pfs3fs` helper still supports its explicit backup option
for callers that want a full HDF backup. Such backups can be large and may take
time. If an interrupted write leaves an undo journal, preserve both the image
and its `.pfs3-undo` file and recover the original image in place with the
matching LibPFS3 `pfs3rw recover` command before opening it again.

Use disposable images while testing this development build. Never mount the
same image writable in DOpen and an emulator at the same time.

DOpen embeds the exact LibPFS3 production sources from commit
`013535b74a48656fb3b0a0277fd95b6938e922ed` (0.19.0-dev1). Indexed PFS3 is experimental;
Linux mutations repack the touched directory so the native Amiga handler can
rebuild its index. Linux itself does not currently accelerate B-tree searches.
