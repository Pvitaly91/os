# Concurrent File Cache Manager

## Architecture

- The existing physical-device transaction gate still serializes incompatible
  metadata and disk operations. Per-open `FileHandle` instances replace the
  shared `FatVolume` input/output descriptors; this is an internal interface,
  not a new persistent Ring 3 file-handle ABI.
- `diskio.c` owns a shared, lazily populated clean-sector cache. Each 4 KiB
  page contains eight sectors and a validity bitmap. Keys are physical device
  identity and absolute sector, including partition aliases. A hash table
  accelerates lookups, and least-recently-used unpinned pages can be reclaimed.
- On a 4-64 KiB file read, FatFs resolves the real cluster chain while holding
  the existing storage reservation. If every requested sector is cached,
  the cache atomically pins an immutable snapshot and releases the reservation.
  The pure byte-copy job can then run on an idle AP independently of other
  readers and disk operations. A private kernel bounce buffer and validated
  user destination preserve the existing syscall ABI. Cache misses use the
  previous driver path, including the BSP fallback.
- Write-through invalidates overlapping cached pages before any physical write
  (also on failed or partial writes). Already pinned snapshots are retired,
  not modified or freed until the last reader finishes. Detach/reinitialize
  invalidates the physical-device cache; removable drives are not proactively
  cached. `CTRL_SYNC` and the existing ordered replacement journal remain intact.
- Physical page allocation owns and accounts for cache memory; the current
  conservative policy permits at most 128 pages (512 KiB of data), allocates
  only on demand, and disables the cache at <=16 MiB free physical RAM.
  Allocation failure and periodic memory-pressure checks reclaim clean pages;
  pinned pages survive until their readers release them. No dirty pages or
  continuous flush thread consume memory on low-RAM machines.
- Cache workers have private 8 KiB supervisor stacks; task destruction and
  device lifecycle wait for active workers. Shutdown verifies zero pages,
  pinned snapshots, active cache work and remaining allocated blocks.

## Scope

Concurrent snapshot reads of independent files on the same FAT32/exFAT volume
are implemented. Per-file/per-directory metadata lock splitting, genuinely
parallel same-volume mutations, dirty-page write-back, and ordered asynchronous
flush are not implemented. Safe writes retain the existing volume/physical
transaction gate and synchronous durability rules. Further splitting requires
coherent FAT/exFAT allocation and directory metadata transactions plus a
multi-writer journal; weakening the gate or delaying journal writes could
corrupt the filesystem. No hardware test or long-duration stress was run.

No syscall/schema or SYSTEM.LIB API was changed. The cache is internal to Ring 0.

## Verification

The host `shared_block_cache` test checks partition aliases, immutable pinned
snapshots across writes, failed-write invalidation, detach with outstanding
readers, eviction and shrinking the budget to zero. The QEMU `smp-cache`
regression creates two 64 KiB files on both C: (FAT32) and D: (exFAT), warms
both, starts two independent Ring 3 readers per volume (32 exact-content reads
each), rewrites content and checks unaligned 8 KiB reads at offset 511, then
removes files and verifies absence. The 8 MiB profile exercises the uncached
fallback. Logs record actual AP callback overlap, not just queued work.

Final build: `build/concurrent-cache/system-def88fb0892f` (BIOS and UEFI).
Kernel SHA-256:
`969AA8418143FA6F72FFEAEF89809A3CD72D7D6E8DFD479F2625DF8E9E84ADF3`.
SYSTEM.LIB SHA-256:
`60F2D46F072064543C44CE929C55DB5434C9C3CBE1AE3D3EA90712D316C3C8BF`
(byte-identical to previous checkpoint).
Host 45/45 passed (`host-final.log`); the portability-only hash cast was
then rebuilt for the freestanding compiler and the host cache test rerun
(`host-hash-final.log`).

| Controller | CPUs | RAM MiB | Snapshots | AP copies | Peak active AP copies | Peak cache pages | Peak managed RAM KiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| IDE | 1 | 64 | 132 | 0 | 0 | 73 | 1196 |
| IDE | 4 | 64 | 132 | 132 | 2 | 73 | 1408 |
| IDE | 1 | 8 | 0 | 0 | 0 | 0 | 860 |
| AHCI | 1 | 64 | 132 | 0 | 0 | 73 | 1316 |
| AHCI | 4 | 64 | 132 | 132 | 1 | 73 | 1464 |
| AHCI | 1 | 8 | 0 | 0 | 0 | 0 | 916 |

All six passed exact content and cleanup; 64 MiB runs recorded six invalidated
pages and a maximum of 292 KiB cached data. An earlier AHCI candidate also
observed two active cache workers; final build AHCI observed one, IDE two.
Overlap varies with workload and scheduling; no throughput claim is made.

The old 64 MiB `smp-files` AHCI regression initially reported no simultaneous
*physical* AP requests (50 cache jobs, 40 disk jobs, AP disk peak 1), although
data and lifecycle checks passed. It was changed to 16 MiB to test physical
I/O with the automatic cache-off policy, asserting zero cache pages/hits and
retaining the original physical-overlap thresholds. Four cold runs passed:
IDE 1/4 CPUs (AP disk peak 0/1), AHCI 1/4 CPUs (AP disk peak 0/2). The four-CPU
runs each completed 90 AP disk jobs. Logs: `final-cache-{ide,ahci}.log`,
`final-files-ahci.log` (original warm test), `cold-files-{ide,ahci}.log`.
All ten final targeted runs ended with zero allocated blocks, tasks and
address spaces, no outstanding cache or disk jobs.

Launch in PowerShell:

```powershell
Set-Location 'D:\DEV\CPP\OS'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -SystemBuild .\build\concurrent-cache\system-def88fb0892f -RamMiB 64 -Cores 4 -Ahci
```

Run the cache regression:

```powershell
$env:OS_QEMU_STOCK_GROUP='smp-cache'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -Test -SystemBuild .\build\concurrent-cache\system-def88fb0892f -RamMiB 64 -Ahci
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

Use `smp-files` to repeat the uncached 16 MiB controller regression. Omitting
`-Ahci` selects IDE. Disposable test disk copies created during this stage were
removed to conserve workspace space; release disk images and serial logs remain.

Additional final regressions: `system-api` (1, 2 and 4 CPUs) and `fileops`
(8 MiB graphical shell, queued copy/move, pause/cancel, conflict policies and
clipboard paste) passed. See `final-system-api.log` and `final-fileops.log`.
