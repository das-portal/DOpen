# DOpen 1.0.2 development audit

Baseline: DOpen 1.0.1, branch `main`. Backend: LibPFS3 0.17.0-dev3 at
`63a92143eaa5d937f0b8a7197bfcff18ed2d1246`. The vendored filesystem and FUSE
helper follow that source, not the old DOpen-specific 0.14 implementation.

## Findings addressed in the development branch

| Area | Issue | Change |
| --- | --- | --- |
| PFS3 path parsing | Older backend could interpret colons as volume prefixes, corrupting a different file | Updated helper; retain upstream path regression |
| Image coordination | Multiple mounts or alias paths could address the same image | Inode identity, helper locks and unique mount directories |
| Recovery | Interrupted writes must not be silently treated as clean | Retain original image and pending journal; do not rename or copy a journal to another inode |
| Cross-filesystem move | GIO does not recursively move drawers across FUSE boundaries | Copy complete tree before removing source; preserve destination on deletion failure |
| Overlap | Moving or replacing an ancestor can delete the selected source | Reject lexical and inode-based overlaps, including alias paths |
| Sidecars | A partial move/rollback could discard the only original | Preserve main destination and recovery backups on uncertain rollback |
| Undo | Failed restoration could lose recovery files during undo eviction or shutdown | Preserve affected backups and detach their recovery workspace |
| Cancellation | Cancelled transfers could cancel rollback or mask an enumeration error | Use an independent recovery operation; never mistake enumeration error for EOF |
| Packaging | FUSE library package differs across Debian 13 and Ubuntu 24.04 | Derive runtime dependencies from both installed executables |

## Validation scope

The GitHub workflow builds and installs on Ubuntu 24.04 x86-64 (elementary
OS 8 base), Debian 13 x86-64 and Debian 13 ARM64. The mounted job creates a
fresh HDF, exercises the GTK mount/transfer/eject path, checks backups and
runs the upstream FUSE regression. The workflow results, rather than
this document, are the authority on which checks passed.

This is not a stability certification. Real Pi hardware, Amiberry handoff,
and real-user archive/cloud/metadata workflows need further testing.
DOpen does not arbitrate locks against an emulator that ignores advisory
locks. Always eject before launching Amiberry. Use copies. Do not overwrite
or discard an image with a pending inode-bound undo journal.
