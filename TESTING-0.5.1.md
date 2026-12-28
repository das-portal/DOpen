# DOpen 0.5.1 testing

## Buffered filename navigation

1. Click inside either lister to make it active.
2. Open a directory containing filenames such as `xylophone.txt`, `xyz.txt` and `xyz-folder`.
3. Type `xyz` without pausing for more than 1.2 seconds between keys.
4. Confirm DOpen selects the first displayed filename beginning with `xyz`.
5. Confirm the selected row is placed at the top of the visible lister, except near the end where the scrollbar cannot move further.
6. Confirm matching ignores case.
7. Press Backspace while the buffer is active and confirm it searches using the shortened prefix.
8. Press Escape and confirm the next printable key begins a new search.
9. Pause for more than 1.2 seconds, then type another character and confirm it begins a new search.
10. Focus the path field and type normally; confirm type-ahead does not intercept the text.
11. Switch to the opposite lister and confirm its search buffer is independent.
