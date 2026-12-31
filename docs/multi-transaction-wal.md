# Multi-Transaction WAL Manager (WAL3)

This checkpoint extends the block-layer journal with independent explicit
transactions, while preserving the serialized FatFs adapter. No file syscall
or SYSTEM.LIB ABI changes are required. WAL1 and WAL2 media remain supported.

## Disk format and resource policy

WAL3 is opt-in by the image formatter, with a checked `OSWAL03F` footer.
The default v3 format reserves four independent banks of 1057 sectors each
plus one footer: 4229 sectors (about 2.07 MiB). Each bank has a commit sector,
32 map sectors and 1024 payload sectors. A descriptor contains a 64-bit key,
32-bit payload CRC (or cluster count), and type (write, read, reservation).
Map/payload data reside on disk, not in four full RAM buffers. Each bank
retains one 512-byte map cache and small bookkeeping in the kernel.

Four is the provisioned journal geometry, not an application/process limit.
The engine returns FULL if all banks or a transaction's descriptor space are
occupied. It never silently splits an explicit transaction; callers must
abort/retry or use a higher-level multi-phase operation. A future format can
use variable extents for more simultaneous transactions. No existing image
is repartitioned, migrated or reformatted. Newly built release D: uses WAL3;
the boot C: retains its existing format. Do not mount WAL3 media with an
older kernel or external writer while pending redo exists: they do not
understand its recovery protocol. Clean shutdown before external use.

## Kernel API and ownership

`block_tx_begin`, `block_tx_read`, `block_tx_stage`, `block_tx_reserve`,
`block_tx_end` in `src/storage/block.h` accept a transaction handle containing
volume, bank and a generation token. `src/storage/wal3.c` owns the state and
isolated disk-backed overlays. Stale tokens cannot address a reused bank,
including after detach/rebind during the same boot. The physical-domain gate
must be held for each call; unrelated work can execute between those calls.
The journal lease is short-lived for explicit transactions; no whole-transaction
spinlock or journal resource is held between explicit preparation calls.

* Read claims are shared; write claims are exclusive. Read snapshots and
  staged writes are visible only to the owning transaction. Ordinary block
  reads see committed data, including pending redo, never private explicit
  changes. Conflicts poison the requesting scope, not other transactions.
* Cluster ranges are exclusive logical reservations, released by end/abort
  or detach. The caller must check actual free space using claimed allocation
  metadata before reserving; this API does not itself allocate/free FAT or
  exFAT clusters. The reservations are not yet wired into FatFs's allocator.
* Unscoped raw writes, direct data writes and implicit FatFs mutation scopes
  are rejected while explicit transactions prepare. Existing implicit FatFs
  scopes continue to own one entire volume workspace and journal lease.
* Concurrent preparation is interleaved under the existing controller gate.
  Different CPUs may prepare independent transactions without retaining the
  gate for their whole lifetimes. There is no simultaneous physical I/O on a
  single controller in this change.

## Publication and recovery

Staged changes do not modify home sectors. Commit verifies the descriptors
and payloads, syncs staged data, publishes a CRC-checked header, then syncs
again. Multiple already prepared transactions can publish to separate banks
without draining each other. Their write sets cannot overlap because of
the claims. A new claim first drains pending records; this ensures pending
write sets remain disjoint and recovery does not depend on bank order.
Reads with no new observation can use their own snapshots. Commit with no
writes releases the bank without publishing a record.

Before replaying any pending bank, validate all pending headers, maps and
payloads, and check for overlapping write sets. Apply only write descriptors;
sync home sectors, then clear and sync that bank's commit sector. A crash
after durable publication is redoable; preparation without publication is
discarded. A failed or ambiguous publication requires remount recovery.
Read-only mount with pending redo and corrupted records fail closed. As with
WAL2, this assumes effective device sync barriers and detectable torn commit
sectors; it does not guarantee recovery from arbitrary media damage.

