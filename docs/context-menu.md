# Context Menu API — stage 4

GUI.LIB exposes `UserGui::contextMenu` (User GUI ABI 3, Context Menu ABI 1).
The library still accepts the exact ABI 1 and ABI 2 table prefixes and
does not write beyond those older tables. Module and syscall ABIs remain
34 and 27. No new service, syscall, global framebuffer, window, or clipboard
store is created per popup.

## Model and lifetime

- Provide a flat array of up to 32 `menu::Item` entries. Root items use
  `menu::Root`. A submenu is a branch whose children refer to its earlier
  array index; at most three visible panels (root plus two levels).
- Commands use the standard IDs in `core/context_menu.hpp` or IDs at/above
  `menu::Custom`. Leaf command IDs must be unique. A separator/branch uses
  command 0. Disabled commands, checked items, predefined icons and shortcut
  labels are supported. Shortcut labels are presentation only: the owning
  program must bind any advertised accelerators.
- The library copies labels and shortcuts (63 and 23 bytes maximum plus NUL)
  into the caller's `menu::State`. Retain the state, not the input array.
  Invalid lists and geometry fail closed, without dispatching anything.
- Panels clamp to a caller-supplied drawable client rectangle; long menus
  scroll using top/bottom arrow rows, and Up/Down/Home/End/PgUp/PgDn.
  Left/Right navigate nested panels, Enter selects, Escape dismisses.
  Moving highlights a row; clicking a branch opens its submenu.
- `step()` returns flags; only `Chosen` includes an executable command.
  Disabled rows never dispatch. Outside clicks inside the client dismiss
  without click-through; the press/release sequence is swallowed. On focus
  change, move, resize, input reset or `WinDismissPopup`, the popup is
  dismissed before handling the underlying lifecycle event. The native
  broker's advisory `WinClose(K_ESC)` is consumed only while the popup is
  open; a real close request remains unconsumed.
- Draw the popup last over the normal content on the existing GDI surface.
  When `Redraw` is returned, restore/repaint affected background content,
  redraw the active panels and submit damage through the existing Surface API.
  GUI.LIB does not hold an extra surface or save-under image. A renderer can
  use panel rectangles to redraw only damaged regions, or repaint its client.

## Basic independent-window client

```cpp
using namespace os;
menu::State state{};
const menu::Item items[] = {
    menu::standard(menu::Copy, hasSelection),
    menu::standard(menu::Cut, hasSelection && canEdit),
    menu::standard(menu::Paste, canPaste),
    menu::separator(),
    {menu::Custom, menu::Root, 0, menu::InfoIcon, "Inspect", nullptr}
};
// On a right-button press, using client coordinates:
gui.contextMenu->open(&state, {0,0,int(win.width),int(win.height)},
                      e.x,e.y,items,sizeof items/sizeof *items);
// For each subsequent event, BEFORE dispatching it to ordinary controls:
const auto result = gui.contextMenu->step(&state,&e);
if (result.flags & menu::Chosen) dispatch(result.command);
if (result.flags & menu::Redraw) redrawContentAndPopup();
if (!(result.flags & menu::Consumed)) handleNormalEvent(e);
// Last step of redrawContentAndPopup(), before surfaceSubmit:
gui.contextMenu->draw(&state);
```

Document-mode clients can obtain the same table from
`os::app::contextMenuApi()`, use the actual document content clip rect,
and translate their key/Pointer events using `menu::documentEvent()`.
They must apply the broker's geometry/refresh/close notifications before
redrawing and explicitly dismiss before modal dialogs or program handoff.
The existing document broker does not expose a full independent-window
focus event; Files/Desktop adoption is the next stage.

## Standard clipboard commands

`apps/context_menu_api.hpp` provides optional Ring 3 adapters:

| Function | Behavior |
|---|---|
| `ClipboardCommands::refresh` | Query Clipboard.lib and prepare enabled Copy/Cut/Paste items for the requested format and client capability |
| `copyText` / `pasteText` | Publish UTF-8; read exactly the snapshot selected when the menu opened |
| `selectFiles` | Copy or Cut a list of canonical absolute paths |
| `pasteFiles` | Queue background Copy/Move jobs in the destination with File Operations Manager; return accepted count and handles |

