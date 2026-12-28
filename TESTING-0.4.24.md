# Directory Open 0.4.24 test plan

This is the feature-validation build before the planned 0.5.0 release candidate.
Use disposable files for all operation and Cloud tests.

## 1. Clean dependency and build test

On Raspberry Pi OS Trixie arm64:

```bash
cd ~/Documents/dopen-0.4.24
chmod +x install-dependencies.sh build.sh
./install-dependencies.sh
rclone version
rm -rf build
./build.sh
./build/dopen
```

Confirm:

- the distro rclone package is removed if it was installed
- `rclone version` no longer reports the old `v1.60.1-DEV` build
- Meson reports project version 0.4.24
- the application title is Directory Open 0.4.24
- there are no C compilation errors

The GTK accessibility-bus warning on a desktop without `org.a11y.Bus` is not a
DOpen build failure.

## 2. 0.4.23 regression gate

- Sort both listers differently and navigate several directories.
- Confirm sort choices remain independent.
- Open OneDrive and confirm root/subdirectory listings are fast.
- Upload a disposable file by Copy and drag/drop.
- Download it by Copy and drag/drop.
- Test a small directory in both directions.
- Confirm right-clicking a normal lister row no longer opens it in the opposite lister.
- Confirm Ctrl+Enter still opens a selected directory in the opposite lister.

## 3. Named-location editing

1. Add `/` as a drive/named location.
2. Confirm its suggested name is `Root`, not `.` or `./`.
3. Select it and press the pencil button.
4. Rename it to `System` without changing `/`.
5. Confirm `System:` opens `/` and the filesystem itself was not renamed.
6. Edit its target to another existing local directory.
7. Confirm the alias now opens the new target.
8. Try a duplicate alias name and a nonexistent target; both must fail safely.
9. Restart DOpen and confirm the edited name and target persist.

## 4. GTK bookmarks

Back up the existing GTK bookmark file first if it matters:

```bash
cp -a ~/.config/gtk-3.0/bookmarks ~/.config/gtk-3.0/bookmarks.before-dopen-test 2>/dev/null || true
```

Test:

- Highlight one directory and press Bookmark or Ctrl+B; that selected directory is added.
- The fixed Bookmark button does the same.
- Adding a duplicate produces a clear error and does not duplicate the line.
- Sidebar plus can browse for and add another folder.
- A bookmark opens in the active lister.
- Pencil renames only the visible bookmark label.
- Minus removes the selected bookmark.
- Restart preserves bookmarks.
- Add/remove a bookmark in Nemo or edit the GTK bookmark file externally and
  confirm DOpen reloads the list without restarting.
- A Cloud or Trash lister refuses Bookmark cleanly because 0.4.24 bookmarks local
  directories only.

## 5. Lister status

For both listers independently:

- Confirm `dirs` and `files` totals match the visible directory.
- Select one file and confirm selected count and IEC size.
- Select several files and confirm their sizes are added.
- Include a directory in the selection; its contents must not be recursively counted.
- Confirm local free space is shown.
- Confirm Cloud does not pause while trying to query free space.
- Perform a built-in operation and confirm its temporary message returns to the
  normal summary after roughly four seconds.
- Navigate during a temporary message and confirm status remains correct and no
  stale timer changes the new directory's summary.

## 6. Button-bank migration

Test first with the existing `~/.config/dopen/buttons.ini`:

- Former fixed Protect position now shows Sync Preview.
- Former fixed ToolTypes position now shows Bookmark.
- Protect and ToolTypes appear only in empty custom slots.
- Existing occupied custom slots remain unchanged.
- Right-click Protect/ToolTypes and confirm they are editable/removable.
- Protect runs the internal protection dialog.
- ToolTypes runs the internal Amiga icon-information dialog.
- F3 and Alt+T still run Protect and ToolTypes even after their custom buttons
  are removed.

Then temporarily rename `buttons.ini` and test a fresh default bank. Confirm all
six defaults appear: SHA create/verify, FLAC, MP3, Protect and ToolTypes.

## 7. Sync Preview

Prepare different disposable local directories in the two listers.

- Put a file only in the active/source side.
- Put a file only in the opposite/destination side.
- Put a same-named but changed file on both sides.
- Run Sync Preview and confirm the window identifies the direction correctly.
- Confirm destination-only entries are marked `*deleting`.
- Confirm no file is copied, replaced or deleted.
- Reverse the active lister and confirm the proposed direction reverses.
- Press Ctrl+Shift+S and confirm it matches the button.
- Try identical paths; DOpen must refuse.
- Try Cloud and LHA drawer views; DOpen must refuse cleanly.
- Temporarily hide/remove rsync and confirm the missing-tool message is clear.

## 8. Core regression

Retest at least:

- Copy, Move, Rename, Trash and Undo
- Replace, Keep Both, Skip and Cancel
- local drag/drop Move
- `.uaem` companion movement
- `.info` visibility and ToolTypes
- LHA listing/extraction
- search and checksum buttons
- custom-button editing and drag-reorder
- application exit after Cloud use

## Report

Include terminal output, exact steps and:

```bash
rclone version
meson --version
pkg-config --modversion gtk4
uname -m
```
