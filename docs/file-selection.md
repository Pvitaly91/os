# Files and graphical Desktop selection (Clipboard stage 7)

> Historical stage documentation. Recursive Directory transfers and the former 16-job limit are superseded by [Recursive File Operations](recursive-file-operations.md). The validation results below refer to that earlier release.

## Behavior

- A plain click selects one item; Ctrl+click toggles each file or directory;
  Shift+click selects the inclusive range. Ctrl+A selects the whole directory,
  not only the displayed page. Files and the foreground graphical shell also
  accept Shift+navigation (arrows / Home / End).
- Ctrl+C and Ctrl+X publish the complete selection through CLIPBRD.LIB in one
  clipboard generation. Ctrl+V submits the clipboard snapshot to FILEOPS.APP.
  Context-menu Copy and Cut act on the selected group; right-click on a
  different item selects that item instead. Single-item actions are guarded.
- The retained desktop accepts Ctrl/Shift clicks and Ctrl+A/C/X/V even with
  application windows open. Desktop clipboard focus is released on a window
  click or F12. The temporary Ring 3 command client does not require a visible
  popup on success. It uses the same FileOps service as Files/Shell.
- Files and the foreground Shell store canonical full paths in an on-demand
  allocation, not row indices. Select-all and range scans check file-change
  generations before committing. The retained desktop stores a compact mask
  for its displayed page plus an all-items flag and a directory-generation
  snapshot; changed directories invalidate it rather than reinterpreting old
  indices. The command client verifies the generation before publishing.
- The PS/2 driver samples Ctrl/Shift in high bits of Pointer.buttons; physical
  edges in Pointer.pressed are unchanged. Window policy receives only the
  physical-button bits. DocumentState gained a read-only DesktopSelection
  snapshot; module ABI is 35 and syscall ABI is 28. Rebuild older binaries.

## Deliberate boundaries

- This stage adds selection and clipboard integration to the graphical Files
  and Desktop; the native text file manager retains its existing single-item
  workflow.
- Selection supports up to 4096 paths, subject to available memory and the
  1 MiB clipboard payload. FILEOPS.APP still allows up to 16 jobs per Paste;
  larger selections are rejected explicitly, never silently truncated.
- Directories can be selected and published to the clipboard. Recursive
  directory transfer is a separate stage. A Paste with a directory anywhere in
  the batch fails preflight before queuing any jobs; protected sources also
  cannot be cut. Existing conflict/overwrite and Cut-generation rules apply.
- The retained desktop exposes clipboard shortcut focus and visible-page
  Shift ranges; full keyboard desktop navigation with other windows open and
  marquee (drag rectangle) selection are not included.

## Validation

Release: build/clipboard-stage7/system-9484c0097c37
Kernel SHA-256: 7CCDC92C0080DEADF76C19A7188E3FE0792891EAEBF698061B98AA03E08A8776

- Full x64 + Win32 host build: 30 + 30 tests PASS. Final guest-only rebuild
  separates the desktop command client from the large Files stack frame.
- QEMU 64 MiB, 800x600: multi-selection PASS, including Ctrl-click add/remove,
  Shift-click ranges, Ctrl+A, grouped cross-volume Copy and Cut, retained
  desktop Paste/Copy while Files is open, UTF-8 filenames, and a folder batch
  rejection without any additional queued transfers.
- QEMU foreground desktop-selection PASS: Ctrl+A, Ctrl-click deselection,
  clipboard Copy and exactly the two selected shortcut files committed.
- QEMU selection-pages PASS: Ctrl+A and Shift+End select all 17 items across pages; an oversized Paste is rejected without queuing any job.
- QEMU files-context and editor-clipboard regressions PASS. Editor byte-level
  readback confirms Cyrillic UTF-8, CRLF and native text Clipboard behavior.
- Multi-selection shutdown: no tasks, IPC endpoints, shared mappings, virtual
  address spaces or allocator blocks leaked; managed RAM 64256 KiB returned
  free. See multi-extended.log, desktop-final.log, context-regression.log,
  editor-regression.log and build2.log in build/clipboard-stage7.

Run the release:
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\clipboard-stage7 -RamMiB 64

Regression:
    $env:OS_QEMU_STOCK_GROUP='multi-selection'
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -SystemBuild .\build\clipboard-stage7\system-9484c0097c37 -TestRoot .\build\clipboard-stage7

Set OS_QEMU_STOCK_GROUP to desktop-selection for foreground coverage or selection-pages for cross-page coverage.