# Delete / Rename / Recycle Bin Manager (Clipboard stage 10)

## Graphical interface

Files and Desktop use the existing context-menu and multi-selection APIs.
Select an item (or Ctrl/Shift-select a group) and choose:

| Command | Shortcut | Operation |
| --- | --- | --- |
| Delete | Delete | Queue a move into the Recycle bin, after confirmation |
| Rename | F2 | Rename one selected file or directory in its original parent |
| Permanent delete | Shift+Delete | Confirm and queue irreversible filesystem removal |
| Recycle bin | B | Open the independent Recycle bin window |
| File transfers | T | View running and completed jobs |

The Recycle bin is a single-instance Ring 3 system application,
`C:\OS\System\recycle.app`. It shows original paths, item types, the current
volume, and actions for restoring or permanently deleting individual items.
D switches volume; R or Enter restores; Delete asks for confirmation; PgUp/PgDn
pages through the list. It polls file changes for automatic refreshing.
Closing the window does not cancel a submitted job.

## Ownership and storage

`FILEOPS.APP` remains the sole owner of mutation jobs. The new IPC commands
are RecycleGroup, DeleteGroup, RenameItem, RestoreItem and PurgeItem.
The group path list is transported in Shared Memory, independent of clipboard
contents. A group is validated before it can enter the job queue.
The dynamic job queue is shared with existing copy/move work. The transfer
window displays mutation status and allows use of the existing scheduling
controls. Permanent directory deletion plans the complete tree first, then
removes entries in reverse order, using bounded work per scheduling step.

Each mounted writable filesystem has its own persistent bin:
`X:\Recycle\STORE.ID` identifies the storage format, and each exclusively
allocated slot `Rxxxxxxx` contains `ORIGIN.TXT` and `ITEM`.
The metadata contains the original UTF-8 path; it is created before moving
the item on the same volume. A directory retains all nested content without
copying it. A restore renames the item to the original path; it never overwrites
an existing destination. Metadata is removed only after the payload is absent.
The bin occupies disk space until the items are purged.

The additive FileMutation system call is restricted to FILEOPS.APP. It checks
the paths, attributes, expected object type/size, and destination conflicts
under the filesystem lock before renaming or removing. Root, OS system paths,
the desktop directory itself, and the recycle store cannot be submitted as
normal delete/rename targets. Clients cannot modify the store through normal
write calls. FAT32 and exFAT use the same backend.

## Current scope and limitations

- No silent overwrite on restore/rename; an occupied destination or missing
  original parent requires the user to resolve the problem first.
- Group deletion is supported; restore/purge in the bin UI is per item.
  No Empty bin action or automatic retention policy yet.
- Case-only rename is currently rejected as an existing-name conflict.
- A canceled/failed permanent tree deletion may have already removed some
  entries; there is no tree-wide transaction or rollback. Permanent deletion
  is ordinary filesystem unlink, not secure erasure.
- The new interactive commands apply to the graphical Files/Desktop.
  The legacy native text Files delete behavior has not been migrated.
- Metadata ordering and checked filesystem operations improve safety but do not
  constitute a power-loss recovery guarantee. Full crash/reboot stress tests,
  a large-tree performance benchmark and retained Desktop context-menu stress
  coverage remain follow-up work.

## Verification

Run from the repository root with a fresh test copy of the images:

```powershell
$env:OS_QEMU_STOCK_GROUP='recycle-manager'
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\clipboard-stage10 -RamMiB 64
```

The SYSCALL.APP G diagnostic exercises FAT32/exFAT, group recycling and
restoration, collision rejection, protected paths, rename, recursive permanent
removal and a fixture for graphical Recycle bin restoration. The QEMU scenario
also exercises the graphical clients. Test image changes are isolated from
normal VM disks.

## Stage 10 verification record

Release: `build/clipboard-stage10/system-f45fca339a1e`.

| Check | Result |
| --- | --- |
| x64 host CTest (build2.log) | 30/30 PASS |
| QEMU recycle-manager, 64 MiB RAM (recycle-verified3.log) | PASS; peak 6060 KiB |
| QEMU recycle-desktop, 64 MiB RAM (desktop-regression4.log) | PASS; peak 5968 KiB |
| QEMU recursive-fileops regression, 64 MiB RAM (recursive-regression.log) | PASS |
| QEMU transfer-manager regression, 64 MiB RAM (transfer-regression.log) | PASS |

All four successful QEMU scenarios reported clean shutdown and zero live
memory blocks, tasks, VMM directories, IPC endpoints and shared mappings.
Test logs/screenshots are retained; duplicate test disk images may be removed.
On the foreground Desktop, the bin is launched through the existing Files
broker (as is File Transfer Manager); closing it returns to that Files window.