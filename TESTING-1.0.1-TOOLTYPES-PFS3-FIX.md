# DOpen 1.0.1 — PFS3 ToolTypes save regression test

Use a disposable writable HDF copy.

Before launching a source build, confirm an older installed helper cannot mask
the bundled fix:

```sh
command -v dopen-icon-helper || true
```

1. Mount the PFS3 partition writable with **Test copy — skip backup** enabled.
2. Select a real Amiga `.info` file and open **ToolTypes**.
3. Add or change one harmless ToolType and save.
4. Reopen **ToolTypes** and confirm the edited value is present.
5. Confirm `<name>.info.dopen-backup` exists beside the icon.
6. Eject the HDF, mount it again, and confirm the value is still present.

Expected result: saving completes without `Function not implemented`, no
temporary `<name>.info.*` file is left behind, and the backup contains the
pre-edit icon data.

For source-tree runs, DOpen must resolve `../tools/dopen-icon-helper` relative
to `build/dopen` before consulting `PATH`.
