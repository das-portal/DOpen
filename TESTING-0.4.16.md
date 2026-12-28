# DOpen 0.4.16 test points

1. Existing custom buttons labelled `Create SHA256` and `Verify SHA256` are migrated on first launch.
2. Select `binme.txt`, press Create SHA256, and confirm `binme-SHA.txt` is created without overwriting another file's checksum.
3. Select `binme-SHA.txt`, press Verify SHA256, and confirm a result window appears.
4. Drag a file from one lister to blank space in the other lister; it should copy to the displayed drawer without crashing.
5. Drag a file over a drawer row in the opposite lister; the row should highlight and the file should copy inside that drawer.
