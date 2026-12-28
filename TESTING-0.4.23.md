# Directory Open 0.4.23 cloud testing

Historical 0.4.23 Cloud tests are retained for regression reference. On current builds, do not install Debian's old rclone package. Use the supplied dependency installer:

```bash
./install-dependencies.sh
```

## Sort regression

1. Set the left lister to Date — newest first.
2. Set the right lister to Name Z–A.
3. Navigate both listers into several directories and back again.
4. Toggle Show hidden files.
5. Confirm each lister keeps its own selected sort.

## Cloud account configuration

1. Press the settings button beside `Cloud:`.
2. Choose Configure Accounts.
3. Add an rclone remote. Multiple remotes and multiple accounts from one provider should be accepted.
4. Exit rclone setup and confirm the account list refreshes.
5. Reopen the manager and use Refresh if the terminal does not remain attached until setup exits.

## Cloud browsing

1. Select a configured remote under Cloud.
2. Confirm the active lister opens the remote root.
3. Confirm the address field displays `Cloud:RemoteName`, not the private cache path.
4. Open subdirectories and use Back and Up.
5. Confirm Up stops at the remote root.
6. Test Name, Date, Size and Type sorting in the cloud lister.
7. Open a remote folder containing images and confirm it lists promptly without downloading thumbnails.

## Transfers

Test all four combinations:

- local to local: drag should Move
- local to cloud: drag should Copy
- cloud to local: drag should Copy
- cloud to cloud: drag should Copy

For each combination, test blank-space drops, directory-row drops, same-name conflicts,
Keep Both, Replace, Skip and Cancel. Explicit Copy and Move buttons should retain their
normal meanings regardless of backend.

## File operations in Cloud

Test New Dir, New File, Rename, Duplicate, Open, Edit, Make ZIP and extraction. Provider
limitations may make Link or permission operations fail cleanly. Press Trash on a cloud
item and confirm the permanent-delete warning appears. Cancel first, then test deletion
with a disposable file. Cloud deletion must not appear in Undo.

## Shutdown

1. Open a cloud account and transfer a small disposable file.
2. Close Directory Open after the transfer completes.
3. Confirm the cloud mount no longer appears under `mount` or `/proc/self/mountinfo`.
4. Relaunch Directory Open and confirm the account can be mounted and opened again.

When reporting a failure, launch `./build/dopen` in a terminal and include all terminal
output plus the rclone version from `rclone version`.
