# Clipboard and file interaction - final integration

The existing Ring 3 services remain the implementation of file operations,
transfers, recycle bin, undo/redo, drag and drop, and properties. The final
integration extends the existing clipboard service and library, rather than
introducing a second clipboard or separate Copy/Cut/Paste executables.

## Clipboard data and history

The active clipboard holds one typed snapshot: UTF-8, paths (Copy/Cut),
HTML, RTF, PNG, JPEG, BMP, or opaque binary. The service checks UTF-8 and
image signatures; full image/HTML/RTF parsing is the responsibility of the
consumer. The active payload limit is 1 MiB (4096 paths for file lists).
Actual file contents are streamed by FileOps, not stored in the clipboard.

History keeps up to eight previous Copy snapshots, newest first, with a
combined payload budget of 256 KiB. Duplicate archived copies are coalesced.
Oversized data can still be the active clipboard but will not be archived.
A previous Cut file list is never archived; restoring it must not accidentally
repeat an old move. History uses the existing service process, allocates no
extra worker, and is lost on service exit/reboot. No disk persistence,
background indexing, or global Win+V hotkey is introduced.

ABI 2 appends five functions to CLIPBRD.LIB, retaining the ABI 1 entry prefix.
The protocol still uses the original fixed Request/Reply layout, with additional
operation IDs. Old clients can negotiate the original v1 API table; only v2
clients understand the new formats.

- setData(format, bytes, size, expected, out): publish validated typed data.
- readData(expected, bytes, capacity, out): read a typed data snapshot without
  adding a terminator; for Paths use readPaths.
- historyList(catalog, current): read previous entries and the current snapshot.
- historyRestore(expected, generation, out): atomically promote the selected
  archived entry; it receives a new active generation.
- historyClear(expected, out): clear history without changing active data.

Restoration uses both service identity and generation. Stale requests fail
without silently replacing another application's data. Clearing current data
does not archive it. Clear history separately to discard the archived snapshots.

## Context menu providers

The existing GUI menu ABI remains unchanged. The helper menu::appendSection
composes application-supplied menu sections, rebases local submenu parent
indices, and rejects invalid structures, duplicate command IDs, and capacity
overflow before mutating the destination. ClipboardHistoryMenu is a reusable
provider built on this interface. This is an application-level extension API,
not auto-loading of arbitrary third-party shell plugins.

Files and both Desktop paths show the history submenu when previous copies
exist, plus Copy path for one selected item. Files offers Open with... for
ordinary single files. Editor shows text history; choosing an entry restores
it into the active clipboard, after which Ctrl+V pastes it. File history
restoration likewise requires an explicit Paste. Photo Viewer supports
Ctrl+C (encode original pixels to BMP) and Ctrl+V (decode BMP, PNG, JPEG), with
separate image and path commands in its popup. Image copies exceeding 1 MiB
are rejected without replacing the clipboard. HTML/RTF are transport formats;
Editor is still a plain-text editor.

## Verification

See build/clipboard-final/results.txt and host-regressions.log for the
current QEMU and host test outcomes. The release is
build/clipboard-final/system-c71ceb9403b9. Test groups use fresh disposable
FAT32/exFAT image pairs; with limited space the same fresh pair is the test
target (no additional duplicate seed), and only generated test disks are
removed after each QEMU run. Existing release/user images are preserved.
### Acceptance results (2026-12-29)

- Host: 33/33 CTest cases PASS in the final complete run (host-verified.log).
  The original full run encountered five image-creation failures at low disk
  space. The same test commands were rerun in a separate compressed NTFS
  fixture directory, including 40 document durable-boundary recovery checks
  and 16 staged FileOps move recovery checks across C: and D:. No recovery
  assertions failed in the final run.
- QEMU: 20/20 selected groups PASS on the exact release artifact manifest.
  Clipboard library at 8 MiB verified two history/format round trips, concurrent
  clients, stale-generation handling, timeout, late replies, and clean shutdown.
  The 64 MiB Editor history case restored a previous entry using a real context
  menu, pasted it, saved it, and independently verified byte 0x61. Photo Viewer
  encoded and pasted an actual image. Other groups exercised clipboard, file
  operations, recursion, transfers, recycle bin, desktop recycle actions,
  undo/redo, drag/drop, properties, Files/Desktop popup actions, multi-selection,
  17 cross-page files plus 17 Keep Both copies, Editor normal/large clipboard,
  search and application registry. The cross-page fixture initially could not
  copy a compressed image, then passed with a fresh uncompressed test pair.
- Managed-memory peaks: 2476 KiB for the 8 MiB clipboard-library case;
  5636 KiB for Editor history at 64 MiB; 9340 KiB for Photo/context-menu at
  64 MiB. All three ended with zero live tasks, managed blocks and leaked
  address spaces. Whole-scenario peaks, not estimates of clipboard overhead.
- 63 published artifact hashes matched. The production C/D images remain
  intact. No physical-hardware or exhaustive fault-injection coverage is
  claimed. Copy path and Open with reuse existing APIs, but these new menu
  entries were not individually exercised in the recorded QEMU scenarios.

Launch the release from Windows PowerShell:

    Set-Location 'D:\DEV\CPP\OS'
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\clipboard-final -RamMiB 64

For a standard isolated test (requires the test runner's usual free-space
reserve):

    $env:OS_QEMU_STOCK_GROUP='clipboard-history'
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\clipboard-final
    Remove-Item Env:OS_QEMU_STOCK_GROUP

Previous release and its data were not overwritten.
Compact checkpoint evidence: [host tests](evidence/clipboard-final-c71ceb9403b9/host-tests.csv), [QEMU groups](evidence/clipboard-final-c71ceb9403b9/qemu-groups.csv), [artifact hashes](evidence/clipboard-final-c71ceb9403b9/artifacts.sha256).
