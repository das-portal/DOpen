## 2.0.0~dev4 — PFS3AIO Revision '26 development qualification

## 2.0-dev6 — DOpus 4 workflow candidate

- Classic shortcut defaults, live hover hints and editable command banks.
- Toggle and paint selection, history buffers, root navigation, named transfers, bounded viewers and native metadata.
- Tracks a small DateStamp extension over the qualified PFS3AIO 26 backend.
- Separate qualification branch; dev5 remains the baseline.

## 2.0-dev5 — PFS3AIO '26, Drive Manager

- Continues the qualified dev4 backend pin and exact native handler bundle.
- Simplifies opening selected/new HDF partitions with Open in DOpen and Open in Linux, each with read-only or read/write access. Existing mounts may be shown in the Linux file manager without a second mount.
- Adds qualification for native Linux file-manager launch, read-only enforcement, write/readback and clean eject.
- DOpus 4 shortcut/lister redesign remains separate work in progress.

- Adopt the exact qualified AmiKit native handlers via LibPFS3 0.20.0-dev1; retain DOpen's private tool paths and earlier handler recognition.
- Existing HDFs are not upgraded automatically. Keep independent backups and mutually exclusive emulator/Linux access.
- Qualification of the integrated GTK4 workflow is required before use on valuable images.

# Directory Open changelog

## 2.0.0~dev3 — Integration feedback

- Fixed wizard choices (no floating partition type or PFS profile menus).
- Single-partition default, add partitions as needed; 4/8/16/32/64 GiB presets.
- Normal-size command-bank text, clearer workspace labels and common mount status.
- Automatic disk inspection on tab return, preserve selected volume on refresh,
  disable write for unwritable images, and identify structural checks correctly.
- Select the exact PFS volume for WHDGet destinations and exports, with an
  explicit selection for multi-partition or nonclassic images.
- Protect the private Linux mount directory and stop stale-path transfers
  after mount loss. Preserve independent transaction recovery.
- First-use standalone WHDGet settings fallback, without overwriting existing
  integrated preferences.

## 1.0.2~dev4 — Journal-backed writable mounts

- Bundle the 0.19.0-dev1 LibPFS3 helper integration.
- Remove automatic full-HDF backups from writable DOpen mounts. Writable mounts
  explicitly use `--no-backup` and retain LibPFS3 transaction journals.
- Remove the redundant per-image backup preference and Image Actions checkbox.
  Read-only mounting, mount identity checks, and pending-mount cancellation
  remain available.
- Keep normal operation undo, metadata backups, and the helper's explicit
  standalone full-backup option.
- Verify writable mounts against the upstream CLASSIC, LARGE_FILE, INDEXED,
  and INDEXED_LARGE_FILE HDF profiles in Linux CI.

## 1.0.2~dev3 — LibPFS3 integration and audit

- Bundle LibPFS3 0.17.0-dev3 and its FUSE helper, including strict path parsing,
  write transactions, image locking and large HDF support.
- Default to writable mounts of writable images, with a verified backup.
  Optional read-only and disposable-copy modes remain available.
- Mount lifecycle, pending cancellation, recovery and duplicate image detection
  hardened.
- Fixed recursive move across filesystems, unsafe overlapping transfers,
  failed sidecar rollback and undo recovery file retention.
- Build and install-test packages for Ubuntu 24.04/elementary x64 and Debian
  13 amd64/arm64 with automatically resolved runtime dependencies.
- Development build only: use disposable images. Never mount the same image
  writable in DOpen and an emulator concurrently.

## 1.0.1 ToolTypes save compatibility fix

- Fixed source builds selecting an older installed `dopen-icon-helper` from
  `PATH` instead of the helper shipped in the current source tree. Explicit
  `DOPEN_ICON_HELPER` overrides still take priority and `PATH` remains the
  final fallback.
- Fixed ToolTypes saving on writable PFS3 HDF mounts. The icon helper no
  longer uses `shutil.copy2()`, whose Unix timestamp copy is unsupported by
  the PFS3 FUSE bridge.
- ToolTypes backups are now byte-only, flushed, and verified before changing
  the original `.info` file.
- Added a verified overwrite fallback for filesystems that can rename files
  but cannot replace an existing destination with `rename(2)`, as is the case
  for the current PFS3 bridge.
- A failed overwrite attempts to restore the original `.info` bytes from the
  already-verified backup.

