# Transactional FatFs & Cluster Allocator

This checkpoint connects the WAL3 block engine to the actual FatFs allocator
and to the phased document-save path. The existing SYSTEM.LIB/file syscall ABI,
FAT32/exFAT disk formats, and compatibility path for WAL1/WAL2 and non-journaled
volumes are unchanged. The release system C: remains in its previous format;
new release D: images are provisioned with WAL3. No migration of existing media.

## Private FatFs contexts

`FatVolume::prepareAppend` copies the mounted geometry into a local `FATFS`
context and discards all inherited FAT, bitmap and directory sector windows.
It begins a generation-checked explicit WAL3 transaction, selects the overlay
for the disk I/O adapter, and temporarily exchanges the registered FatFs context.
It opens an existing file, checks its expected size, seeks to the end, writes a
bounded chunk, closes the `FIL`, restores the primary context and deselects the
overlay. No `FATFS`, `FIL` or stack pointer is retained by a prepared transaction.
All calls run under the existing physical-domain storage gate and relevant
metadata leases. Only the selected operation sees its own private data;
ordinary reads still observe committed sectors.

The allocator reserves each newly discovered free cluster using the actual
WAL3 reservation mechanism before marking it allocated. Allocation sector
claims prevent conflicts in FAT tables, exFAT bitmaps and directory entries.
A private context must not publish a stale free-space estimate: it uses an
unknown FSInfo/PercInUse value when allocation changes. After commit, the primary
context invalidates its sector windows and free-count estimate, and the block
cache is invalidated. A later free-space query recomputes the actual count.

`PreparedAppend` carries the transaction token and caller owner. `finishAppend`
checks the volume and owner before publishing or aborting. Conflicting claims
fail closed; a failed preparation aborts its bank instead of leaking logical
cluster reservations. An ambiguous publication marks the filesystem for
recovery. Ordinary implicit mutations and remount are not permitted while
explicit preparations are active. Legacy volumes return unsupported for the
private adapter and retain their previous implementation.

## Integration and cancellation

`Files::stepSave` uses the private transaction for each scratch-file append on
WAL3 when the adapter is available; unsupported/busy preparation may use the
legacy path when no private bank remains. The existing document journal and
version checks remain authoritative for publishing or recovering the complete
file. The phased syscall associates the save with the current task ID. A
termination request is observed between save phases and before publication;
the scheduler defers reaping a task while its storage syscall owns a live
context. The existing rollback path is used before the syscall exits. The
accepted termination is honored at the syscall boundary. This does not make
an already committed publication undoable.

## Boundaries

* Independent `prepareAppend` calls can retain two disjoint prepared overlays
  on a single volume, with publication deferred until separate `finishAppend`
  calls. The production `stepSave` still keeps its physical-domain gate across
  the pair of calls. This is not unrestricted parallel writes by Ring 3 apps.
* Allocation claims remain sector-granular. Files allocated in the same table
  or bitmap sector can conflict; the current implementation does not merge
  independent bit/entry updates in a sector. Shared summary sectors can also
  conflict. The private adapter is an append operation (existing files), not a
  general transactional replacement for all FatFs operations.
* The existing chunk size is 16 KiB, not a document size limit. WAL3 bank
  count and descriptor capacity are unchanged. Preparation uses a local FatFs
  context and disk-backed redo, not whole-file RAM buffers.
* FileOps, create/delete/rename and small/single-core document paths have not
  all been migrated to this private adapter. There is no public transaction
  handle for arbitrary Ring 3 applications. The per-process cancellation
  change is cooperative at safe storage boundaries; direct forced process
  termination during an active private phase has not been stress-tested.
* Independent hardware request queues, overlay scheduling between app calls,
  general asynchronous Write-Back Cache and real power-cut/hardware tests are
  still separate stages. Preserve the existing physical gate for safety.

## Verification

Host test `multi_transaction_filesystem` now includes `transactional-fat-write`
and `transactional-fat-verify` on fresh actual FAT32/exFAT images. Tests prepare
appends in different directories with two owner IDs; check old committed data
while both transactions prepare; reject a conflicting same-file append and a
wrong-owner finish; reject an implicit mkdir; publish both; verify allocated
cluster rollback and free-space accuracy; commit another allocation and a
phased save; reopen images in a separate process and check exact file bytes.
The WAL3 statistics test requires at least eight explicit commits across the
pair, including the two phased saves, and zero active/pending banks at exit.
Existing WAL2/WAL3 crash-recovery tests remain in the full host suite.

### Final build and results

Build `build/transactional-fat/system-82c4e6a81277` (BIOS and UEFI artifacts).
Kernel SHA-256 `4E4BF9C41EA34D5F265B27FD9F22052324A2D21D5BC106DB2CB0698375FA4B9F`.
Full initial build and final incremental host rebuild succeeded: 55/55 CTest
cases passed, including the strengthened explicit-commit assertion. The final
BIOS QEMU matrix passed seven cases:

| Scenario | CPU | RAM MiB | Explicit WAL3 commits | Peak managed KiB |
|---|---:|---:|---:|---:|
| AHCI cache (legacy fixture) | 1 | 64 | 0 | 1308 |
| AHCI cache (legacy fixture) | 4 | 64 | 0 | 1456 |
| AHCI cache (legacy fixture) | 1 | 8 | 0 | 916 |
| AHCI independent files (legacy fixture) | 1 | 16 | 0 | 924 |
| AHCI independent files (legacy fixture) | 4 | 16 | 0 | 1316 |
| Release WAL3 AHCI | 4 | 64 | 4 | 1508 |
| Release WAL3 IDE | 1 | 16 | 0 | 868 |

The actual release AHCI D: test exercises Ring 3 `FileSave`, verifies data
through subsequent unaligned reads and asserts a nonzero explicit commit count
(`-RequireExplicit`). It reports 14 total WAL3 commits, including four explicit;
IDE reports ten legacy-path commits. Peak guest banks still preparing: one.
All cases report zero live managed blocks, and both WAL3 cases verify nonzero
redo payload, cleared headers, zero active/pending banks and two successful
background metadata applies. The four-CPU legacy simultaneous-file workload
reports two active physical workers and 210 remote phases. The single-core
16 MiB IDE path intentionally does not use the SMP phased save.

An initial AHCI run, performed alongside another QEMU test batch, reported an
AHCI command failure and did not pass. Its independently repeated run and the
final instrumented run both passed; the cause of the original failure was not
established. Logs retained for investigation. UEFI image structure was checked
at build time; these seven tests booted through BIOS. No physical hardware or
long-duration/power-cut tests were performed.

Logs: `build/transactional-fat/build.log`, `host-final.log`, `guest-final.log`,
`final-cache.log`, `final-files.log`, `final-wal3-ahci/wal.log`,
`final-wal3-ide/wal.log`; original failure `qemu-wal3/wal.log` and retry
`qemu-wal3-retry/wal.log`. Previous release `build/multi-wal/system-fd968128d579`
remains unchanged. The next architecture step is a conflict-aware transaction
scheduler that may release the physical gate between preparation and commit,
then gradually migrate FileOps and ordinary file mutations.
