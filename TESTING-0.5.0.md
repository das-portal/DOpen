# DOpen 0.5.0 focused testing

1. Build and launch on Raspberry Pi OS Trixie.
2. Confirm Trash is in the Drives header and no longer in the title bar.
3. Drag local assigns up and down; restart and confirm order persists.
4. Confirm Cloud remotes still open and remain below local assigns.
5. Copy a large local file and confirm the transfer window updates.
6. Cancel a large copy and confirm DOpen reports cancellation without crashing.
7. Move a large file and confirm the source disappears only after success.
8. Repeat using lister drag-and-drop.
9. Test local to OneDrive and OneDrive to local after installing current upstream rclone.
10. Regression-test sorting, assign editing, Undo, Cloud navigation and Sync Preview.