## 1.0.1 Linux Trash test fix

- Routed Move and drag-and-drop into an open `Trash:` lister through the real
  freedesktop Trash operation instead of treating `trash:///` as a normal
  destination directory.
- Added a central Linux Trash fallback for PFS3/FUSE sources when GIO cannot
  complete its per-filesystem `.Trash-UID` metadata operation.
- Kept Trash transactional: copy/move completes before the HDF source is
  removed, and no failure falls back to permanent deletion.
- Made Undo and Restore use the recursive cross-filesystem mover so drawers can
  return safely from Linux Trash to a writable HDF.
- Continued treating `.uaem` sidecars as part of their Workbench object.
- Explicitly refused Copy into Trash; Move or Trash must be used.

## 1.0.1 HDF transfer maintenance

- Fixed moving drawers between a mounted PFS3 HDF and a Linux directory.
  Cross-filesystem drawer moves now copy the complete tree before removing the
  source instead of failing with GLib's "Can't recursively copy directory".
- Kept the completed destination when source cleanup fails, preventing a
  rollback from deleting the only remaining copy of partially moved data.
- Made Undo use the same safe cross-filesystem drawer transfer path.
- Fixed writable-HDF Trash failures caused by orphaned `.trashinfo` records.
  DOpen removes only a regular metadata record whose matching Trash payload is
  absent, does not follow symlinks, and still never falls back silently to
  permanent deletion.

## 1.0.1 writable-backup hang fix

- Added an explicit `Test copy — skip backup` option for disposable HDF copies.
  Normal writable mounting still creates and verifies a complete backup by
  default; the bypass must be deliberately selected for each test mount.
- Fixed the helper-liveness check to read `/proc/<pid>/stat` rather than trying
  to read the `/proc/<pid>` directory. The old check falsely reported every
  live helper as dead and then blocked GTK while waiting for the still-running
  FUSE process, making DOpen hang during writable backup creation.
- Added a signal-based fallback if procfs status cannot be read.
- Kept the GTK main loop responsive during the complete backup and verification
  pass and added an elapsed-seconds status update so slow SD-card backups show
  visible activity.

## 1.0.1 audit update

- Made archive temporary-directory cleanup refuse to recurse through symlinks,
  so an extracted archive cannot make cleanup traverse outside its private
  directory.
- Marked filesystem-read-only locations as read-only in DOpen itself.  This
  keeps the command bank from presenting PFS3 read-only mounts as writable,
  while retaining archive-specific behaviour only for archive views.
- Kept temporary PFS3 drive entries and assigns intact when FUSE unmounting
  fails.  DOpen now keeps the window open and asks for another safe eject
  attempt instead of killing an active helper.
- Matched escaped paths in `/proc/self/mountinfo`, which makes mount readiness
  and eject detection work when a runtime or cache path contains whitespace.
- Detect a failed FUSE helper as soon as it becomes a zombie, instead of
  continuing the readiness poll until its one-hour timeout.
- Made the FUSE argument vector fully mutable as required by its C API, so the
  helper now passes the strict qualifier checks used by the release audit.
- Bounded FUSE read/write return lengths to the signed callback return type,
  avoiding integer wraparound on an unexpectedly large kernel request.
- Corrected the visible application, helper and PFS3 documentation version to
  1.0.1.

## 1.0.1 writable-mount stability fix

- Replaced the Image Actions partition drop-down with a simple
  `GtkComboBoxText` selector. This removes the GTK4 `GListModel` disposal path
  implicated by the `g_list_model_get_n_items()` crash after `Mount / Open`.
- The Image Actions requester now destroys itself on the next GTK main-loop
  iteration, after its response signal has completed.
- Fixed a writable-only startup segfault caused by the verified-backup copier
  placing up to 2 MiB of buffers on the mount helper's stack.
- Moved backup copy and byte-comparison buffers to bounded heap allocations.
- Corrected interrupted-read handling during byte-for-byte backup comparison.
- Added `test-writable-mount-low-stack.sh`, which qualifies the complete
  writable-mount and backup path with a deliberately restricted 1 MiB stack.

## 1.0.0

- Integrated qualified libPFS3 0.14.0 as the `dopen-pfs3fs` FUSE3 companion.
- Added raw PFS3 and RDB partition probing and selection.
- Added read-only default browsing on double-click and opposite-lister browsing
  on right-click for `.hdf`, `.pfs` and `.pfs3` files.
