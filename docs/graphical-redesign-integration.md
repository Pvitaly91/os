# Graphical shell integration (OS-redesign)

Merged on the existing local `last-work` branch of `D:\DEV\CPP\OS`.
The parallel `D:\DEV\CPP\OS-redesign` source was read only. A recursive
SHA-256 comparison of src, platform, tests, tools, configs, assets, docs and
third_party found exactly 16 source-file differences, all within the graphical
shell/theme. The root build files matched. No storage, scheduler, drivers,
SYSTEM.LIB or transactional FatFs source was copied over, and no existing
user disk image was replaced.

Imported theme, wallpaper, desktop labels, taskbar layout, Settings/Devices/
Power/File types visuals, Files drive list and capacity bars, Start launcher,
window decoration, dialogs, context menus and scrollbar styling. `ui_theme.hpp`
is the single shared palette and rendering helper. It adds no library ABI.

Integration fixes, not copied from the redesign:

* Low-memory Taskbar: when the shared strip is unavailable, use solid fills
  and the same geometry/palette so the fixed legacy 32-command IPC response
  cannot overflow. No ABI expansion. The rich surface path is unchanged.
* Desktop transparent labels: restore the procedural wallpaper clipped to the
  label rectangles before a selection-only repaint, then paint all labels.
  This erases the former selection without touching client window surfaces.
* QA scripts: new taskbar edge colors, clock width, sidebar palette, file-icon
  coordinates, and bounded polling of the actual icon pixel after asynchronous
  file changes. Preserve UTF-8 BOM for Windows PowerShell 5.1. Handle the EFI
  directory when selecting the OS folder on current test images.

The network and speaker tray glyphs in the imported design are purely visual;
no new live device-state binding has been implemented. The redesign retains
its original fonts, app behavior and procedural artwork. No physical hardware
or UEFI boot test is implied by build-time UEFI structure verification.

## Validation

Final build: `build/system-d78040f8e2c0` (published locally).
Host CTest: 55/55. Guest build: x86 kernel, Ring 3 modules, UEFI loader,
ISO, FAT32/exFAT disk images and GPT/ESP verification passed.
Final QEMU stock groups: desktop, icons, windows, launcher-grid,
device-manager and defaults all passed. The windows group uses 3 MiB RAM
and exercises the legacy surface path, independent windows, focus,
move/resize/minimize/restore and address-space cleanup. Desktop/icons
cover selection, live directory changes and distinct shortcut icons.
An earlier integrated build (`system-5ab1c8fff7f6`) also passed explicit
WAL3 transactions on AHCI, 4 CPUs and 64 MiB RAM; final changes afterward
were confined to desktop label redraw and graphical test assertions.
Test logs and screenshots are retained in `build/redesign-integration-tests`;
temporary test disk copies have been removed. Existing release disks and
older published builds are retained. No Git commit or push was performed.
