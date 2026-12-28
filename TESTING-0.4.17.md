# DOpen 0.4.17 test points

1. Drag one file from the left lister to blank space in the right lister.
2. Drag several selected files between listers.
3. Drag a file onto a drawer row in the opposite lister.
4. Start a drag and cancel it with Escape.
5. Attempt a same-lister drag; it should do nothing and must not crash.
6. Repeat transfers in both directions several times.
7. Confirm no `gtk_drop_begin_event` assertion or `standard::symlink-target` critical appears.
