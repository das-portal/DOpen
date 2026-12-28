# Directory Open 1.0.1

Directory Open (DOpen) is a compact GTK4 dual-pane file manager for Linux. Its
source/destination workflow is inspired by Directory Opus 4, while the program
remains a native Linux application. It also understands Amiga-oriented files,
metadata and named locations without requiring Linux users to adopt an Amiga
workflow.

This is a source test build for 64-bit Raspberry Pi OS Trixie and compatible
Debian 13 arm64/x86-64 systems.

## 1.0.1 highlights

- Added native FUSE3 mounting for PFS3 HDFs using the qualified libPFS3 0.14.0
  reader/writer.
- Double-clicking browses a PFS3 image read-only in the active lister;
  right-clicking opens it in the opposite lister.
- Added a central **Image Actions** requester for RDB partition choice,
  read-only/writable mode and target lister.
- Writable mounts require a complete synced, byte-for-byte verified backup
  before the mount is exposed.
- Added temporary PFS3 drives with one-click safe eject.
- Added normal full-volume handling, exclusive cooperative image locking,
  comments/protection xattrs and clean application-shutdown unmounting.

See `PFS3-MOUNTING.md` and `TESTING-1.0.0.md`.

## 0.6.1 archive highlights

- Double-clicking a supported archive now opens it as a read-only view in the
  active lister instead of launching the Linux default archive application.
- Right-clicking the same archive opens it in the opposite lister.
- ZIP, 7Z, RAR, LHA/LZH and TAR-family containers use the available 7-Zip,
  libarchive, unzip, tar or LHA backend. This interim view extracts to a private
  temporary directory; indexed on-demand browsing remains planned for 0.7.x.
- Renamed the toolbar button from **Archive** to **Archive Actions**.
- Archive Actions remains useful while browsing an archive: Extract, Test and
  Archive Information operate on the original backing archive.
- Removed the duplicate Copy entries from the Ctrl bank. Move now changes to
  Open Opposite and Duplicate changes to Link.
- Preserved the 0.6.0 New Dir repair, central archive requesters, Ctrl bank and
  the 0.5.1 buffered filename navigation.

Generic ISO/IMG and ADF mounting remain separate future work. The 1.0.1 image
scope is qualified PFS3 HDF/raw-partition mounting.

## Existing core features

- Two independent listers with an active source and opposite destination.
- Copy, Move, Rename, Trash, Duplicate, Link, New File and New Dir.
- Three-level session Undo for supported built-in operations.
- Replace, Keep Both, Skip and Cancel conflict handling.
- Drag-and-drop Move for local-to-local and Copy whenever Cloud is involved.
- Independent Back, Up and Sort controls per lister.
- Recursive filename search, checksums and binary comparison.
- LHA/ZIP/7Z/TAR tools and read-only archive-as-drawer browsing.
- Visible Workbench `.info` files, icon previews and ToolTypes editing.
- Transparent `.uaem` metadata companions during supported copy/move/delete
  operations.
- Configurable Amiga-style assigns such as `Work:` and general Linux named
  locations such as `Projects:` or `Root:`.
- Image thumbnails and sixteen editable custom buttons.
- Cloud drives through rclone and FUSE.

## Install dependencies

Run the supplied installer once:

```bash
chmod +x install-dependencies.sh
./install-dependencies.sh
```

The script installs the GTK4 build requirements and optional tools used by the
standard button bank. It deliberately installs rclone from the official rclone
installer rather than Debian's older `rclone` package. The old distro build was
able to list OneDrive but returned `Unauthenticated`/`Input/output error` when
reading file contents.

Your rclone account configuration remains in:

```text
~/.config/rclone/rclone.conf
```

The dependency installer does not remove that file.

## Build and run

```bash
rm -rf build
./build.sh
./build/dopen
```

This ZIP is a source test build. It does not replace an installed DEB until a
new package is made from tested source.

## DOpen interaction model

- Double-click opens a directory or supported container in the active lister.
- Right-click opens a navigable item in the opposite lister.
- Toolbar buttons perform file operations.
- Hold Ctrl to reveal the related alternate button bank.

Normal files still open with their default application. Right-click currently
has no special action for an ordinary non-container file.

## Archive Actions

Press **Archive Actions** to choose Create Archive, Extract Archive, Test Archive or
Archive Information. The likely action is selected from the current context,
but DOpen waits for confirmation rather than silently guessing.

Create Archive provides:

- LHA, ZIP, 7Z and TAR.GZ formats
- Store, Fast, Normal and Maximum compression choices
- current, opposite or chosen destination
- password and encrypted filenames where supported
- split volumes with KB/MB/GB units where supported
- optional archive test after creation

Extract Archive provides:

- opposite, current or chosen destination
- **Create a folder named after each archive**, enabled by default
- optional password entry
- the existing Replace, Keep Both, Skip and Cancel conflict handling

The existing direct archive commands remain internally available for saved
shortcuts and compatibility, but fresh 0.6.x button layouts use the central
Archive Actions requester.

## Named locations and assigns

The Drives section stores local directories in:

```text
~/.config/dopen/drives.ini
```

Select an entry and press the pencil button to change its visible name or target
path. Renaming changes only the alias; it does not rename or move the directory.
For example:

```text
Root:     -> /
Projects: -> /home/user/Documents/Projects
Work:     -> /home/user/AmiOS/Work
```

The address bars accept both Linux paths and named-location syntax, including:

```text
Projects:src
Work:Pictures
```

## Status line

Each lister reports a summary such as:

```text
6 dirs, 42 files | 3 selected, 18.4 MiB | 106.7 GiB free
```