The block adapter dispatches existing FatFs metadata scopes to WAL3 when
mounted on a v3 volume. Editor/FileOps retain their higher-level recovery
protocols. The scheduler's existing pending-metadata background worker also
drains WAL3 banks (the historical serial counter is named `WAL2 BACKGROUND`).
The kernel reports `WAL3 EXIT` counts for begin/commit/abort/conflict/full,
peak simultaneous preparing banks, active and pending records.

## Verification

* Full host CTest: 55/55 passed (`build/multi-wal/host-all.log`).
* `multi_transaction_wal3`: two simultaneous preparations and two pending
  banks on one synthetic FAT32-geometry device; private overlay, shared
  readers, exclusive upgrades, cluster-range overlap, stale handles,
  cross-thread preparation under per-call physical gate, no raw writes
  during preparation, bank exhaustion and 13 publication/replay fault
  boundaries. Corruption in a later bank prevents replay of an earlier valid
  bank. Read-only recovery is rejected. Peak four preparing banks, no leaked
  leases/active banks. Expanded descriptor-capacity test also passed separately
  (`host-capacity.log`).
* `multi_transaction_filesystem`: real FAT32 and exFAT WAL3 image pairs;
  existing versioned document, FileOps and metadata locking scenarios with
  persistence checks after remount.
* `multi_transaction_crash_recovery`: 30 abrupt process-exit boundaries for
  mkdir, unlink and cross-directory rename on real FAT32/exFAT WAL3 fixtures.
  The existing 30 WAL2 boundaries also passed.

### Release build and QEMU

Build `build/multi-wal/system-fd968128d579` (BIOS and UEFI artifacts).
Kernel SHA-256 `792D4DC4BC65CE60F7004B1AD52733CCBB90576CA961C9BE04B97A4DA2453872`.
Seven BIOS QEMU cases passed; the first five use stock non-WAL3 regression
fixtures, the final two use actual release WAL3 D: images.

| Scenario | CPU | RAM MiB | WAL3 commits | Peak managed KiB |
|---|---:|---:|---:|---:|
| AHCI cache | 1 | 64 | 0 | 1244 |
| AHCI cache | 4 | 64 | 0 | 1456 |
| AHCI cache | 1 | 8 | 0 | 916 |
| AHCI independent files | 1 | 16 | 0 | 924 |
| AHCI independent files | 4 | 16 | 0 | 1316 |
| Release WAL3 AHCI | 4 | 64 | 14 | 1508 |
| Release WAL3 IDE | 1 | 16 | 10 | 868 |

All runs ended with zero active/pending WAL3 banks, zero invalid/active
metadata leases, and zero live managed-memory blocks. Each WAL3 release
case completed two background applies and verified a durable nonzero redo
payload and all four cleared headers. Peak preparing banks in the guests:
one, consistent with the still-serialized FatFs adapter. The two-worker
multi-bank test is host-only. Compared with the previous release, the 8 MiB
test had 56 KiB less managed RAM (6596 -> 6540 KiB), and the same 916 KiB
peak managed allocation. The four-CPU stock independent-files test reached
two physical workers and 210 remote phases.

Logs: `build/multi-wal/guest-build.log`, `qemu-cache.log`, `qemu-files.log`,
`qemu-wal3/wal.log`, `qemu-wal3-ide/wal.log`. Previous release
`build/metadata-locks/system-3a7f05a92c50` remains unchanged. UEFI image
structure was verified by the build, not boot-tested in these scenarios.

## Remaining integration

The explicit interfaces are kernel-only and cannot yet be reached by two
ordinary Ring 3 file writers on the same volume. FatFs still holds a shared
workspace, mutable allocation counters, directory windows and one writer
handle. Keep that serialization until per-transaction filesystem contexts,
actual allocation integration, process-owned transaction cleanup, and
correct cache invalidation are in place. Independent controller request
queues and general asynchronous data writeback remain separate stages.
No claims about physical power-loss testing or physical hardware support.
