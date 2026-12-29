# Recursive File Operations (Clipboard stage 8)

## User workflow

Files and the graphical Desktop use the existing selection and clipboard commands.
Select folders and/or files, then Ctrl+C or Ctrl+X, navigate to the destination,
and Ctrl+V. Ordinary Paste rejects conflicting top-level names without publishing
any jobs. The context menu offers **Paste (keep both)** for an explicit retry:
existing files and folders are preserved and a unique sibling is created, e.g.
`Report (copy 2).txt` or `Photos (copy 2)`. This also supports creating a copy in
its own parent directory. No directory merging or destructive folder replace is
performed. A conflicting path created after planning fails safely instead of
being overwritten. Protected files and directories cannot be moved.

## Architecture and API

`FILEOPS.APP` remains a single-instance Ring 3 system service. It stores jobs
in a dynamically allocated linked queue, not a 16-slot array. The queue is
limited by available memory, not a fixed job count. The existing clipboard
limit (4096 paths / 1 MiB) remains per snapshot. Terminal records may be
forgotten explicitly or reclaimed after 60 seconds. Up to eight active file
staging transactions are allowed; additional jobs wait in the same queue.
Disk I/O still uses the shared storage lock; this is interleaved scheduling,
not hardware-parallel I/O.

`fileops_tree.hpp` resolves existing components through filesystem metadata
(including FAT short aliases) before ancestry / overlap checks. It enumerates
folders breadth-first, one directory-list page per scheduling quantum, storing
parent-linked names in memory proportional to tree size. It checks path
length, protected entries, reserved scratch names and source-drive revisions
while enumerating. A change during a paginated scan aborts conservatively.
The exact 64-bit total is known before writes; Files displays planning and
progress. For an atomic enqueue batch all recursive plans must complete before
any destination is published. This is not a snapshot of the entire filesystem;
changes during execution can fail the operation safely.

The existing per-file Begin/Step/Commit/Abort journal is reused. Directories
are created before their children. For Move, each source file is removed only
after verified destination publication, then source directories are removed
in reverse order, only when empty. New `RemoveEmptyDir` syscall phase checks
types, protected attributes and unlink eligibility under the storage lock;
it cannot remove a regular file that replaced a source directory. File-change
notifications refresh Files and Desktop after publication and directory removal.
Same-volume moves use the same safe path as cross-volume moves (no fast rename).

The wire format retains the prior protocol version and structure sizes; new
commands and flags are additive. Rebuild the service and UI together.

| API | Addition |
| --- | --- |
| `Client::submit` | Accept file or directory source |
| `DirectoryJob`, `Planning` | Directory job and enumeration status flags |
| `Client::paste(..., keepBoth)` | Atomic batch enqueue with optional explicit Keep both |
| `Client::batch(handle, status)` | Aggregate job status and exact 64-bit byte progress |
| `Client::batch(handle, status, true)` | Release terminal batch record |
| `Client::control(handle, KeepBoth, status)` | Retry a direct conflict under another sibling name |

The existing `Replace` is regular-file-only; direct directory conflicts offer
KeepBoth or Skip. Managed Cut clears only the matching clipboard generation
when every job completes. A failed or canceled tree can be partially copied or
moved. Files fully committed before failure remain in the destination. Source
files not yet committed are retained; incomplete source directories are not
recursively deleted. File-level journal recovery still applies on reboot.
Tree-wide atomic rollback, job resumption after reboot, automatic cleanup of
pre-journal crash remnants, overwrite/merge dialogs, and an aggregate transfer
window for multiple batches are future work. The UI tracks its latest batch;
other batches remain active in FILEOPS.APP independently of the UI.

## Validation

Release: `build/clipboard-stage8/system-d29bf54c888f`.
Kernel SHA-256: `9F40880786A161E139F06B9BF365F041D158129C545BC530646B4E024E8AD7F4`.

- Full x64 and Win32 host builds: 30/30 + 30/30 tests passed, including
  protected/nonempty/regular-file rejection by RemoveEmptyDir and the existing
  journal fault-injection tests. Final guest-only rebuild adds a recheck of
  the staged file size against the directory plan.
- Recursive QEMU diagnostic (64 MiB): nested directories, empty directory,
  20 small files, 512 KiB payload, exact byte count and readback, FAT alias
  ancestry protection, directory Keep both, cross-volume Move, interrupted
  Copy retaining original data, managed mixed Cut batch and generation clear.
  Extended graphical run: Files copied the full tree to Desktop, then Desktop
  Ctrl+X and Files Ctrl+V moved it to D:. All 64256 KiB managed RAM returned
  free (peak 5232 KiB), 14 tasks and address spaces released. See
  `build/clipboard-stage8/recursive-gui-final.log`.
- Selection-pages QEMU (64 MiB): 17 selected files across pages, all 17 copied,
  default conflict rejected, and 17 additional Keep-both siblings committed.
- Regression groups: fileops (8 MiB), multi-selection, files-context,
  editor-clipboard. All passed; all managed RAM was returned on shutdown in
  the recursive, selection-pages, fileops and multi-selection scenarios.
- No recursive hard-power-loss campaign or maximum-4096-path stress test was
  performed. File-level injected failures do not certify tree-wide recovery.

Run the release:

    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\clipboard-stage8 -RamMiB 64

Run the recursive regression:

    $env:OS_QEMU_STOCK_GROUP='recursive-fileops'
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -SystemBuild .\build\clipboard-stage8\system-d29bf54c888f -TestRoot .\build\clipboard-stage8

Diagnostic: text Desktop -> F4 Tools -> SYSCALL.APP -> R. Use disposable test
images; it writes its own uniquely named test tree to C: and D:.
