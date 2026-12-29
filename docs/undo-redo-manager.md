# Undo / Redo Manager (Clipboard stage 11)

## Interface

Graphical Files and Desktop share the same system history. Ctrl+Z queues an
undo, Ctrl+Y queues a redo; the context menu also exposes both commands.
The separate File Transfer Manager (T) has a History view (H) with both
stacks, operation names, group sizes, and Undo/Redo controls. Clearing the
completed transfer list does not clear the history. Closing a client window
does not cancel a queued history operation.

## Service and API

FILEOPS.APP owns the journal and executes replay using the existing asynchronous
job queue. `os.fileops` adds Undo, Redo, HistoryQuery and HistoryPage commands;
`fileops_api.hpp` wraps them. A successful group is one history transaction.
Only fully successful non-overwriting copy/move, rename, and trash jobs are
recorded. Undo of a copy moves its exact result to its volume's Recycle bin;
redo restores that payload instead of reading a potentially changed source.
Move and rename invert source/destination, and trash restores its original
path; redo applies the corresponding forward operation. Cross-volume moves
use the existing planned transfer mechanism. New successful operations clear
the redo branch. History storage is dynamic and independent of completed jobs,
with a budget of 256 KiB of record payload and at most 32 transactions.

The additive FileGuarded syscall checks the expected filesystem revision and
executes the permitted mutation under the same storage lock. Only FILEOPS.APP
can use it. External writes invalidate the retained history conservatively,
even if unrelated to the recorded paths. Replay checks source and destination
conflicts and does not silently replace data. If a multi-step replay fails or
is interrupted, it stops and invalidates the history instead of claiming
atomic rollback. Irreversible/overwrite operations and direct restore/purge
are history barriers. Shift+Delete never enters the undo history.

## Scope and limitations

- History is in-memory for the lifetime of FILEOPS.APP; it does not survive a
  reboot. The Recycle bin itself remains persistent. There is no disk-backed
  transaction recovery journal or filesystem-wide atomic tree rollback.
- Undo of Replace/overwriting operations is not supported because the old
  contents are not versioned. History is invalidated rather than guessing.
- Abandoned redo-copy payloads stay in the Recycle bin and can be purged there.
- The interactive shortcut integration is graphical; text-mode Files and
  Editor document undo are outside the scope of this filesystem service.

## Verification

The dedicated `history-manager` QEMU group uses a private FAT32/exFAT fixture.
The SYSCALL diagnostic (H) checks copy, cross-volume move, rename, recursive
copy, group trash, undo/redo stack ordering, new-branch invalidation, queue
clearing, external write protection, overwrite and irreversible barriers.
The graphical scenario exercises Files, Desktop and Transfer history controls.

Run from the project root:

```powershell
$env:OS_QEMU_STOCK_GROUP = 'history-manager'
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\clipboard-stage11 -TestRoot .\build\clipboard-stage11 -RamMiB 64
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

Validation of `system-f2e7970568e6` (64 MiB VM): 30/30 host tests passed and
all five selected QEMU groups passed: history-manager, recycle-manager,
recycle-desktop, recursive-fileops, transfer-manager. The history scenario
reported peak 6324 KiB of managed RAM and zero live memory blocks, tasks,
IPC endpoints, shared mappings, synchronization objects and VMM spaces
at clean shutdown. Evidence: `build/clipboard-stage11/build.log`,
`build/clipboard-stage11/accept-2a639356d50e/disks/history-manager.log`,
`file-history.png` in that same directory and `regression-*.log` at build root.
