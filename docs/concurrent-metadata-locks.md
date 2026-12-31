# Concurrent Metadata Lock Manager

This checkpoint introduces metadata resource ownership below the existing
file API. SYSTEM.LIB, user syscalls and on-disk formats are unchanged.

## Resource ownership

`src/storage/metadata_lock.{h,c}` provides volume-local leases for FAT,
exFAT allocation bitmap, directory, free-space information, FatFs workspace,
and journal resources. A request may reserve several resource classes at
once, in shared or exclusive mode. Conflicts return without waiting and
without acquiring a subset of the request. Leases are intrusive,
caller-owned objects; they require no per-acquisition dynamic allocation
or fixed-sized lease pool. The volume registry retains `BLOCK_SLOTS`.
The exact acquired object must be released before it leaves scope.

On x86 a short IRQ-safe spinlock protects lease bookkeeping, not I/O.
The existing physical-domain gate remains the outer serialization boundary.
FatVolume uses RAII to release operation leases on every return path.
Clean lookup reserves shared FAT, bitmap and directory classes and exclusive
workspace; free-space queries also reserve exclusive information state.
Reads that can flush dirty windows or trigger remount/recovery conservatively
reserve mutation classes exclusively. Writers retain exact handle ownership
between calls; another open writer is rejected, including on legacy media.

FatFs has separate mutable FAT and bitmap sector windows and dirty flags.
Alias invalidation, remount, mirror writes and ordering barriers preserve
coherency with the directory window. The journal class is reserved separately
by the block layer throughout each active WAL2 batch, including abort,
publication failure and detach cleanup. Replay/flush and initialization also
reserve journal ownership. The prior WAL2 format and durability rules remain.

The kernel logs total acquisitions, conflicts, peak simultaneously held
leases, active leases and invalid operations at shutdown. Active or invalid
leases prevent a clean kernel-exit result.

## Scope and limits

Disjoint leases can coexist within the manager, and independent physical
domains may run on different CPUs. This is not yet concurrent same-volume
FatFs mutation: LFN buffers, mount state, directory state and allocation
counters still share the exclusive workspace, and the physical-domain gate
serializes I/O on each domain. One active WAL2 transaction per volume remains
the deliberate safety policy. There is no new disk request queue or general
background dirty-data writeback in this change. Legacy C: and foreign media
retain their existing format; freshly built D: volumes use WAL2.

Next step: transaction-local sector buffers, allocation reservations and
multi-transaction WAL publication/replay, before relaxing the workspace and
physical-domain exclusion for same-volume writers.

## Verification

* `concurrent_metadata_locks`: 16,000 real host-thread acquisitions, shared
  readers, exclusive writers, disjoint resource classes, cross-volume
  independence, atomic conflict rejection and invalid-release detection.
* `metadata_batch_wal2`: noncontiguous redo, torn home-sector writes,
  publication failure boundaries, overflow, corruption and abort; verifies
  journal ownership conflicts and release following abort/crash.
* `metadata_batch_filesystem`: FAT32 and exFAT writer handle ownership,
  conflicts at the adapter boundary, simultaneous open writers on separate
  volumes, conservative mutation guards, remount after abort and persistent
  file/directory readback in a new process. Existing Editor/FileOps fixtures
  run on the same WAL2 profile.
* `metadata_batch_crash_recovery`: 30 abrupt host process exits across
  FAT32/exFAT mkdir, unlink and cross-directory rename persistence boundaries.
* Full host regression: 52/52 CTest tests passed. Evidence:
  `build/metadata-locks/host-all.log`.

### QEMU release verification

All seven cases passed; the following values are from the actual serial
shutdown records. There were zero active leases, invalid operations and
surviving managed-memory blocks in every case.

| Case | CPU | RAM (MiB) | Lease acquisitions | Peak managed KiB |
| --- | ---: | ---: | ---: | ---: |
| AHCI cache | 1 | 64 | 469 | 1308 |
| AHCI cache | 4 | 64 | 543 | 1456 |
| AHCI cache | 1 | 8 | 725 | 916 |
| AHCI independent files | 1 | 16 | 1337 | 924 |
| AHCI independent files | 4 | 16 | 2289 | 1316 |
| Release WAL2 AHCI | 4 | 64 | 519 | 1512 |
| Release WAL2 IDE | 1 | 16 | 691 | 868 |

Total 6,573 acquisitions; peak two leases in each guest. The four-CPU
independent-files case reached two concurrent physical workers and 210
remote phases. In each release WAL2 case two background applies completed
with zero failures or remaining operations; the tests read back a durable
redo payload and cleared commit sector. This does not demonstrate parallel
same-volume mutations; contention is deliberately exercised by host tests.

Build: `build/metadata-locks/system-3a7f05a92c50` (BIOS and UEFI artifacts;
QEMU scenarios above use BIOS). Kernel SHA-256:
`690CF1D947F9B204995A06BDC2054EA50F08C30E27D97F3E86DE01803AF41F51`.
Evidence: `build/metadata-locks/guest-build.log`, `qemu-cache.log`,
`qemu-files.log`, `qemu-wal2/wal.log` and `qemu-wal2-ide/wal.log`.
Previous release `build/fine-metadata/system-a6159445a19c` is preserved.

Physical hardware and real power-loss behavior have not been tested.
