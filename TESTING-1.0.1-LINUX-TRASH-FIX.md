# DOpen 1.0.1 Linux Trash regression test

Use a disposable writable HDF copy and select **Test copy — skip backup**.

## Move button into an open Trash lister

1. Open the writable PFS3 HDF in one lister and `Trash:` in the other.
2. Select one expendable file in the HDF and press **Move**.
3. Confirm the file disappears from the HDF and appears in `Trash:`.
4. Press **Undo** and confirm it returns to its exact HDF path.

## Drawer and Restore

1. Move an expendable drawer containing files from the HDF to `Trash:`.
2. Confirm the complete drawer appears in `Trash:`.
3. Select it in `Trash:` and press **Restore**.
4. Confirm the complete drawer returns to the HDF.

## Trash command and sidecar

1. Select an HDF file that has a `.uaem` sidecar and press **Trash**.
2. Confirm the Workbench object moves to Trash without a `.trashinfo` collision.
3. Undo the operation and confirm both the primary file and sidecar return.

## Safety checks

- Copying into `Trash:` must be refused with a clear message.
- A failed Trash operation must never permanently delete the source.
- Normal HDF-to-Linux file and drawer moves must continue to work.
- Eject the HDF cleanly after the tests and audit it before using the original.
