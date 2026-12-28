# DOpen 1.0.1 HDF transfer-fix test

Use a disposable writable copy of an HDF and the **Test copy — skip backup**
option.

1. Mount the copied HDF writable.
2. Select a drawer in the HDF and press **Move** with a normal Linux directory
   open in the opposite lister.
3. Confirm the complete drawer exists on Linux and no
   `Can't recursively copy directory` error appears.
4. Press **Undo** and confirm the drawer returns to the HDF.
5. Move it to Linux again and compare the contents before further testing.
6. In the HDF, select an expendable file or drawer and press **Trash**.
7. Confirm it appears in `Trash:` and that **Restore** returns it to its original
   HDF path.

If Trash reports a genuine live name collision, DOpen must stop and report it.
It must not permanently delete the selected HDF object.
