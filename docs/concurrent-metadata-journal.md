# Concurrent File System Metadata & Journal Manager

## Implemented scope

The previous single OJR1 `OSRECV.JRN` format remains supported for legacy
synchronous saves, versioned documents and file-transfer publication. New
eligible ordinary FileSave calls (4-64 KiB, SMP, certified internal drive)
use supervisor-only `SaveTransaction` tokens and independent `OSJxxxxx.JRN`
records. The journal format retains the checksummed old/new content versions;
its basename exclusively identifies the paired temporary and backup files.
The three OSJ names are reserved by the Files API. A pre-existing file with
one of the reserved journal names is not silently removed: an unrecognized
record quarantines the volume for recovery. Keep such files for inspection.

- Begin resolves the full path to the stored component names, checks the old
  document, creates and synchronizes its durable journal and exclusive scratch
  file. No data is changed in the target at this point.
- Each Step reopens the private scratch file at its verified offset, writes
  at most 16 KiB and drains/closes it. Different transactions can be live on
  one volume and their phases can interleave. No per-task stack pointer is
  retained by Files. The on-disk journal is the authoritative path lock.
- While a journal is live, another mutation of the same target (including a
  case variant or FAT short alias) or its ancestor directory is rejected with
  Busy. Unrelated sibling files/directories remain available. Reads can still
  access the old target. Publication takes the existing physical-domain gate
  to make the rename sequence invisible to concurrent filesystem operations.
- Commit confirms the whole staged file's content hash, then durably renames
  target to backup, scratch to target, removes backup and removes the record.
  Abort only recovers its own record. A failed or ambiguous publication
  quarantines the volume; other live transactions do not continue mutating it.
  A new mount resolves the old singleton then all independent OSJ records.
  Enumeration does not modify a directory while a visitor is active.
- The syscall broker copies the user buffer into kernel-owned RAM and schedules
  each phase separately using the existing AP storage worker, with a BSP
  fallback. The caller is not told a save succeeded before durable commit.
  Existing error code/primary-cause outputs and SYSTEM.LIB ABI are retained.
  Same-volume data/metadata requests still take the physical-domain gate;
  different volumes/controllers can continue to execute in parallel.

## Scoped ordered Write-Back

FatFs's direct full-sector file-data writes have a separate `disk_write_data`
entry point. Only the new journal-owned scratch-data phase enables a lazily
allocated 4 KiB write-back run, and only for a certified internal device with
sufficient free RAM. Contiguous eligible sectors can accumulate in that
buffer. Reads, ordinary writes (including FAT, directory and bitmap metadata),
CTRL_SYNC and the end of the phase are ordering barriers. A failed drain
returns an error and is never reported as a durable save. Dirty pages are
never part of the evictable clean cache, are accounted by the existing physical
allocator and cannot outlive the scoped phase. Removable media and low-memory
systems use the old write-through path. Shutdown reports queued sectors,
physical drain calls, errors and active buffers.

## Remaining work and limits

This is multi-transaction logical concurrency and scoped asynchronous
AP-scheduled data write-back, NOT a fully concurrent FAT/exFAT implementation.
FatFs still uses shared per-volume metadata windows and the storage domain
still serializes physical requests to a single device. Independent saves can
be prepared concurrently and interleave their durable writes, but actual
simultaneous same-volume metadata updates and hardware commands are not claimed.
The next step must separate allocation/bitmap/FAT and directory transactions,
add a proper sector-level metadata WAL and ordered background dirty-page
flush spanning calls, and extend independent journal use to versioned Editor
saves and FileOps. No new Ring 3 file API, background dirty-data acknowledgement,
or general journaled filesystem is introduced. FAT/exFAT itself is not a
journaled filesystem: power loss inside a non-atomic metadata sector write
or ambiguous directory state is not proven recoverable; recovery fails closed.

## Verification

Host tests use freshly generated FAT32/exFAT pairs, never the release disks.
`concurrent_metadata_journal` exercises two active transactions on one volume,
independent file paths and ancestor/8.3/case lock conflicts, both commits,
rollback of one, a failed unrelated legacy record, and abrupt process exits
before publication and after each of nine durable syncs in the other
transaction. Recovery checks exact old/new bytes, unrelated file, and absence
of scratch and marker files. `shared_block_cache` also checks data accumulation,
metadata ordering barriers, failed drain and discarded buffers. Existing
legacy document and file-operation crash tests remain unchanged.

Final build: `build/concurrent-journal/system-2b721395b481` (BIOS + UEFI).
Kernel SHA-256:
`A5CFA9ABF127F426D1CF220D7B3219422B4B7CA74088DCBFA15F39777CCE1F75`.
SYSTEM.LIB SHA-256:
`60F2D46F072064543C44CE929C55DB5434C9C3CBE1AE3D3EA90712D316C3C8BF`
(unchanged). Final host result: all 46 tests passed across the release run
and two isolated reruns. `host-release.log` records 44 passed and two image
formatter failures before test execution. `host-release-pair.log` and
`host-release-crash.log` record the successful isolated reruns. The new
journal test passed all 26 fixtures (20 abrupt-exit + 6 normal/quarantine).
Earlier `host-final.log` and `host-primary.log` also passed 46/46 before the
last additional quarantine check. No failed filesystem assertion was seen in
the final host run; the initial fixture-creation failures are retained in logs.

Final QEMU: all 14 runs passed (six `smp-cache`, four `smp-files`, one
`fileops`, three `system-api`). Both IDE and AHCI, 1/4 CPUs, 8/16/64 MiB RAM
profiles were used; the system library group also tested 2 CPUs. The cache
group now asserts successful scoped write-back and zero active buffers.

| Controller | CPUs | RAM MiB | Cached snapshots | Queued write-back sectors | Drain calls | Failed / active buffers |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| IDE | 1 | 64 | 132 | 0 | 0 | 0 / 0 |
| IDE | 4 | 64 | 132 | 256 | 34 | 0 / 0 |
| IDE | 1 | 8 | 0 | 0 | 0 | 0 / 0 |
| AHCI | 1 | 64 | 132 | 0 | 0 | 0 / 0 |
| AHCI | 4 | 64 | 132 | 256 | 34 | 0 / 0 |
| AHCI | 1 | 8 | 0 | 0 | 0 | 0 / 0 |

The 16 MiB uncached controller regression preserved IDE peak one physical
worker and AHCI peak two (4 CPUs, 210 AP phase jobs each; 90 in previous
whole-transaction scheduler). These are counts, not a throughput gain; extra
sync/phase overhead was not benchmarked. The host fixtures establish live
same-volume transaction interleaving; the QEMU regressions exercise actual
Ring 3 reads, ordinary writes and ordered AP drains, but do not establish
simultaneous physical writes on one volume. All runs reported zero allocator
blocks, live tasks/address spaces and active cache/dirty buffers on shutdown.
No physical-hardware, torn-sector power-loss or long-duration stress test.

Launch in PowerShell:

```powershell
Set-Location 'D:\DEV\CPP\OS'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -SystemBuild .\build\concurrent-journal\system-2b721395b481 -RamMiB 64 -Cores 4 -Ahci
```

Run regression:

```powershell
$env:OS_QEMU_STOCK_GROUP='smp-cache'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -Test -SystemBuild .\build\concurrent-journal\system-2b721395b481 -RamMiB 64 -Ahci
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

The final `release-*.log` files are in `build/concurrent-journal`. Disposable
acceptance images and this stage's superseded candidate release images were
removed to conserve disk space; final release images, serial logs and the
previous final cache checkpoint remain. Changes are local, not pushed.