- Added the Image Actions requester for partition, access mode and target lister.
- Added writable pre-mount protection: cooperative exclusive lock, complete
  backup, storage sync and byte-for-byte verification.
- Added runtime PFS3 drive rows with safe eject and automatic unmount at exit.
- Added read/write/create/truncate/rename/move/delete/mkdir FUSE operations,
  filesystem capacity reporting, Amiga comment/protection xattrs and Unix mode
  mapping.
- Added safe disk-full error translation and retained delete/reuse behaviour.
- Vendored the exact libPFS3 0.14.0 sources used by the completed two-hour
  real-world qualification (2,566/2,566 cases, 3,894,686 operations).


## 0.6.1

- Generalised archive detection in both listers so double-click opens supported
  ZIP, 7Z, RAR, LHA/LZH and TAR-family containers in the active lister.
- Generalised the single right-click rule so supported archives open in the
  opposite lister.
- Added a shared archive extraction backend for the temporary read-only lister
  view, using 7-Zip, libarchive, unzip, tar or the existing LHA backend.
- Made Archive Actions target the original backing archive while its contents
  are being browsed, keeping Extract, Test and Archive Information available.
- Renamed the built-in Archive button to Archive Actions and migrated saved
  built-in layouts without touching custom buttons.
- Removed Copy duplicates from the Ctrl bank: Move now reveals Open Opposite and
  Duplicate now reveals Link.
- Retained full temporary extraction for this interim browser; indexed
  on-demand archive browsing remains planned for 0.7.x.

## 0.6.0

- Fixed New Dir by creating directories directly in the active lister instead
  of transferring a temporary empty directory.
- Added path-aware New Dir/New File errors and undo records for newly created
  items.
- Added a single right-click rule for navigable lister items: open in the
  opposite lister. Double-click continues to open in the active lister.
- Added the Ctrl alternate command bank. Built-in labels and functions change
  visibly while Ctrl is held and restore on release or loss of window focus.
- Replaced the separate archive-command row with a central Archive Actions
  requester while retaining legacy commands for shortcuts and compatibility.
- Added a second-level Create Archive requester supporting LHA, ZIP, 7Z and
  TAR.GZ, format-aware compression levels, destination selection, passwords,
  7Z filename encryption, split volumes and optional post-creation testing.
- Added a second-level Extract Archive requester supporting current, opposite
  or chosen destinations, passwords and optional archive-named containing
  folders.
- Added migration for the exact unmodified 0.5.x archive button group without
  overwriting custom or rearranged layouts.
- Added a built-in Refresh operation for the active lister.
- Preserved the 0.5.1 buffered type-ahead filename navigation.
- Generic archive browsing remains planned for 0.7.x; ISO/IMG support remains
  planned for 0.8.x/0.9.x; ADF/HDF is excluded until the separate 1.0.0 phase.
## 0.5.1

- Added buffered type-ahead filename navigation to the active lister.
- Typing several characters in quick succession searches the complete prefix, so `xyz` selects the first item beginning with `xyz` rather than jumping separately to X, Y and Z.
- Matching is case-insensitive and supports UTF-8 filenames.
- The matched row is selected and positioned at the top of the visible lister where scrolling permits.
- The search buffer clears after 1.2 seconds; Backspace edits it and Escape clears it immediately.
- Type-ahead is disabled while editing a text field, preserving normal path and rename input.

## 0.5.0

- Moved the Trash button into the Drives header.
- Added drag reordering for local drives and assigns, saved immediately in `drives.ini`.
- Added a visible transfer window for Copy, Move and lister drag-and-drop operations.
- The transfer window shows the current item, byte progress where available, and a Cancel button.
- Retained fast Cloud browsing, current upstream rclone installation, sorting, assign editing, status summaries and Sync Preview.

## Prototype 0.1.0

- Created the first browsing-only GTK4 dual-lister prototype.
- Added independent left and right listers, direct path entry and parent/refresh controls.
- Added multiple selection and opening files with the Linux default application.
- Added user-defined drive folders saved in the user's configuration directory.
- Established native arm64 and x86-64 builds from the same source.

## Prototype 0.1.1

- Reduced lister and drive-list text to 90% of the desktop default.
- Added automatic following of the desktop light/dark preference.

## Prototype 0.1.2

- Improved dark-mode detection on Raspberry Pi OS and compatible desktops.
- Made the left lister start on the first saved drive.
- Made the right lister start on the second saved drive, or the first when only one exists.

