# DOpen 0.4.15 testing

## Per-file SHA manifest

1. Select `binme.txt`.
2. Run `Create SHA256`.
3. Confirm `binme-SHA.txt` appears in the same drawer.
4. Open it and confirm the line names `binme.txt`.

## Verification

1. Select `binme-SHA.txt`.
2. Run `Verify SHA256`.
3. Confirm a Zenity results window reports `binme.txt: OK`.
4. Alter `binme.txt` and run Verify again; confirm it reports failure.

Dependencies: GNU `sha256sum` (coreutils) and `zenity`. No terminal emulator is required.
