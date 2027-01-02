# Dev7 application review
Based on Dot's 1 January 2027 full-interface review of dev6. The qualified
LibPFS3 '26 source, native DateStamp extension, bundled handlers and FUSE
helper are unchanged. CI builds them as package components only; no
filesystem torture, profile, checker or mounted-HDF backend tests run here.

- Filter is per-lister and separate from display filtering. Use #? (or *),
  ?, (one|two), or apostrophe escapes. Unsupported syntax fails closed.
  Filtered transfers act on matching leaves of selected drawers and their
  paired .uaem metadata, preserving source drawers and all excluded files.
  Matching destination subdrawers merge; a file/link at a required drawer
  is an error, never a whole-drawer replacement. Fit/Sizes use the same
  matching leaves. Filtered Protect/DateStamp/Comment use the same leaf scope.
  Hunt/Search search selected items when selected, otherwise the current drawer.
- Batch named operations show per-item names and preview placeholders
  {name}, {stem}, {ext} (including dot), {n}. Names are captured
  against the original source and destination, with collision validation
  before writes. Existing conflict dialogs still apply. Partial operations
  retain undo records; cyclic/overlapping selected-source renames are rejected.
- Selection painting, entry/lister focus and opposite-pane drop targeting
  are revised; X11 input regression exercises focus and paint/deselect.
- Cloud cache namespace requires a registered live mount identity. Move
  uses copy-then-remove with both ends checked before deletion; stale mount
  listers are invalidated. Mount identity checks narrow disconnection races
  but do not make remote uploads transactional or eliminate syscall races.
  Real provider/network-loss behaviour remains a separate acceptance gate.
- TAR browsing/extraction uses a bounded safe compound TAR reader rather
  than one-layer 7-Zip decompression. Reject links, special members, path
  traversal, duplicate paths and >100000 entries / 4 GiB payload.
- Delete requires confirmation by default; opt-out lasts for the session.
  Trash undo can recover a unique central freedesktop Trash record without
  GVFS, refusing occupied originals and ambiguous records.
- Wizard explicitly registers the installed GI Cairo converter.