## Prototype 0.1.3

- Added compact plus/minus drive controls.
- Narrowed the drive column.
- Added the first two-row Directory Opus-style command-bank preview.
- Kept file-operation buttons disabled while the browse-only design was validated.

## 0.2.0

- Turned the prototype into an operational file manager.
- Enabled the first basic file operations.
- Introduced the four grouped command-bank layout.
- Improved active-lister handling and source/destination workflow.

## 0.2.1

- Added a fixed Trash location and safe GIO Trash behaviour.
- Added Restore from Trash.
- Replaced Clone with Duplicate.
- Added Extract Here, Extract To, Make ZIP/TAR.GZ, Test and List archive operations.
- Added GTK Open With and improved file information.
- Added internal SHA-256 checksums and binary comparison.
- Made command groups expand evenly across the window.
- Closed the settings popover immediately after changing appearance.

## 0.3.0

- Added read-only LHA-as-drawer browsing.
- Added LHA extraction through available LHA, 7-Zip or bsdtar tools.
- Replaced TAR.GZ creation in the visible bank with Amiga-first Make LHA.
- Added persistent Amiga-style assigns and `NAME:path` resolution.
- Kept `.info` files visible as independent lister entries.
- Added classic Workbench icon rendering and DiskObject type labels.
- Added ToolTypes editing for DefaultTool, StackSize and ToolTypes.
- Added automatic `.dopen-backup` files before saving icon metadata.
- Added saved window size, maximised state and drive-column width.
- Added the dependency-free `dopen-icon-helper`.

## 0.3.1

- Improved Amiga-style path display and longest-matching drive resolution.
- Improved opening selected files with the desktop default application.
- Detached child application output from Directory Open's terminal.
- Refined right-click and opposite-lister navigation behaviour.

## 0.3.2

- Improved icon preview generation, caching and lister integration.
- Refined drive, assign and archive path handling.
- Improved compatibility with classic icon variants and metadata preservation.

## 0.3.3

- Added ToolTypes read/write support for PNG/PowerIcons through their `icOn` metadata.
- Preserved PNG imagery, selected-state imagery, unrelated metadata and unknown icon data.
- Changed LHA creation to header level 1 for longer nested paths.

## 0.3.4

- Added recursive, case-insensitive filename and drawer Search.
- Added a resizable results window that opens a result's containing drawer.
- Added the saved text-size slider from 75% to 135%.

## 0.3.5

- Added saved hidden-file visibility.
- Applied the hidden-file preference to both listers and recursive Search.
- Performed the final interface and behaviour cleanup before the public Directory Open name.

# Directory Open 0.4.0

- Adopted the public name Directory Open and executable name `dopen`.
- Removed Source, Destination and Active labels.
- Moved each address bar beside its navigation buttons.
- Displayed the longest matching configured drive path in address bars.
- Marked the active lister directly around its address bar.
- Added right-click opening of drawers in the opposite lister.
- Added multi-file default-application launching.

# Directory Open 0.4.1

- Made Make LHA and Make ZIP create archives in the active lister.
- Added drag-and-drop copying between listers.
- Blocked drops into read-only archive views.

# Directory Open 0.4.2

- Optimised hidden-file filtering before row, icon and companion-file processing.
- Avoided an unnecessary second directory load during startup.
- Made Search follow the same hidden-file preference as the listers.
- Performed source and naming cleanup.

# Directory Open 0.4.3

- Added application-wide keyboard shortcuts for file operations, navigation, selection, applications, Search and archives.
- Added Ctrl+Enter to open a selected drawer in the opposite lister.
- Added Ctrl+H for hidden files.
- Replaced the separate Trash button with a drive-style `Trash:` entry.
- Added a right-click Trash menu with Open and confirmed Empty Trash actions.

# Directory Open 0.4.4

- Fixed GTK 4.18 compilation of the global shortcut controller.
- Updated CSS loading for GTK 4.18.
- Corrected shortcut ownership and controller attachment.
- Retained the complete 0.4.3 shortcut and Trash workflow.

# Directory Open 0.4.5

- Refined command wiring, active-lister handling and operation consistency.
- Improved lister updates after file operations.
- Performed stability fixes found during full function testing.

# Directory Open 0.4.6

- Added session-only three-step Undo for Delete-to-Trash.
- Restored grouped multi-selection deletes as one Undo step.
- Refused Undo when an item already occupied the original path.

