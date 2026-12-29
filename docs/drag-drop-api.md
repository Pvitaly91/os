# Drag & Drop API (Clipboard stage 12)

## Supported workflows

Graphical Files and Desktop can drag selected files and directories, including
multiple selected items. A drop on a directory, volume, sidebar location or
the background of a Files view selects the destination. A drop on the Desktop
background uses C:\Desktop. The default is move within a volume and copy across
volumes. Ctrl forces copy, Shift forces move, Ctrl+Shift creates a shortcut.
Esc cancels a drag. Normal file opens still use double clicks. Dropping a
single text file on an editable Editor opens it through the normal document
open path; unsaved changes are handled by the Editor. Photo implements the
same native file-drop interface for a single supported image.

## Ring 3 API

Include `apps/drag_drop_api.hpp`. `os::drag::acceptFiles()` registers the
current window, `beginFiles(selection, path, pointer)` arms a file-list source
on mouse press, and `Drop::receive()` retrieves a pending drop once. `Drop`
owns the returned path-list buffer for its lifetime. `info` reports item count,
byte length, requested effect, filesystem revision and screen coordinates.
Paths are a sequence of NUL-terminated canonical absolute paths. Existing
native Window API clients receive `WinDrop`; document/system UI clients receive
`K_DROP`. The additive `DragControl` syscall (0x1300) exposes Register, Begin,
Query, Take and Cancel. Window identity and user spans are validated in kernel.
The common path wire format and limits (4096 entries, 1 MiB) match Clipboard;
drag payloads are isolated from ordinary Clipboard contents and are not written
into Clipboard when the user drags files.

## Routing and execution

The shared window backend records the physical press owner, starts capture
after five pixels of movement, resolves the topmost visible eligible target
on release, and queues a one-shot drop notification. Modal-blocked windows,
dragging over window decorations and unregistered native windows do not accept
file drops. The retained Desktop is a separate logical target. The broker
clears its snapshot on cancellation, source/target destruction or graphics
shutdown. Pending delivery expires on the next input/API check after 10 s.
The receiver chooses the action; Files uses a direct `DropGroup` request to
FILEOPS.APP (no intermediate Clipboard publication). File operations use its
existing asynchronous queue, recursive planning, conflict resolution, path
validation and history. Link creation writes a no-replace .lnk file and enters
history as a copy-like operation (undo recycles it, redo restores it). Generic
shortcuts can open files and directories as well as applications. FILEOPS
rejects a stale filesystem revision before enqueuing an original drop group.

## Layout and scope

The enlarged x86 kernel slot is 224 KiB. PS2.DRV now starts at 0x48000 in a
32 KiB slot; the boot loader and host verification use the same layout. Use
a complete matching build rather than mixing old boot/driver components.

This stage implements file-list drag/drop, not arbitrary binary/text MIME
objects. There is one physical drag at a time, no drag ghost/custom cursor,
no taskbar-hover window switching, and no inter-session or host/guest drag.
Applications have to register themselves and choose how to handle a drop. A
large file group follows the same existing non-atomic asynchronous history
and conflict rules as Clipboard file operations. History is not persistent
across reboots.

## Verification

The `drag-drop` stock group in tests/qemu.ps1 exercises real QMP mouse presses,
movement, release and modifier keys on a fresh FAT32/exFAT image pair. See
build/clipboard-stage12 for build and test evidence.

Stage 12 verification (64 MiB QEMU HDD fixture, 800x600):
- host-layout.log: 30/30 CTest tests passed.
- guest-layout.log: guest and release disk pair built and verified.
- accept-drag-01/result4.log: drag-drop passed, including Ctrl group copy,
  Shift group move, desktop-to-Files default cross-volume copy, link
  creation, link undo/redo, Editor drop and clean shutdown. Peak kernel
  managed allocation 6084 KiB; all blocks and 16 address spaces released.
- accept-drag-01/history-manager-result.log: passed history regression.
- accept-drag-01/multi-selection-result.log: passed selection/Clipboard regression.
- Photo drop, separate Files-to-Files windows, same-volume default move,
  cancellation, very large groups and arbitrary data types were not separately
  exercised in this QEMU run. The API implements the file-list transport;
  text and arbitrary MIME-like formats remain future extensions.

The usual vm.ps1 -Test preflight requires 3 GiB free; for these selected
single-group scenarios the same test harness was run on its own verified
seed/copy pair with sufficient space for that bounded fixture. Only those
four temporary image files were removed after the test logs were saved.
Release candidate: build/clipboard-stage12/system-1283dec2c3ca.
