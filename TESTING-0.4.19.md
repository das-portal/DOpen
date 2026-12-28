# Directory Open 0.4.19 drag-and-drop test

1. Drag a unique file from the left lister to the right lister.
2. Without restarting DOpen, drag a different unique file from right to left.
3. Drag a file into the opposite lister where a file with the same name already exists.
4. Confirm the conflict dialogue appears without a crash. Test Keep Both, Skip and Cancel.
5. Repeat both directions and drop once onto empty lister space and once onto a drawer row.

Expected: no `gtk_drop_begin_event` assertion. File operations and conflict dialogues begin only after GTK has completed the drop event.
