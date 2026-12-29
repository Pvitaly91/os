# File Operations Manager - stage 3

> Historical stage documentation. Recursive Directory transfers and the former 16-job limit are superseded by [Recursive File Operations](recursive-file-operations.md). The validation results below refer to that earlier release.

`C:\OS\System\fileops.app` is a protected, single-instance Ring 3 system
service. It starts on the first authorized `FileOpsConnect` call, uses the
reserved IPC endpoint `os.fileops`, and sleeps when there is no runnable
work. It is not listed as a user-launchable application. Jobs are session-wide
objects owned by the service rather than by the window or IPC connection that
submitted them. Closing Files, Editor, or another client does not stop a job.

## Public API

`src/core/fileops_protocol.hpp` defines the fixed IPC protocol (version 1).
`src/apps/fileops_api.hpp` provides the Ring 3 C++ client, built on the
authenticated `IpcCall` / `IpcReply` and Shared Memory APIs. The service is not
a privileged filesystem proxy for arbitrary IPC clients: requests require
IPC, Shared Memory and the existing WriteFiles capability. The kernel-only
binding of `FileTransfer` permits its use by FILEOPS.APP only. Raw clients
without WriteFiles cannot submit or control these jobs.

| API | Purpose |
| --- | --- |
| `Client::open()` | Connect to the service, starting it if necessary |
| `submit(source, destination, flags, handle)` | Queue a regular-file copy/move (absolute paths) |
| `submitClipboard(api, snapshot, directory, handles, capacity, accepted)` | Queue clipboard file paths as independent jobs in the target directory |
| `control(handle, Query, status)` | Read progress and result |
| `control(handle, Pause/Resume/Cancel, status)` | Pause, resume or cancel before commit |
| `control(handle, Replace/Skip, status)` | Resolve an existing destination conflict |
| `list(after, status, handle)` | Enumerate jobs by ID, starting with `after=0` |
| `describe(handle, paths)` | Read source and destination paths |
| `control(handle, Forget, status)` | Release a terminal job record |

`Handle` contains the service PID and the monotonic job ID. Reconnect and
enumerate if the service restarts; IDs from a previous service are not valid.
`Status` contains the owner PID, state, result, flags, total and completed
bytes (64-bit). The result of a successful IPC call is distinct from the
filesystem result reported in a job's status. `Committed` indicates durable
destination publication even if later source removal failed. Recovery errors
can be ambiguous; do not retry a move blindly. `Interleaved` reports actual
overlapping progress with another job, not simultaneous controller I/O.

By default a collision pauses the job in `Conflict`. `Replace` applies to the
destination version that caused the conflict; a later change fails safely.
`Skip` retains the existing destination. The initial `Overwrite` flag allows
explicitly pre-authorized replacement, still conditional on the version
observed when the job starts. `StartPaused` queues without beginning disk I/O.
Set `Move` for cut/paste semantics. Pausing a job holds its staging file,
but not a storage lock. Commit is not interruptible halfway through.

The client opens a temporary anonymous IPC mailbox only if necessary and
does not consume the caller's normal IPC FIFO. Multiple clipboard files are
submitted individually; `accepted` reports how many were accepted if a later
enqueue fails. The clipboard is **not** automatically cleared: a UI should
clear a Cut snapshot only after all selected jobs complete, using conditional
Clipboard.lib clear against the original snapshot. The service doesn't mutate
the clipboard itself. An RPC timeout can mean a submission was accepted but
the reply was not received. Enumerate before retrying.

Example:

```cpp
#include "apps/fileops_api.hpp"

os::fileops::Client jobs;
os::fileops::Handle handle{};
if (jobs.open() == os::user::Ok) {
    jobs.submit("C:\\photo.bmp", "D:\\photo.bmp", 0, handle);
    // Return to the application's event loop; query progress later.
}
```

## Filesystem transaction and scheduling

