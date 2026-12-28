# Directory Open 1.0.1 PFS3 acceptance test

Always test writable behaviour on a copy first, even though writable mounting
creates a verified backup automatically.

1. Build DOpen and confirm both `build/dopen` and `build/dopen-pfs3fs` exist.
2. Run `build/dopen-pfs3fs --probe IMAGE.hdf` and confirm the expected PFS3
   partitions and sizes are listed.
3. Start DOpen with `DOPEN_PFS3FS="$PWD/build/dopen-pfs3fs" ./build/dopen`.
4. Double-click the HDF. Confirm it opens read-only in the active lister and a
   temporary drive with an eject icon appears.
5. Right-click the HDF. Confirm it opens in the opposite lister.
6. Eject, select the HDF, press **Image Actions**, choose writable and mount.
   Confirm the requester closes cleanly and DOpen remains open while the
   verified backup is made.
7. Confirm a new complete `.bak` exists below
   `~/.local/share/dopen/hdf-backups/` before changing anything.
8. Through ordinary DOpen operations: create a drawer, copy files in, rename,
   overwrite, append, move between drawers and delete.
9. Copy the files back out and compare SHA-256 hashes.
10. Eject, remount read-only and confirm the changes survived.
11. Open a nearly full test HDF writable. Fill it, confirm a normal disk-full
    error, delete a file, then copy a smaller file into the recovered space.
12. With a writable mount active, attempt a second DOpen mount of the same
    partition and confirm it is refused.
13. Close DOpen with a mount active; start it again and confirm no stale mount
    remains.
14. Boot the ejected HDF in Amiberry/WinUAE and confirm the volume validates and
    the test files are correct.
15. On a read-only mount, try New File, Rename and a drop/copy into that lister.
    Confirm DOpen reports a read-only location immediately and leaves the HDF
    unchanged.
16. If an eject attempt cannot unmount an in-use FUSE drive, confirm DOpen keeps
    the temporary drive visible and remains open.  Close the user of the mount
    and eject again; do not force-close DOpen while a writable mount remains.

## Writable-mount crash regression

The initial 1.0.0 source used up to 2 MiB of stack for backup copying and
comparison. A desktop session with a smaller inherited stack limit could make
`dopen-pfs3fs` segfault as soon as writable mounting began. The buffers are now
bounded heap allocations.

Run the regression against a copied raw image:

```bash
./test-writable-mount-low-stack.sh COPY.hdf
```

For an RDB image, pass the partition index printed by the probe:

```bash
./build/dopen-pfs3fs --probe COPY.hdf
./test-writable-mount-low-stack.sh COPY.hdf 1
```

The script imposes a 1 MiB stack limit, mounts a private copy writable, safely
unmounts it and verifies the complete backup byte-for-byte.

The Image Actions requester also has a GTK lifecycle regression check. Open it
for a PFS3 image, select **Writable**, press **Mount / Open**, and then repeat
after ejecting. Closing the requester must not crash. The 1.0.1 requester uses
`GtkComboBoxText` and defers destruction until its response signal has returned.

Report the HDF layout (raw/RDB and partition count), access mode, exact error,
and terminal output from `dopen-pfs3fs` for any failure.
