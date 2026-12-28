# DOpen 0.6.1 test checklist

## Build

```bash
unzip dopen-0.6.1.zip
cd dopen-0.6.1
./build.sh
./build/dopen
```

Keep the terminal visible while testing and record any output shown after a failed action.

## Archive double-click

Test at least one unencrypted archive of each available type:

- LHA/LZH
- ZIP
- 7Z
- TAR.GZ or TAR

For each archive:

1. Double-click it in the left lister.
2. Confirm its contents replace the left lister rather than opening Ark, File Roller or another Linux application.
3. Confirm the path begins with the archive filename, such as `test.zip:`.
4. Enter a directory inside the archive and use Up to return.
5. Use Up at the archive root and confirm DOpen returns to the archive's parent directory.
6. Repeat in the right lister.

## Archive right-click

1. Place an archive in the left lister.
2. Right-click it once.
3. Confirm the archive opens in the right lister.
4. Confirm no context menu appears and the left lister remains unchanged.
5. Repeat from right to left.

## Archive Actions while browsing

1. Open an archive in either lister.
2. Press **Archive Actions** without selecting an archive row inside the view.
3. Confirm the requester states that actions apply to the original archive.
4. Confirm Extract Archive, Test Archive and Archive Information are enabled.
5. Confirm Create Archive is disabled while the read-only archive view is active.
6. Choose Archive Information and confirm it lists the original container.
7. Reopen Archive Actions and test extraction to the opposite writable lister.

## Button label and Ctrl bank

1. Confirm the normal built-in button reads **Archive Actions**.
2. Hold Ctrl and confirm the visible alternate bank appears immediately.
3. Confirm Move changes to **Open Opposite**, not Copy.
4. Confirm Duplicate changes to **Link**, not Copy.
5. Confirm Copy changes to Duplicate only once and no other built-in alternate button is labelled Copy.
6. Release Ctrl and confirm the original bank returns.
7. Confirm custom buttons and their positions remain unchanged.

## Regression checks

- New Dir creates a directory directly in the active lister.
- Undo removes a newly created directory only while it remains empty.
- Typing a multi-character filename prefix still performs buffered navigation.
- Double-clicking an ordinary file still opens its default application.
- Double-clicking a directory still opens it in the active lister.
- Right-clicking a directory still opens it in the opposite lister.
- Create Archive and Extract Archive requesters still work outside archive views.

## Known interim limits

- Browsing extracts the complete archive to a private temporary directory.
- Password-protected archives do not yet present a password prompt on double-click; use Archive Actions > Extract Archive.
- Generic indexed/on-demand archive browsing is planned for 0.7.x.
- ISO/IMG and ADF/HDF are not part of this build.