The service allocates a small record only on submission and accepts up to 16
active/retained jobs. If the table is full, the oldest terminal record can be
reclaimed; live jobs are never evicted. When all slots are live, Submit returns
Busy. All authorized clients can inspect/control the same session-wide jobs.
The service processes at most one mailbox's worth of control commands before
each quantum. A round-robin scheduler advances at most 64 KiB of one active
file per quantum and yields between quanta. Independent jobs can have partial
transfers simultaneously; the current FatFs/ATA implementation serializes
individual disk operations through its existing storage lock. No sleeping or
paused job keeps open filesystem handles or holds that lock.

The new internal syscall (`FileTransfer`, ABI 27) has four phases:

1. Begin: inspect source/target; reject invalid, protected, or same-file
   destinations; reserve an exclusive `FO000xxx.TMP` staging file in the
   destination directory. Record the destination version for replacement.
2. Step: reopen source and staging file, check the append offset and copy
   at most 64 KiB using the existing 16 KiB transfer buffer. Close both.
3. Commit: under the filesystem lock, verify SHA-256 and length of current
   source and fully staged file, and recheck the expected destination version.
   Publish via the existing checksummed filesystem journal and durable rename
   sequence (also for an exclusive new destination). A Move removes its
   original only after publication succeeded. Filesystem change notification
   is emitted on committed destination/source changes, not for each chunk.
4. Abort: remove the unpublished staging file and synchronize the volume.

The service never deletes the original on a failed copy, stale conflict,
cancel, or failed destination publication. A failure removing the original
after successful publication retains the copy and reports an unsuccessful
Move with `Committed`. Reserved staging names (`FO` plus six hexadecimal
digits and `.TMP`) cannot be mutated by ordinary filesystem calls.

The existing journal recovers interrupted publication on mount. A hard reset
*before* publication journaling can leave an unpublished staging file; both
the source and existing destination are unchanged. Such reserved remnants
are not automatically removed in this stage. Job state is volatile and is not
resumed after reboot. No speculative deletion is performed during recovery.

## Scope and limitations

- The initial service handles regular files, including multi-file clipboard
  lists. Recursive directory jobs, directory merge, and directory moves are
  not implemented. A directory submission fails rather than deleting data.
- Both same-volume and cross-volume moves use copy/verify/publish/delete;
  no same-volume fast rename optimization yet.
- Final verification and overwrite version checks can hold the global
  storage lock while hashing a large file. Chunk reopen/seek and sync overhead
  also requires future throughput profiling, especially on older hardware.
  This is cooperative multi-job scheduling, not parallel hardware disk DMA.
- Existing Files/desktop Copy/Paste UI, keyboard shortcuts, conflict dialogs
  and progress windows will be migrated in subsequent UI stages. A test client
  is provided in `SYSCALL.APP`: J runs the job diagnostic (using exclusive
  test filenames and overwriting the volatile clipboard), K submits a paused
  job and exits, and N resumes/verifies that job from a different instance.

The existing synchronous FileCopy API remains available for compatibility.

## Stage 3 verification

Final clean build: `build/fileops-stage3/system-01c4482e5cf1`.

- Host CTest: 29/29 x64 and 29/29 Win32 (58/58), including 16
  crash-boundary cases per architecture across FAT32 and exFAT.
- QEMU: all 13 selected stock regression groups passed (`fileops`,
  `clipboard-library`, `clipboard`, `ipc`, `syscalls`, `low-ram`,
  `applications`, `memory`, `desktop`, `scheduler`, `ring3`, `task-manager`,
  `storage`). The 23 reported memory scenarios released every managed block.
- The fileops scenario ran with 8 MiB of guest RAM; peak overall managed
  allocation was 2552 KiB. The diagnostics verified interleaved copy/move,
  pause/resume/cancel, conflict handling, clipboard paste and a detached job
  surviving its submitting process. Service teardown released its resources.
- All 58 published artifact hashes verified. The previous Clipboard.lib
  build (57 artifacts) was preserved and its hashes also verified.

These are targeted regression results, not full performance, long-duration
or all-resolution certification.
