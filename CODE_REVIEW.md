# Directory Open 0.4.10 code review

## Scope of this pass

This pass was deliberately limited to correctness, predictable file handling and pre-1.0 polish. It did not add unrelated interface features.

- Generalised the three-entry, session-only Undo history from Trash-only testing to the basic file operations and safe archive extraction cases.
- Centralised file-name conflict handling so Copy, Move, Rename, New File, New Drawer, Link and direct archive extraction cannot silently overwrite an existing item.
- Added Amiga-friendly Keep Both naming (`name-1.ext`, `name-2.ext`) including compound extensions and existing numeric suffixes.
- Added automatic lister monitoring and removed the manual Refresh controls.
- Added explicit OK buttons and Enter activation to the New File and New Drawer dialogues.
- Replaced the duplicate View command with Amiga Protect editing.
- Added `.uaem` sidecar handling so Amiga metadata follows its primary file during supported copy/move operations and remains hidden from normal lister views.

## Undo safety model

Each user command occupies one history slot, including a command acting on multiple selected items. Directory Open keeps at most three slots and clears the history when the application closes.

Undo records enough state to reverse the operation, but it deliberately refuses unsafe reversals. In particular, it does not overwrite an occupied original path and does not remove a created item if its recorded signature is unavailable or no longer matches. Replaced targets are copied into a private session cache before replacement so they can be restored where verification succeeds.

Archive extraction into a newly created containing drawer can be undone by removing that verified drawer. Direct extraction is staged in a temporary directory and then passed through the same conflict and backup logic as ordinary file transfers.

## Conflict handling

The shared conflict dialogue offers Replace, Keep Both, Skip and Cancel, plus Apply to all conflicts for multi-item commands. Keep Both is the default and produces names that avoid spaces and brackets for easier use with Amiga software and shell commands.

The conflict path is used before any destructive replacement. A replacement is backed up first; if backup creation fails, the destination is left untouched and the operation reports an error.

## Amiga Protect implementation

Protect edits HSPARWED in Amiberry-compatible `.uaem` sidecars. Linux owner Read, Write and Execute bits are also updated for regular files, while the remaining Amiga flags stay in the sidecar. Amiga Script is not mapped to Linux setuid because those bits have unrelated meanings.

Directory Open refuses to edit a directory that contains `_UAEFSDB.___`, because that binary metadata database takes priority over `.uaem` and writing a sidecar there would be misleading.

## Current structure

- `main.c`: application state, settings, window construction and command-bank wiring.
- `lister.c`: directory display, monitoring, navigation, selection, archive views and drag/drop.
- `operations.c`: file operations, Undo, conflict handling, Protect, applications, archives, ToolTypes and search.
- `drives.c`: saved Amiga-style drive assignments and the Trash entry.
- `amiga_bridge.c`: Amiga icon/LHA/path integration and detached launching.

`operations.c` is now the largest module. Splitting it into file, archive, application and search modules would improve maintainability, but that refactor should be deferred until after behavioural testing because it would create unnecessary pre-release risk without changing user-visible speed.

## Efficiency observations

- Lister refreshes are debounced through `GFileMonitor`, avoiding constant manual rescans while still showing external changes.
- An immediate operation refresh cancels a pending debounce timer to reduce duplicate scans.
- Directory enumeration requests only the metadata used by the lister.
- Hidden files and `.uaem` sidecars are filtered before row and preview work.
- Amiga icon rendering remains cached, which is the largest existing performance win for large drawers.
- Search and large file/archive operations remain synchronous. Moving them to cancellable workers would improve responsiveness, but that is a post-1.0 architectural change rather than a safe final-polish optimisation.

## Validation performed

- Ran a structural delimiter audit over every C source and header while ignoring comments and string literals.
- Ran Clang C11 syntax-only checks over every C source using generated GTK/GLib stub headers to catch C syntax, declaration and control-flow errors.
- Checked shell syntax for `build.sh`.
- Byte-compiled the Python icon helper.
- Searched for stale command names, removed Refresh/View dispatch paths and checked for direct overwrite flags.
- Reviewed Undo and conflict paths for backup-before-delete ordering and refusal on unverifiable state.

## Validation limitation

A genuine Meson build, GTK4 link and interactive run were not possible in the available environment because Meson and the GTK4 development packages were unavailable. The Raspberry Pi/Debian build and the manual test matrix in `TESTING-0.4.10.md` remain required before treating this source as release-ready.
