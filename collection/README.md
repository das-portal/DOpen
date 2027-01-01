# WHDGet collection workspace for DOpen

The native GTK4 WHDGet collection manager is integrated through a versioned
widget interface. Its C core, catalogue, filters, verification, archive
management, drive exporter and original tests are maintained here as part
of the combined DOpen program. The user-authorized source import does not
include the original repository history or game archives.

The elementary package builds the component and the verified archive-copy
helper from these sources. They use DOpen's single pinned LibPFS3 runtime.
For a standalone source-side regression run, set up the same pinned
LibPFS3 checkout under collection/vendor/libpfs3, then use the Makefile
targets and the tests documented in the top-level qualification workflow.

Close a WHDGet HDF session before opening that image in Files or an emulator.
Open the HDF itself as a WHDGet destination rather than selecting a DOpen
mount directory as an ordinary folder. This preserves identity checks and
keeps writes on the intended drive.