Directory sizes are not recursively calculated when selected, so the status
remains responsive. Temporary operation messages replace the summary briefly
and then restore it.

## Sync Preview

Sync Preview compares the active lister with the opposite lister as a one-way
mirror preview:

```text
active lister  ->  opposite lister
```

It uses an `rsync` archive-mode dry run with deletion reporting. No files are
created, replaced or deleted. Entries marked `*deleting` exist only in the
opposite/destination directory and would be removed by a future confirmed mirror
operation.

Current restrictions:

- local directories only
- no Cloud or LHA drawer views
- preview only; there is intentionally no one-click destructive Sync yet

## Custom buttons and Amiga actions

A fresh installation includes:

- Create SHA256
- Verify SHA256
- Convert to FLAC
- Convert to MP3
- Protect
- ToolTypes

Protect and ToolTypes are now editable/removable custom buttons. They call DOpen
internally with:

```text
dopen:protect
dopen:tooltypes
```

Right-click a custom button to edit its label and command. Drag one command-bank
button onto another to swap their functions. Slot colours stay in their physical
positions.

Custom button settings are stored in:

```text
~/.config/dopen/buttons.ini
```

Upgrades preserve an existing custom layout. DOpen migrates the old fixed
Protect and ToolTypes slots to Sync Preview and Open Opposite and adds the two Amiga
actions only to genuinely empty custom slots.

### Macro placeholders

```text
%f  First selected file or directory, shell-quoted
%F  All selected items, each shell-quoted
%d  Active lister directory, shell-quoted
%D  Opposite lister directory, shell-quoted
%n  First selected item's filename, shell-quoted
%%  Literal percent sign
```

External shell commands are outside DOpen's Undo system.

## Cloud accounts

Configured rclone remotes appear directly in the Drives list. Settings → Cloud accounts…
opens Cloud Accounts and can launch `rclone config` in a terminal. Credentials
and OAuth tokens are owned by rclone, not DOpen.

Configured remotes mount privately below:

```text
~/.cache/dopen/cloud-mounts/
```

The rclone VFS cache is below:

```text
~/.cache/dopen/rclone-vfs/
```

Cloud paths display as:

```text
Cloud:OneDrive/Documents
```

Cloud thumbnails and Amiga companion probes are skipped while listing to avoid
large numbers of remote requests. `.uaem` companions remain part of supported
file operations when present. Cloud deletion bypasses local Trash and Undo and
therefore requires separate confirmation.

Use a current official rclone release. When diagnosing Cloud problems, run:

```bash
rclone version
rclone copyto "Remote:path/to/test-file" "$HOME/Downloads/test-file" -vv
```

## Keyboard shortcuts

```text
Ctrl+C              Copy to opposite lister
Ctrl+M              Move to opposite lister
Ctrl+Z              Undo
F2                  Rename
Delete              Trash selected items
Ctrl+Shift+D        Duplicate
Ctrl+Shift+N        New Dir
Ctrl+N              New File
Ctrl+L              Create symbolic link
Hold Ctrl           Reveal alternate button bank

Enter               Open selected item
Ctrl+Enter          Open selected directory in opposite lister
Right-click dir     Open in opposite lister
Alt+Up              Go up
Alt+Left/Right      Focus left/right lister
Ctrl+Tab            Swap lister locations
Ctrl+G              Focus active address bar

Ctrl+A              Select All
Ctrl+Shift+A        Select None
Ctrl+I              Invert Selection
Ctrl+H              Toggle hidden files

Ctrl+Shift+S        Sync Preview
Ctrl+Shift+C        Compare selected files
Ctrl+K              Checksum
Ctrl+F              Search

F3                  Protect
Alt+T               ToolTypes
F4                  Edit
Ctrl+Shift+O        Open With
Ctrl+E              Execute
Ctrl+T              Open terminal
```

## Configuration and cache paths

```text
~/.config/dopen/drives.ini
~/.config/dopen/settings.ini
~/.config/dopen/buttons.ini
~/.cache/dopen/icons/
~/.cache/dopen/cloud-mounts/
~/.cache/dopen/rclone-vfs/
```

## Current limitations

- Archive browsing currently extracts the complete container into a private
  temporary read-only view. Indexed/on-demand member access is planned for 0.7.x.
- Password-protected archives should be extracted through Archive Actions; the
  direct double-click view does not yet ask for a password.
- Generic ISO/IMG and ADF mounting are not included in 1.0.1.
- PFS3 HDF and raw-partition images are supported through `dopen-pfs3fs`.
- The transfer queue, progress/ETA and direct rclone transfer backend remain
  incomplete.
- Sync is preview-only and runs synchronously, so very large comparisons can
  briefly keep the main window busy.
- Custom shell commands are outside built-in Undo.
- Passwords supplied to external archiver tools may be briefly visible to other
  local processes through the command line.
- Some features require optional command-line tools.
- Cloud behaviour varies by provider and requires current rclone plus FUSE.
- Cloud deletion is outside local Trash and Undo.

## Testing

Follow `TESTING-1.0.0.md`. In particular, test both fresh settings and your
existing `~/.config/dopen/buttons.ini` so the button migration is verified.

When reporting a problem, include:

- Raspberry Pi model and OS version
- exact reproduction steps
- terminal output from `./build/dopen`
- output of `rclone version` for Cloud issues
- whether the issue also occurs with a temporarily renamed DOpen configuration

Do not delete an existing configuration during diagnosis; rename it temporarily.

## Licence

Directory Open is released under GPL-3.0-or-later. See `COPYING`.