The menu does not edit documents or delete source files. The client must
delete a selected text range only after a successful clipboard publication;
for files the existing FileOps transaction owns copying and removal. A Cut
snapshot remains unchanged until the caller verifies all jobs completed;
clear it conditionally using the original generation. Stale clipboard
snapshots must fail rather than silently paste a different selection.
The adapters never bypass capabilities.

## First graphical consumer

The portable Photo Viewer (D:\Apps\Photo.app) uses GUI.LIB's popup for
right click (or F7). It supports Open, Copy path, Open pasted path, Previous,
Next and a checked View submenu (Fit/Actual size). Copy/Paste use real
Clipboard.lib text snapshots. Cut is disabled because the viewer is
read-only. The viewer repaints its existing client surface on menu changes;
no popup framebuffer is allocated. Copy and Paste handle file path text,
not image pixels. On a changed clipboard, reopen the menu.

The window broker routes both left and right presses to a hit inactive
window. Only left presses still operate title-bar buttons and taskbar.
`WinDismissPopup` is an additive, advisory event on outside presses;
prior clients can ignore it. No process gains new permissions.

## Scope

The popup is constrained to the owning client surface; desktop-wide popup
layers are not implemented. Dynamic shell extension discovery, full Files
and Desktop context commands, global shortcuts, recursive folder operations
and the transfer-progress window remain later stages. Menu labels have a
bounded size and menu items are bounded; there is no heap allocation or
polling in the widget.

Host test: `context_menu_api`. QEMU stock group: `context-menu`.
The existing `fileops` diagnostic also uses the common file command
adapters, including a two-file Cut/Paste.

## Reproducing the guest acceptance

From the project root in PowerShell, use an isolated disk-pair fixture:

