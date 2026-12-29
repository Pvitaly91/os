# File Transfer Manager (Clipboard stage 9)

## Usage

The independent Ring 3 application `C:\OS\System\transfer.app` displays the
shared FileOps queue in a normal movable, resizable, minimizable window.
Open **File transfers** from the context menu of Files or the graphical Desktop
(or press **T**). Ordinary graphical Paste now requests interactive conflict
handling; when a top-level collision is detected the caller opens the manager.
An already open manager is single-instance: switch back using the taskbar.
The explicit **Paste (keep both)** command remains available.

The queue shows all retained jobs, not just the last Paste of the calling
process. Select a row to see full source and destination paths, copied and
total MiB, current MiB/s, and approximate ETA. The top bar shows aggregate
progress and job counts. Prev/Next scroll through the dynamically sized queue.
Use the title-bar minimize control or close the window to continue jobs
without the UI; open it again to inspect existing jobs.

| Key | Action |
| --- | --- |
| Up/Down, Home/End, PgUp/PgDn | Select and page through operations |
| P | Pause/resume selected job |
| Delete | Cancel selected job |
| N | Give selected runnable job the next available scheduling quantum |
| Enter | Open conflict resolution for selected conflict |
| A / U | Pause all runnable jobs / resume all paused jobs |
| F4 | Clear completed, canceled, skipped and failed history |
| F5 | Refresh |
| Esc | Dismiss conflict prompt or close window |

Conflict prompt offers Replace, Skip, Keep both, Later and Apply to all.
Apply to all sets a policy for compatible collisions within the selected
clipboard batch only, including later conflicts in that batch. Replace is
available for ordinary overwritable regular-file destinations; it never
replaces the source itself, a protected destination, or a directory.
Existing directories can be skipped or copied to unique siblings, not merged
or recursively replaced. Late nested collisions fail safely. Cut clipboard
consumption still requires all jobs in the batch to succeed.

## Architecture

`FILEOPS.APP` owns the jobs, file plans, handles, byte totals, progress,
scheduling, conflict decisions and existing journaled file operations.
`TRANSFER.APP` owns only the window, input, periodic snapshots and formatting.
It sends control requests over IPC; it has no direct WriteFiles capability.
Singleton endpoint: `os.transferui`. Service endpoint: `os.fileops`.

Protocol 1 is extended additively. Existing noninteractive clients retain
their original Paste/Submit behavior. Rebuild the service and clients together.

| API | Addition |
| --- | --- |
| `Client::paste(..., interactive=true, ...)` | Interactive Paste; ConflictHint if initial collision |
| `Client::snapshot(offset, rows, snapshot)` | Paged Shared Memory queue snapshot |
| `Client::handle(id)` | Construct a service-scoped handle for a displayed job |
| `Client::resolveAll(handle, choice)` | Resolve compatible batch conflicts |
| `Client::control(handle, RunNext, status)` | Prioritize next quantum |
| `Client::queueControl(PauseAll/ResumeAll/ClearFinished)` | Bulk operations |

Snapshots contain up to 12 rows per response, exact 64-bit byte counters
and aggregate status over the whole queue; there is no 12-job queue limit.
The UI polls at roughly 250 ms, and rates use 500 ms sampling intervals on
the 100 Hz clock. ETA is approximate and unavailable while planning, paused
or when no transfer rate has been measured. Aggregate byte progress includes
live and successful retained jobs; canceled, failed and skipped jobs are
counted separately, not in the aggregate byte denominator. Terminal history
expires after 60 seconds or explicit clearing. The queue is memory-resident,
not persistent over reboot. Up to eight active staging transactions and the
existing serialized disk I/O lock remain; Run next is a scheduling hint, not
an unrestricted reordering of the queue. Per-file journal recovery does not
provide tree-wide rollback.

## Validation

Release: `build/clipboard-stage9/system-fba073a1a0f8`.
Kernel SHA-256: `5E09324FE99A6EBDD3BD4147296B760EC42E0992F41B4B173311C85F0CAE0735`.
TRANSFER.APP: 24576 bytes,
SHA-256 `6FF46AE9D7707340DF5D64179AD819037EB2335D6674143B5E9CB45E91A8522E`.

- x64 and Win32 host test suites: 30/30 each passed.
- QEMU 64 MiB: launch through graphical Desktop, interactive conflicts for
  two files, Apply to all/Keep both, minimize/restore, close/reopen, resume,
  cancel and file readback. 18 tasks and address spaces released; 64256 KiB
  managed RAM free at shutdown; peak 6016 KiB. No leaked IPC, Shared Memory,
  window, application or library records. Log:
  `build/clipboard-stage9/transfer-manager-verified.log`.
- FileOps regression (8 MiB) and recursive FileOps regression (64 MiB) passed:
  `build/clipboard-stage9/fileops.log`, `build/clipboard-stage9/recursive-final.log`.

- Multi-selection regression (64 MiB): keyboard/mouse group selection,
  Desktop cut/copy/paste, interactive Skip all and Replace all passed.
  `build/clipboard-stage9/multi-selection-final.log`.
- Selection-pages regression (64 MiB): 17 copied files plus 17 Keep-both
  siblings via Apply to all; peak 7276 KiB with all managed RAM returned.
  `build/clipboard-stage9/selection-pages-accept.log`.
- Files-context regression (64 MiB): actual right-click menus, clipboard,
  background copy/cut/paste, same-folder conflict Skip via Desktop.
  `build/clipboard-stage9/files-context-accept.log`.
No long-duration throughput/ETA accuracy benchmark has been run. This stage
does not add reboot-persistent queues, tree-wide rollback, or directory merging.

Run:

    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\clipboard-stage9 -RamMiB 64

Run the dedicated regression:

    $env:OS_QEMU_STOCK_GROUP='transfer-manager'
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -SystemBuild .\build\clipboard-stage9\system-fba073a1a0f8 -TestRoot .\build\clipboard-stage9
