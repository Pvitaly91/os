# File Association Manager

The versioned file `C:\OS\Configs\assoc.cfg` is installed from
`configs/assoc.cfg`. The kernel reads it once during startup and keeps an
indexed snapshot; malformed or missing configuration falls back to the
compiled default catalog. FILES.APP and the desktop use the shared lookup
policy. File suffixes and exact extensionless names are ASCII
case-insensitive. APP, LNK, LIB and DRV are reserved, not configurable.

Settings -> File types (ASSOC.APP) is a separate Ring 3 provider, embedded
by SETTINGS.APP or independently launchable from the Settings directory.
The graphical page shows All, Images, Text and Other categories with rule
counts; Images appear first in All. The search field (F3) filters by file
type, description, application name and path, case-insensitively. Prev/Next
and PgUp/PgDn navigate the results. F6 cycles categories. The application
name, icon and path are shown on each row. Change opens the shared Ring 3
application chooser with the current handler selected when available. Browse
can pick an APP anywhere on a mounted drive. The chooser returns only a path;
it does not launch the selected app from Settings. The embedded provider
waits while its Settings host window is the modal parent.
Use F2 / Add to create a rule, Enter / Change to change the target, Delete
to remove, F4 to restore defaults, F5 to refresh. The target is a canonical
absolute path to an APP. For example:

```ini
Version=1
.TXT=C:\OS\Apps\editor.app
.JPG=D:\Apps\Photo.app
.PNG=C:\Pictures\Viewer.app
README=C:\OS\Apps\editor.app
```

The installed default image rules are `.BMP`, `.PNG`, `.JPG` and `.JPEG`, all
pointing to `D:\Apps\Photo.app`. They are ordinary editable catalog entries,
not hard-coded dispatch exceptions. A user-modified catalog is authoritative.

Files and the graphical desktop resolve document icons from the current
association catalog (the same lookup used to open a document). Known app
icons are shared with File types and Open With; other handlers use the
universal application icon. Unassociated documents retain their file-type
icons. APP, LIB, DRV, folders and shortcut arrows retain their special
meaning. Shortcut icons follow their existing target metadata, not launch
authorization. An association commit marks retained icons for refresh; the
desktop is recomposed at input time and Files refreshes on focus/input.
No repeated lookup is needed on ordinary repaints.

Only Editor and portable applications outside C:\OS are accepted as target
paths. The executable loader validates the actual application at launch;
an association may remain configured while a drive is offline. Unknown
types do not silently open as text. In graphical mode, an unassociated file
opens the separate DIALOG.APP Open With chooser. It lists Editor, existing
registered handlers, and portable apps found in each mounted drive's Apps
directory. Browse can select a portable APP from another directory. Choose
Once (Enter) to launch without changing settings, or Always (F2) to save a
rule for that extension (or eligible extensionless name) before opening.
Cancel leaves the catalog unchanged. There is no recursive disk scan; the
list is bounded to 48 unique candidates. Native text mode retains its
unsupported-file notice. The viewer is launched as an
independent Ring 3 process. Desktop opens a portable document through
a transient FILES.APP window, which provides the graphical launcher context
and closes after a successful launch. Native text mode supports the editor, while portable
graphical programs require the graphical shell.

The additive INT 80h calls are AssociationRead (0x0c0a), AssociationWrite
(0x0c0b), AssociationResolve (0x0c0c). Only ASSOC.APP can replace the
configuration, with a revision check to prevent stale overwrites. FILES.APP
can apply a single validated rule after explicit Always selection using
AssociationSet (0x0c0d). The
filesystem save/sync completes before the cache is replaced. The maximum
is 64 rules within a 4096-byte config, with keys up to 23 bytes and target
paths up to 255 bytes.

The VGA driver was relocated to 0x68000; the kernel region now ends at
0x40000 (192 KiB). No new conventional-memory range is reserved beyond
the pre-existing driver/stack layout.

Tests: host module tests cover case folding, default resolution,
unknown types, add/remove, duplicate and protected rules. Run the QEMU
scenario after a complete build:

```powershell
$env:OS_QEMU_ASSOC='1'
powershell -ExecutionPolicy RemoteSigned -File tools\vm.ps1 -Test -NoBuild
Remove-Item Env:OS_QEMU_ASSOC
```

For the graphical icon regression scenario, set `OS_QEMU_ASSOC_ICONS=1` instead of the original test flag.