# Directory Open 0.4.7

- Expanded three-step Undo to Copy, Move, Rename, Trash, New File, New Drawer, Duplicate, Link and archive extraction.
- Added safe verification before Undo removes created content or restores replaced content.
- Added central Replace, Keep Both, Skip and Cancel conflict handling with Apply to all.
- Added Keep Both names such as `name-1.ext`.
- Removed silent overwrite paths.
- Added automatic lister monitoring and removed manual Refresh controls.
- Renamed Delete to Trash.
- Made New File and New Drawer accept Enter.
- Added HSPARWED protection editing through Amiberry-compatible `.uaem` metadata.
- Made `.uaem` sidecars travel with their primary objects during supported operations.

# Directory Open 0.4.8

- Added actual image thumbnails for recognised image files.
- Made an image's own thumbnail take priority over a companion `.info` preview.
- Kept `.info` files visible as separate rows with their Workbench icon previews.
- Made `.uaem` files visible when Show Hidden Files is enabled and hidden otherwise.

# Directory Open 0.4.9

- Limited image thumbnails to the normal lister line height.
- Prevented large images from expanding an entire lister row to their natural size.

# Directory Open 0.4.10

- Added an independent Back button to each lister, immediately left of Up.
- Added separate navigation history for the two listers.
- Corrected the visible version number.

# Directory Open 0.4.11

- Added two custom-button rows across the complete command bank.
- Added sixteen editable custom buttons.
- Added right-click label and shell-command editing.
- Added drag-and-drop swapping for all command-bank buttons.
- Kept colours attached to physical positions so rearranged banks remain tidy.
- Saved the bank in `~/.config/dopen/buttons.ini`.
- Added the first custom-button macro examples file.

# Directory Open 0.4.12

- Fixed empty custom buttons not receiving right-click or drag events.
- Kept unconfigured buttons interactive while making left-click perform no command.
- Expanded the initial macro examples.

# Directory Open 0.4.13

- Replaced the small examples file with the full DOpen Button Bank Cookbook.
- Added recipes for two-lister operations, backups, media, images, archives, reports, Amiga metadata and release engineering.
- Corrected recipes for POSIX `/bin/sh`.
- Clearly marked custom commands as outside Directory Open Undo.

# Directory Open 0.4.14

- Fixed configured custom buttons becoming impossible to edit.
- Added a dedicated secondary-button gesture for persistent right-click editing.
- Reworked SHA-256 verification to run from the manifest's directory.
- Corrected the visible application version.

# Directory Open 0.4.15

- Removed SHA verification's dependency on a terminal emulator.
- Added Zenity verification results.
- Began creating checksum manifests named after the source file.

# Directory Open 0.4.16

- Migrated existing Create SHA256 and Verify SHA256 custom buttons to corrected commands.
- Created per-file manifests such as `binme-SHA.txt`.
- Prevented checksum generation for one file overwriting another file's manifest.
- Reworked lister drop-target handling and drawer-row highlighting.

# Directory Open 0.4.17

- Removed runtime drop-controller propagation changes during an active drag.
- Rejected same-lister drops without disabling or re-enabling GTK controllers.
- Guarded missing `standard::symlink-target` metadata.

# Directory Open 0.4.18

- Replaced sibling lister drop targets with a shared drop target across the lister area.
- Added pointer-based destination-lister and destination-drawer detection.

# Directory Open 0.4.19

- Fixed the remaining GTK drag-and-drop re-entry crash.
- Deferred file transfer until after `GtkDropTarget::drop` returned.
- Stopped refreshing listers or opening conflict dialogs while GTK still owned the active drop event.
- Fixed repeated left-to-right/right-to-left drops and drops where the filename already existed.

# Directory Open 0.4.21

- Changed inter-lister drag-and-drop from Copy to Move.
- Added the dropped move to session Undo.
- Retained Replace, Keep Both, Skip and Cancel conflict handling.
- Continued moving `.uaem` metadata companions with their primary objects.
- Made blank-space drops move into the displayed drawer and drawer-row drops move into that drawer.
- Prepared the arm64 Raspberry Pi OS Trixie public testing package.
- Added the supplied 64×64 application icon and desktop launcher.
- Added four useful default custom buttons: Create SHA256, Verify SHA256, Convert to FLAC and Convert to MP3.
- Removed private project-name integration references from the public package and documentation.

