# DOpen 0.6.0 test checklist

Test once with the existing DOpen configuration and once with a temporarily
renamed `~/.config/dopen/buttons.ini`. Do not delete the original settings.

## Build

```bash
unzip dopen-0.6.0.zip
cd dopen-0.6.0
./build.sh
./build/dopen
```

## New Directory

1. Create a directory in the active lister.
2. Confirm it appears, becomes selected and can be entered.
3. Undo immediately and confirm the empty directory is removed.
4. Create another directory, place a file inside it, then try Undo. Confirm
   DOpen does not silently remove a non-empty directory.
5. Try a duplicate name, a read-only destination and an invalid name. Record
   the complete error requester text.

## Filename navigation regression

1. Focus either lister and type `xyz` quickly.
2. Confirm DOpen searches the complete prefix rather than jumping separately to
   X, Y and Z.
3. Check Backspace, Escape, timeout reset and case-insensitive matching.
4. Confirm typing in an address or requester field behaves normally.

## Open here / open opposite

1. Double-click a directory and confirm it opens in the active lister.
2. Right-click a directory and confirm it opens in the opposite lister without
   showing a context menu.
3. Confirm the active lister does not unexpectedly change.
4. Right-click an ordinary file and confirm it does not launch an unintended
   operation.
5. Repeat with an existing LHA drawer view.

## Ctrl alternate bank

1. Hold either Ctrl key and confirm built-in button labels change immediately.
2. Release Ctrl and confirm the normal labels return immediately.
3. Click several safe alternate actions while holding Ctrl.
4. Confirm custom button labels and commands do not change.
5. Alt-tab away while Ctrl is held and confirm the normal bank is restored.
6. Check tooltips describe the Ctrl alternate.
7. Confirm normal keyboard shortcuts such as Ctrl+C and Ctrl+Z still work.

## Saved button migration

1. Start with an unmodified 0.5.x button layout. Confirm the old archive row is
   migrated to Archive, Search, Refresh, Undo, Info, Terminal, Restore and Open
   With.
2. Confirm custom buttons remain unchanged.
3. Confirm a deliberately rearranged/customised archive group is not forcibly
   overwritten.
4. Start with no `buttons.ini` and confirm the fresh defaults match the package.

## Archive Actions requester

1. Select ordinary files and press Archive. Confirm Create Archive is the
   likely/default action.
2. Select an archive and press Archive. Confirm Extract Archive is the likely
   action.
3. Confirm Test Archive and Archive Information enable only when applicable.
4. Cancel every requester and confirm no filesystem changes occur.

## Create Archive

Test LHA, ZIP, 7Z and TAR.GZ where the required command-line tools are installed.

1. Create an archive in the current lister.
2. Create one in the opposite lister.
3. Choose a different destination folder.
4. Test Store, Fast, Normal and Maximum compression where supported.
5. Test a password-protected ZIP and 7Z.
6. Test encrypted filenames for 7Z.
7. Test split volumes using a small size.
8. Enable Test after creation and confirm failures are reported.
9. Confirm passwords are blank when reopening the requester.
10. Confirm unsupported controls disable when LHA or TAR.GZ is selected.
11. Confirm an existing archive is not overwritten silently.

## Extract Archive

1. Extract to the opposite lister.
2. Extract to the current lister.
3. Extract to a chosen destination.
4. Test with the containing-folder option enabled and disabled.
5. Select several archives and confirm each receives its own folder when the
   option is enabled.
6. Test a password-protected archive.
7. Trigger filename conflicts and test Replace, Keep Both, Skip and Cancel.
8. Undo a completed extraction and verify only files created by that operation
   are removed.

## Regression checks

- Copy, Move, Rename, Trash, Duplicate and Link.
- Drag-and-drop between listers.
- Undo for existing supported operations.
- Search, checksum, compare, Info, Open With and Terminal.
- Cloud listing/copy behaviour where configured.
- LHA read-only drawer browsing.
- Window, column, drive and button settings persist after restart.

When reporting a fault include the exact steps, terminal output, selected files,
destination path, archive format and installed archiver versions.
