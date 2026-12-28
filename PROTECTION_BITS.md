# Amiga protection bits in Directory Open 0.4.10

Directory Open's **Protect** command edits the Amiga HSPARWED field for files
stored in a host directory mounted by Amiberry.

## Storage model

Linux filesystems do not have native equivalents for the complete Amiga
protection field. Directory Open therefore writes Amiberry/FS-UAE-compatible
sidecars beside the object:

```text
Program
Program.uaem
```

The first field in the sidecar is eight characters in `hsparwed` order,
followed by the preserved UTC timestamp and any existing Amiga file comment.
Directory Open hides `.uaem` files in both listers and transfers them with their
primary object.

Amiberry must have filesystem metadata enabled:

```text
filesys_no_fsdb=false
filesys_custom_uaefsdb=true
```

If a drawer contains `_UAEFSDB.___`, Directory Open refuses to write Protect
metadata there because Amiberry gives that binary database priority over
`.uaem` sidecars.

## Linux permissions

For regular files, Amiga Read, Write and Execute also map to the Linux owner's
`r`, `w` and `x` mode bits. All group, other and special Unix mode bits are left
untouched.

The Amiga Script bit is **not** Linux setuid. Pure, Archived, Held and Delete
also have no direct POSIX mode equivalent and remain in `.uaem` metadata.
Directories use `.uaem` metadata only, because Unix directory `r/w/x` semantics
are not equivalent to Amiga drawer protection.

Ext4 preserves the normal Linux mode bits, but that alone does not preserve the
full Amiga protection field. FAT and NTFS mounts may synthesize or discard Unix
permissions depending on mount options; the portable Amiga metadata is the
`.uaem` file, so it must be copied with the primary object.

## Validation

Directory Open follows the Amiga protection relationships:

- Script requires Read.
- Execute requires Read.
- Pure requires Read and Execute and cannot be combined with Script.
- Held requires Pure, Read and Execute and cannot be combined with Script.
- Held, Script and Pure are not applied to drawers.
