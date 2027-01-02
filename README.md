# Directory Open (DOpen)

**An Amiga-inspired dual-pane file manager for Linux.**

DOpen is a compact native GTK4 application inspired by Directory Opus 4. Use two independent file listers for ordinary Linux file management, and also browse Amiga hard-drive images, handle Workbench icons and metadata, and work with archives and cloud storage.

This project was developed for personal use, including preparing and managing Amiga files from Linux. It is shared as a foundation for anyone who wants to fork, adapt or continue development. Contributions and independent testing are welcome; there is no commitment to ongoing maintenance, feature requests or support.

> **DOpus 4 workflow candidate: 2.0-dev11 (PFS3AIO '26).** Use disposable copies of valuable HDFs. This build uses LibPFS3 0.20.0-dev1, including experimental indexed and large-file profiles. Use only a package from a successful qualification run; this is not certified as a stable release.

[Download elementary OS 8 development packages and see test results](https://github.com/das-portal/DOpen/actions/workflows/linux.yml?query=branch%3Adev%2F2.0-dev11-context-lha) · [LibPFS3 / AmiDisk Toolbox](https://github.com/das-portal/LibPFS3) · [PFS mounting and recovery](PFS3-MOUNTING.md) · [Custom button cookbook](CUSTOM-BUTTON-MACROS.txt) · [Changelog](CHANGELOG.md)

## Installation

### Recommended: install the matching DEB

Choose the artifact for your system from the Actions run above. GitHub sign-in may be required and artifacts may expire. Extract the archive and open a terminal in the directory containing its DEB and SHA256SUMS.

| System | Architecture | Artifact |
|---|---|---|
| Ubuntu 24.04 / elementary OS 8 | x86-64 | `DOpen-2.0-dev11-elementary-amd64` |

```sh
sha256sum -c SHA256SUMS
sudo apt install ./dopen_*.deb
dopen-pfs3fs --version
dopen
```

Install only the matching package and only if its checksum passes. The helper should identify LibPFS3 0.20.0-dev1. DOpen includes its own FUSE helper; a separate LibPFS3 package is not required for mounting. HDF creation, partition inspection and structural verification are included in **Amiga drives**. **Games & demos** embeds WHDGet. See [DOpen 2.0](DOPEN-2.0.md) for access and resize limitations.

### Build from source

```sh
git clone --branch dev/2.0-dev11-context-lha https://github.com/das-portal/DOpen.git
cd DOpen
sudo apt install git build-essential dpkg-dev meson ninja-build libgtk-4-dev libfuse3-dev pkg-config python3 fuse3
./build.sh
./build/dopen
```

To build a local DEB, run `bash package-deb.sh` from the repository root. Packages are placed in `dist/`; install separately with `sudo apt install ./dist/dopen_*.deb` after testing (select the one matching package).

Optional features use other tools. For example, install `rsync` for Sync Preview, available LHA/ZIP/7-Zip/libarchive command-line tools for archive operations, and `ffmpeg`, `zenity` or `libnotify-bin` for relevant custom buttons. Package names vary by distribution. Cloud requires a current official rclone and FUSE. Review `install-dependencies.sh` before running it: it installs optional packages, removes an older distro rclone if present, and runs the official rclone installation script with sudo. It is not required for a minimal DOpen build and does not remove your rclone configuration.

## Everyday use

1. Open folders in both listers. Click to choose the active source, then click individual rows to toggle selection.
2. Copy with Ctrl+C; Move with Ctrl+Shift+M. Right-click a bank button to invoke its alternate command, and hover to see its shortcut.
3. Double-click to open a file, drawer or supported archive. Space switches the source and Enter focuses the path field. Alt+Left/Right navigates previous/next directory.
4. Use Configure (F10) to edit shortcuts and reorder or create button banks. Arrow keys scroll without changing selection.
5. Supported built-in operations retain three levels of session Undo; this is not a permanent backup. Ctrl-drag copies; Ctrl+Shift-drag requests a move.

DOpen supports Copy, Move, Rename, Trash, Duplicate, Link, New File and New Dir; selection tools, recursive filename search, checksums, binary comparison and image thumbnails. Workbench `.info` files are visible, with icon previews and ToolTypes editing; `.uaem` metadata companions are handled transparently during supported file operations.

## Working with Amiga HDFs

1. Stop AmiKit/Amiberry and all other users of the image, even for read-only browsing. Make a verified independent backup first or work on a disposable copy.
2. Select the HDF. Open **Image Actions** to choose its RDB partition, **Read-only** or **Read & write**, and the target lister. On a writable single-partition HDF, ordinary double-click browsing can mount writable automatically; use Image Actions for deliberate read-only access.
3. Browse the mounted drive just like a folder. Select files in the other lister and copy them across, including any required Amiga companions. For a new HDF, create it first in AmiDisk Toolbox.
4. Close any programs accessing the volume and eject its temporary drive in DOpen before changing access/partition or starting the emulator. Do not delete the active mount directory. If browsing a mount owned by AmiDisk or another tool, navigate to its Linux mount folder and unmount using the tool that owns it.

DOpen 2.0-dev6 is based on the qualified [LibPFS3 GTK4 backend commit](https://github.com/das-portal/LibPFS3/commit/4c16897793c22fa4dcd8fa3d977c0a0227e6f74d) with AmiKit PFS3AIO 26.0 handlers and supports Classic PFS1, Large-file PFS2, Indexed PFS3, and Indexed PFS3 + large files. Native indexing is experimental; modified directories are repacked for the compatible native handler to reindex, not accelerated by a Linux B-tree.

**No automatic full HDF backups** are made by this build. Writable mounts retain the transaction recovery journal (`.pfs3-undo` beside the image); DOpen's normal Undo and metadata backups remain separate. A nonempty journal means recovery may be required. Do not remove it, rename/move the image or start the emulator. Close all image users and use the matching LibPFS3 `pfs3rw recover IMAGE` on the original image in place, then verify every partition with AmiDisk Toolbox or both checkers and compare expected file contents. See [PFS3 mounting](PFS3-MOUNTING.md) and the [LibPFS3 user guide](https://github.com/das-portal/LibPFS3/tree/dev/0.20-amidisk-gtk4-pfs3aio26). Generic ISO/IMG and ADF mounting are not supported.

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

Direct archive commands are also available via keyboard shortcuts.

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

The compact Files bank retains six classic command buttons per row, followed
by two rows of eight scripted slots in a contrasting shade. The status strip
contains the bank selector and HDF management shortcut. Open **Settings →
Configure scripted buttons…** or right-click a scripted button to edit its label,
enabled state and command. The searchable script library includes categorized
examples, program availability, copy and insert actions. Inserting affects the
draft only; Save applies changes. The original cookbook opens as selectable text
within the editor. Legacy shell commands remain unchanged.
Click an enabled button to run it, or drag one scripted button onto another to
swap their positions. Blank or disabled buttons open the editor instead.

Script settings are stored in `~/.config/dopen/scripts.ini`. On first use DOpen
restores editable slots from the old `buttons.ini` in their saved order. Both that
file and the newer `workflow.ini` classic bank/shortcut configuration remain intact.
The built-in scripts use optional Linux tools such as sha256sum, ffmpeg, zenity
and notify-send; external commands are not covered by Undo.

### Macro placeholders

```text
%f  First selected file or directory, shell-quoted
%F  All selected items, each shell-quoted
%d  Active lister directory, shell-quoted
%D  Opposite lister directory, shell-quoted
%n  First selected item's filename, shell-quoted
%%  Literal percent sign
```

External shell commands are outside DOpen's Undo system. Use trusted recipes only; preview or confirm destructive operations. See [the custom-button cookbook](CUSTOM-BUTTON-MACROS.txt) for examples and [Amiga protection bits](PROTECTION_BITS.md) for the metadata reference.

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
rclone copyto "Remote:path/to/test-file" "$HOME/Downloads/dopen-test-copy" -vv
```

## Keyboard shortcuts

These are the implemented lister shortcuts in this build. When editing text, normal text-entry behavior may take priority.

| Shortcut | Action |
|---|---|
| Ctrl+C / Ctrl+M | Copy / Move selection to opposite lister |
| Ctrl+Z | Undo supported built-in operation |
| F2 | Rename |
| Delete or Ctrl+D | Delete (local Trash where supported; confirmation for non-trashable items) |
| Ctrl+Shift+D | Duplicate |
| Ctrl+Shift+N / Ctrl+N | New Dir / New File |
| Ctrl+L | Create symbolic link |
| Hold Ctrl | Reveal alternate toolbar bank |
| Enter / Ctrl+Enter | Open selected item / open selected directory opposite |
| Alt+Up | Go up |
| Alt+Left / Alt+Right | Focus left / right lister |
| Ctrl+Tab | Swap the lister locations |
| Ctrl+G | Focus active address bar |
| Ctrl+A / Ctrl+Shift+A | Select all / select none |
| Ctrl+I | Invert selection |
| Ctrl+H | Toggle hidden files |
| Ctrl+Shift+S | Sync Preview |
| Ctrl+Shift+C | Compare selected files |
| Ctrl+K | Checksum |
| Ctrl+F | Search |
| F3 / Alt+T | Amiga protection / ToolTypes |
| F4 | Edit |
| Alt+Enter | Information |
| Ctrl+Shift+O | Open With |
| Ctrl+E | Execute |
| Ctrl+T | Terminal |
| Ctrl+Shift+E / Alt+Shift+E | Extract here / extract |
| Ctrl+Shift+L / Ctrl+Shift+Z | Create LHA / ZIP |
| Ctrl+Shift+T / Ctrl+Shift+I | Test archive / archive information |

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
  temporary read-only view. On-demand archive member access is not implemented.
- Password-protected archives should be extracted through Archive Actions; the
  direct double-click view does not yet ask for a password.
- Generic ISO/IMG and ADF mounting are not included.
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

## Beta testing and troubleshooting

The tested build is [1.0.2-dev4, commit aaadcb8](https://github.com/das-portal/DOpen/commit/aaadcb89be522ca311f90f2fb13e6b12c17c9bda). [GitHub CI](https://github.com/das-portal/DOpen/actions/runs/52580839936) passed all four jobs: mounted regression tests across all four profiles with independent verification, operations regressions, and Ubuntu x64 / Debian x64 / Debian ARM64 build-and-install smoke tests. This is not proof of compatibility with every existing Amiga image or of all desktop features on every system.

- Test with a disposable folder tree and HDF first. Copy to and from both panes, compare checksums, try conflicts and Undo; close the mount, verify the HDF and check native emulator access.
- Try fresh and existing settings without deleting your originals. The package preserves an existing custom button layout.
- If a mount will not start, confirm FUSE is available and the image is not open elsewhere; check permissions and pending journals. Never bypass the journal or mount concurrently.
- When reporting a problem, include OS/version/architecture, DOpen and `dopen-pfs3fs --version`, exact steps, error messages, and (for Cloud) `rclone version`. For HDF issues include profile and partition index. Use a disposable reproduction, not your personal images or credentials.

## For developers / forks

- `src/main.c`: GTK interface, commands and shortcut bindings; `src/lister.c`: lister behavior; `src/operations.c`: file operations; `src/drives.c` and `src/cloud.c`: named locations and cloud.
- `src/amiga_bridge.c`: Amiga metadata; `src/pfs3_mount.c`: mount lifecycle; `src/pfs3fs.c` and `vendor/libpfs3/`: bundled production helper and core, kept in sync with the pinned LibPFS3 commit.
- `tests/integration.c`, `tests/operations_regression.c` and `test-writable-mount-low-stack.sh` cover key GUI operations and mount behavior. Follow [the CI workflow](.github/workflows/linux.yml) for repeatable local regression commands. [Audit notes](AUDIT-1.0.2.md) and [changelog](CHANGELOG.md) record prior development decisions; older test documents apply to their named versions.
- Fork the repository and develop independently; keep regression tests reproducible and preserve required third-party notices. If updating LibPFS3, pin the exact qualified revision and confirm both the core and the FUSE helper match it; test all four formats and interrupted-write recovery before using valuable images.

## Licence

DOpen is distributed under GPL-3.0-or-later; see [COPYING](COPYING). The bundled LibPFS3 code carries the original PFS3 licence and attribution in [vendor/libpfs3](vendor/libpfs3/NOTICE). This product includes software developed by Michiel Pelt. Retain the applicable notices in forks and releases.

Dev6 includes a tracked native DateStamp extension; its qualification is independent of the original dev4/dev5 backend tests. See [DOpen 2.0](DOPEN-2.0.md).