```powershell
$env:OS_QEMU_STOCK_GROUP = 'context-menu'
try {
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 `
        -Test -NoBuild -BuildRoot .\build\context-menu-stage4
} finally {
    Remove-Item Env:OS_QEMU_STOCK_GROUP -ErrorAction SilentlyContinue
}
```

This explicit stock group selects the photo-test disk seed with the portable
Photo Viewer and example images, rather than the ordinary empty D: fixture.
It is intentionally not included in the default stock suite, which tests the
ordinary disk layout. The acceptance uses real mouse events and keyboard input,
checks that a popup appears in the compositor output, verifies command counts
and expects all tasks, shared surfaces, libraries and allocations to be released.

## Validation record - 2026-12-28

Release build: `build/context-menu-stage4/system-73b9b5652b7b`.
The complete build and artifact manifest succeeded. Host CTest: 30/30 x64
and 30/30 Win32. The packed GUI.LIB is 32 KiB (previously 28 KiB), its
read-only shared image is 28 KiB and its private writable image is 4 KiB.
The kernel remains 192512 bytes.

QEMU stock groups passed: `context-menu`, `fileops`, `desktop`,
`clipboard-library`, `clipboard`, `window-api`, `syscalls`, `editor`,
`ring3`, `scheduler`, `storage`. Separate `OS_QEMU_PHOTO=1` portable Photo
acceptance passed. All these runs used independent test disks rather than
modifying the release disk pair or the previous stage's build.

The context-menu run at 64 MiB managed 64256 KiB, peaked at 9292 KiB
(whole OS, including the graphical workload), and exited with zero live
allocations, tasks, VMM spaces, SHM objects/mappings and library mappings.
FileOps passed at 8 MiB with a 2552 KiB managed-memory peak and all blocks
released. Its two-file Cut/Paste adapter marker passed in both text and
graphics diagnostics. These are scenario peaks, not standalone widget
memory measurements. No full-system performance benchmark was performed.

Evidence is under `build/context-menu-stage4`: `build-validated.log`,
`qemu-context-final.log`, `qemu-fileops.log`, `qemu-desktop.log`, and
`qemu-regression-*.log`. The context-menu screenshots are in
`test-context/accept-585dd2894dd7/disks`.

## Stage 5 - Files and Desktop integration

`FileClipboardUi` is the reusable Ring 3 adapter for file lists and the
shell. A graphical right click on an item opens the shared GUI.LIB context
menu; a right click on an empty list or on the desktop offers Paste into the
current directory. Files also exposes Open, full path, confirmed Delete,
New folder, Refresh, and Create desktop shortcut where applicable. Existing
Copy/Paste toolbar and F5/F6 commands use the same system clipboard in
native graphics. Text-mode navigation and clipboard shortcuts remain compatible.

The retained desktop (while native applications are open) invokes a small,
short-lived Ring 3 Files menu window at the requested position, clamped to
screen bounds. It does not close the other applications. This is a native
window with a title bar and temporary taskbar entry, not a new borderless
popup/compositor layer. In the foreground Shell the popup is rendered on
its existing surface. Explicit window placement now takes precedence over
automatic cascades, independently of the menu client.

Managed Paste is a service-owned batch. The new additive FileOps `Paste`
request carries a clipboard snapshot generation and service PID; the
service validates all source and destination paths, conflicts, duplicates,
permissions, and free job slots before scheduling a batch. It never replaces
an existing file by default. It retains the job records until the batch is
terminal and consumes a Cut snapshot only when all moves completed and the
original generation is still current. Closing the menu or Files does not
cancel an accepted job. A failed preflight does not partially queue a batch;
a later I/O failure can still leave already completed jobs committed and
is reported as incomplete. This is not an atomic multi-file transaction.

The GUI currently selects one regular file at a time. Multi-file selections
are supported at the service/clipboard protocol level (up to 16 outstanding
jobs), not by the file list UI. Directory recursion, conflict-choice dialogs,
Ctrl+C/X/V, live transfer progress UI and Editor clipboard integration remain
follow-up work. The trusted Shell gets file-write capability to connect to
FileOps, subject to the existing file protection checks. The program-image
virtual limit is 96 KiB, with the stack guard moved accordingly; actual
image pages remain demand-sized. The host disk verifier accepts this expanded
program span. Prior builds retain their own immutable artifacts.

Acceptance group `files-context`: uses an isolated ordinary C:/D: fixture;
real mouse right-click and mouse/keyboard command selection, copy C: to D:,
move D: to Desktop while Files remains open, verify desktop refresh, copy
from the foreground Desktop, reject same-path Paste and copy back to D:.
`fileops` additionally verifies rejection of a conflicting multi-file batch,
actual content and source removal, conditional Cut consumption, and stale
snapshot rejection. For an individual group set `OS_QEMU_STOCK_GROUP` to
`files-context` or `fileops` and run `tools/vm.ps1 -Test -NoBuild -BuildRoot
build/context-menu-stage5`.
### Stage 5 validation record - 2026-12-28

Release: `build/context-menu-stage5/system-98ef261d0214` (58 artifact hashes).
Clean MSVC build, x64 CTest 30/30 and Win32 CTest 30/30. Independent FAT32
system-volume hash/layout verification passed. Final-image QEMU groups:
`files-context`, `fileops`, `context-menu`, `desktop`, `storage`, `low-ram`,
`compact-windows` all passed. The 64 MiB Files/Desktop scenario peaked at
5752 KiB of managed RAM; the 8 MiB FileOps diagnostic peaked at 2624 KiB.
Both ended with no live tasks, shared memory, address spaces or managed blocks.
Low-RAM 2 and 3 MiB direct rendering passed. At 1600x900, 16 Files windows
on 64 MiB peaked at 43184 KiB; 32 on 128 MiB peaked at 85048 KiB. Both
released every managed block on shutdown. Evidence: `build-final.log` and
`final-*.log` in the Stage 5 build root; screenshots and per-run QMP/COM1
logs in the respective `final-*` test directories. These are targeted
regressions, not a full-system throughput benchmark.