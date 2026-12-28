# Directory Open 0.4.10 test checklist

Use disposable files and drawers for this pass. Keep a terminal open in the test directory so external changes can be made without using Directory Open.

## 1. Build and startup

- Remove the old build directory and compile from clean source.
- Start Directory Open from a terminal and note any GTK warnings, crashes or repeated error output.
- Confirm the title/About version is 0.4.10.
- Confirm the visible button says **Trash**, there is no **View** button and there are no manual Refresh buttons.

## 2. Automatic refresh

- Create a file externally in the left lister directory; it should appear without pressing anything.
- Delete or rename it externally; the lister should update automatically.
- Trash a file from Directory Open while the other lister shows `Trash:`; it should appear there automatically.
- Copy or move between listers; both source and destination should update.
- Confirm refreshes do not loop continuously or cause obvious repeated flicker.

## 3. Dialogues

- Choose New File, enter a name and press Enter; the file should be created.
- Repeat using the OK button.
- Repeat both tests for New Drawer.
- Confirm Cancel and Escape create nothing.

## 4. Three-step Undo

Test each operation separately, then test mixed operations.

- Trash three files one at a time. Press Ctrl+Z three times and confirm newest-first restoration.
- Trash several selected files together. One Ctrl+Z should restore the complete group.
- Copy, Move, Rename, New File, New Drawer, Duplicate and Link; Ctrl+Z should reverse each command.
- Perform three different commands and undo all three newest-first.
- Perform four commands; only the newest three should remain undoable.
- Undo must refuse rather than overwrite when another item occupies the original path.
- Modify a copied or extracted item before Undo; Undo must refuse to remove it if the safety signature no longer matches.
- Close and reopen Directory Open; the previous session must have no Undo history.

## 5. Conflict handling

Exercise Copy, Move, Rename, New File, New Drawer, Link and direct archive extraction against existing names.

- Confirm no operation overwrites silently.
- **Keep Both** should produce `name-1.ext`, then `name-2.ext`.
- A conflict with `name-3.ext` should create `name-4.ext`, not `name-3-1.ext`.
- `archive.tar.gz` should become `archive-1.tar.gz`.
- Drawers should become `Drawer-1`, `Drawer-2`.
- **Replace** should replace the target, and Undo should restore the previous target where safe.
- **Skip** should leave the conflicting target untouched and continue the rest of a multi-file command.
- **Cancel** should stop the remaining command without undoing items already completed.
- **Apply to all conflicts** should use the selected answer for later conflicts in that command.
- Test conflicts where source and target have the same size but different content, and different sizes.

## 6. Archive extraction and Undo

- Extract an LHA and ZIP with **Ensure containing folder** enabled.
- Confirm a conflict creates `Archive-1`, then `Archive-2`.
- Undo should remove the newly created containing drawer only while its contents remain unchanged.
- Extract directly into a directory containing conflicting names and test Replace, Keep Both, Skip, Cancel and Apply to all.
- Replace an existing extracted file, then Undo; the original file should be restored.
- Modify an extracted file before Undo; unsafe deletion should be refused.
- Confirm `.uaem` entries do not appear as duplicate visible extracted files when their primary file is present.

## 7. Amiga Protect

Use a host-directory Amiberry drive with metadata support enabled.

- Select a regular file and open Protect with F3 and the button.
- Toggle S, P, A, R, W, E and D; reopen the dialogue and confirm the values persist.
- Inspect the adjacent hidden `filename.uaem` in a terminal and confirm its HSPARWED field changes.
- Confirm `.uaem` is not shown in Directory Open.
- Toggle Linux-facing R/W/E and check the owner's mode bits with `stat` or `ls -l`.
- Confirm toggling Amiga Script does not set Linux setuid.
- Copy and move the primary file; its `.uaem` sidecar should follow it.
- Copy/move a batch containing both ordinary files and protected files; no standalone sidecar should appear in the lister.
- Test a drawer and confirm its metadata is stored without trying to map drawer permissions.
- Put a test `_UAEFSDB.___` in a disposable directory; Protect should refuse clearly rather than write competing `.uaem` data.
- Verify the protected file from AmigaOS with `LIST` or `PROTECT`.

## 8. Regression pass

- Open, Open With, Edit, Execute, Terminal, Information, Print and ToolTypes.
- Select All, Select None, Invert, Ctrl-click and Shift-click selection.
- Drag/drop between listers, including a name conflict.
- Search, checksum and compare.
- Make/Test/List/Extract LHA and ZIP.
- Add/remove drives, open Trash and empty Trash after confirmation.
- Toggle hidden files, light/dark appearance and text size; restart to check persistence.

## 0.4.10 preview and metadata checks

- Put a JPEG or PNG beside its matching `.info` file.
- Confirm the image row shows a thumbnail of the actual image.
- Confirm the `.info` row still shows the rendered Amiga icon.
- With hidden files disabled, confirm `.uaem` sidecars are hidden.
- Enable **Show Hidden Files** and confirm `.uaem` sidecars become visible.

## Image thumbnail line-height regression

1. Open a directory containing small and very large JPEG/PNG images.
2. Confirm every image preview remains within the normal lister row height.
3. Confirm no row expands to the source image's real dimensions.
4. Toggle Show Hidden Files and confirm `.uaem` files appear only while it is enabled.

## 0.4.10 navigation checks

- Open a folder, then select another drive such as Trash.
- Confirm the Back button (left of Up) returns to the previous folder.
- Confirm the title bar and heading both show Directory Open 0.4.10.