## 0.4.21

- Removed all legacy configuration migration from pre-release internal project names.
- Fresh installs now read and write only `~/.config/dopen/`.
- Renamed the internal lister type and API from the old prototype naming to `DOpenLister` / `dopen_lister_*`.
- Removed all source and documentation references to the four private development names identified before public testing.
- Added a release-source audit to prevent those names being reintroduced.


## 0.4.22

- Added an independent Sort menu to each lister.
- Added a compact sort icon beside each path field, before Back and Up.
- Added Name A–Z, Name Z–A, Date newest/oldest, Size largest/smallest and Type A–Z sorting.
- Kept drawers grouped above files for every sort mode.
- Sort choices apply only to the lister where they are selected.

## 0.4.23

- Added a fixed `Cloud:` section above Trash in the drive sidebar.
- Added discovery of all configured rclone remotes, including multiple accounts for the same provider.
- Added a Directory Open Cloud Accounts window with Configure Accounts and Refresh controls.
- Added guided account setup by launching `rclone config` in the user's terminal; credentials remain owned by rclone.
- Added private per-user rclone VFS mounts using `--vfs-cache-mode=writes`.
- Added cloud browsing in either lister with `Cloud:Remote/path` address display.
- Kept cloud browsing responsive by avoiding automatic image and Amiga-icon thumbnail downloads.
- Made normal lister operations work through cloud mounts, including Copy, Move, Rename, New Dir, New File, Duplicate, Open and archive operations where supported by the provider.
- Made drag-and-drop use Move for local-to-local transfers and Copy whenever either lister is Cloud.
- Added confirmed cloud deletion with a warning that local Trash and Undo are unavailable.
- Added clean unmounting of cloud mounts started by Directory Open when the application closes.
- Prevented Up from navigating above a cloud account's root into Directory Open's private cache directory.
- Renamed the visible `New Drawer` command to `New Dir` and migrated saved built-in button labels.
- Fixed sort choices resetting to Name A–Z when navigating to another directory or changing hidden-file visibility.
- Added `rclone` and `fuse3` setup, behaviour and limitation documentation.

### 0.4.23 test fixes (2026-07-28)

- Added the missing `mark_active()` forward declaration so the sorting build compiles under C11.
- Removed right-click-to-open-directory-in-opposite-lister, reserving secondary click for future context menus.
- Reduced Cloud directory enumeration to essential metadata only; Cloud listings no longer request per-row icon or content-type metadata from the remote mount.
- Kept lightweight image type labels in Cloud by filename extension without downloading thumbnails.

## 0.5.0

- Removed the separate GTK Bookmarks subsystem; named drives and assigns remain the single saved-location model.
- Flattened configured rclone remotes into the main Drives list.
- Removed the Cloud heading and sidebar Cloud settings button.
- Moved Cloud Accounts into the top Settings menu.
- Removed the sidebar Trash row and added a header Trash icon.
- Kept Empty Trash available from Settings.
- Replaced the removed Bookmark command-bank action with Open Opposite.
- Kept Cloud remotes protected from drive rename/remove controls.


## 0.4.24

- Added editing for existing drives and assigns, including renaming the alias and changing its local target path.
- Suggested `Root` instead of `.` when adding `/` as a named location.
- Added a Bookmarks section backed by GTK's shared `~/.config/gtk-3.0/bookmarks` file.
- Added bookmark creation from the active lister, sidebar add/rename/remove controls and live reload after external bookmark changes.
- Added `Ctrl+B` for bookmarking the active local directory.
- Expanded each lister status line with directory/file totals, selected count, selected file size and cached local free-space information.
- Added temporary operation messages that restore the normal lister summary automatically.
- Replaced the fixed Protect button with a safe local-to-local Sync Preview using an rsync dry run.
- Replaced the fixed ToolTypes button with Bookmark.
- Moved Protect and ToolTypes into removable custom-button defaults using the new `dopen:` internal-command prefix.
- Preserved F3 Protect and Alt+T ToolTypes shortcuts.
- Added `Ctrl+Shift+S` for Sync Preview.
- Added automatic migration of older button banks without overwriting occupied custom slots.
- Added `install-dependencies.sh`, which installs build/optional packages and replaces the outdated distro rclone package with the current official upstream release.
- Retained the post-0.4.23 C11 build fix, fast Cloud metadata listing and reserved right-click behaviour.
