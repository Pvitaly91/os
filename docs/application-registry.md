# Application Management API (stage 15)

`APPMGR.APP` is the independent Ring 3 application launcher. Click the Start
icon on the taskbar to open it, including when other windows are present.
The launcher opens over the lower-left desktop above the taskbar. It displays
public system applications from the module catalog (`C:\OS\Apps`) and
registered portable applications in separate responsive icon grids, not
protected system services, drivers or tools. Single-click a tile or use
the arrow keys and Enter to launch; Escape or clicking outside dismisses
the launcher. Page Up/Down or Prev/Next navigate larger catalogs.

- Manage apps (F2) opens the separate management view within the same
  application. Back returns to the tile view. In management, Enter or
  double-click launches the selected application via the existing
  Application Manager; F2 opens the standard application file chooser.
- Delete unregisters the selected portable application without deleting its
  executable, existing file associations, or shortcuts.
- F3 creates a desktop `.lnk` using the executable filename; it does not
  overwrite an existing shortcut. F4, then Enter, explicitly sets all declared
  file types to this application. Individual defaults remain editable in
  Settings / File types.
- Registration automatically claims only unassigned declared formats. Existing
  defaults are not replaced. If saving associations fails, registration can
  still succeed and the launcher reports the partial result.
- F5 refreshes the registry and metadata; offline/missing applications are
  shown as unavailable. Portable executables can still be launched directly in
  Files or via shortcuts without registration. No executable is copied or moved
  by registration; no directory scans or background indexing are required.

The grid geometry is tested independently of rendering in
`application_launcher_grid`. QEMU's `launcher-grid` group exercises
the actual Start button, Management / Back, and single-click launches
of a built-in Editor and a registered portable Photo Viewer. The existing
`app-registry` scenario also verifies registration, removal, shortcuts,
defaults and persistence after reboot.

## API and persistence

`apps/app_registry_api.hpp` exposes `registryRead`, `registryDetails` and
`registryControl`. The corresponding system calls are `AppRegistryRead`,
`AppRegistryDetails`, and `AppRegistryControl`. Snapshot revision guards
prevent stale registry edits. The kernel validates the actual OSM1 external
program image before accepting registration and reuses the regular loader at
launch. Registry enumeration and metadata queries are available through the
Basic capability; changing the registry and defaults requires the trusted
AppManager identity. Applications do not silently install themselves.

`C:\OS\Configs\apps.cfg` is loaded during OS startup. The `Version=1` header
is followed by one canonical portable executable path per line. Built-ins are
obtained from the module catalog instead of being duplicated in this file.
The default config registers `D:\Apps\Photo.app`. Association rules remain in
`assoc.cfg`, and desktop shortcuts remain in `C:\Desktop`. Both configs use
staged filesystem saves. Registry mutation uses bounded heap work buffers and
holds the storage guard across the operation.

## Portable metadata

The host packager supports the existing v1 format and an optional v2 format:

```
mkiso.exe user-app input.exe Photo.app "Photo Viewer" -1 "1.0" "Example" "bmp;png;jpg;jpeg"
```

Use an existing valid icon-art ID or `-1` for the universal icon. APPM v2
stores name, version, author, and semicolon-separated extensions as four
NUL-terminated printable ASCII fields in the existing 128-byte header area.
The strings together must fit in the 112-byte payload. Older portable modules
without v2 metadata continue to load, with unknown fields shown as such.
File associations never claim `.app`, `.lnk`, `.lib` or `.drv`.

## Current scope

The registry config is bounded to 8 KiB, the existing association catalog to
64 rules; the Open With list has its existing bounded capacity and supports
browsing to any eligible executable. Metadata uses the existing OS icon
catalog, not arbitrary embedded bitmap assets. Portable app relocation is
explicit (unregister the old location, register the new location). This is a
registry and launcher, not a package installer, updater or dependency manager.

## Verification (2026-12-29)

Verified guest build: `build/clipboard-stage15/system-416c01e191b4`.
QEMU 64 MiB / 800x600 acceptance copied Photo.app from exFAT D: to a
FAT32 C: path, unregistered the original, registered the new location without
changing an existing default, created a desktop shortcut, explicitly set the
default image formats, and launched the portable app. Start also opened above
Photo Viewer and launched a new, independent graphical Editor window. Reboot
loaded the new registry and displayed the shortcut; launching the last
registered entry loaded the C: copy instead of the original D: path.
The two boots released all memory blocks, task records and address spaces
(20 and 12 task lifetimes; whole-scenario managed memory peaks 8220 and 5732
KiB). This is not a performance benchmark. File Search and independent
Open/Save / Open With / reboot regression groups passed on the same build.
Logs and screenshots: `build/clipboard-stage15/accept-final3`.

Host: the initial full build passed 33/33 tests (`build.log`). On the final
source, 31/33 test cases passed across the full rerun and targeted reruns;
`application_registry` passed. The document crash-recovery and file-operations
crash-recovery reruns stopped in the image-creation helper, not at a recovery
assertion. Disk space was critically low during these runs. The document
crash-recovery C: subset passed with all original phases; the D: subset was
not fully rerun. Logs: `host-final3.log`, `host-persistence-case.log`,
`host-crash-C.log`, `host-crash-D-retry.log`, `host-fileops-crash.log`.
Temporary test disk images from this stage have been removed; final release
images remain available. Auto-association non-overwrite and explicit default
selection were covered in QEMU; the previously unassigned extension case
was not separately exercised end-to-end.
