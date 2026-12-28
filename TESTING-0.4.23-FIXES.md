# DOpen 0.4.23 test fixes

This source includes three post-test corrections:

1. Missing `mark_active()` forward declaration fixed.
2. Right-click no longer opens a directory in the opposite lister.
3. Cloud listing requests only name, display name, file type, size, modified time and hidden state. It does not request remote icon/content-type metadata or probe Amiga companions while displaying a Cloud directory.

## Retest

- Clean build on Raspberry Pi OS Trixie arm64.
- Open the OneDrive root and record load time.
- Enter Pictures and record load time.
- Return to the OneDrive root and record load time.
- Confirm right-clicking files, drawers and blank lister space performs no action and does not change directory.
- Confirm double-click still opens drawers normally.
- Confirm the existing Open in Opposite command/shortcut still works.
- Confirm local image thumbnails and Amiga `.info` previews still work.
- Confirm Cloud images show a generic icon and an Image type label without thumbnail downloads.

## Cloud download fix

- Cloud-to-local Copy and drag/drop no longer request `G_FILE_COPY_ALL_METADATA`
  through the rclone/FUSE mount.
- Normal local-to-local copies continue preserving supported metadata.
- Test file and recursive directory downloads using both Copy and drag/drop.
