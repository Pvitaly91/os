# Fine-grained metadata groundwork (WAL2)

This is an incremental safety checkpoint, not an assertion that FatFs has
become a fully concurrent same-volume filesystem. SYSTEM.LIB and the
existing file syscalls are unchanged.

## Separated metadata reads

FatFs R0.16 now keeps independent, clean sector windows for FAT and exFAT
allocation bitmap lookups. The existing mutation/directory window remains
authoritative if it aliases either read window. Successful writes invalidate
aliases, and a remount invalidates all windows. FAT mirroring and FSInfo
write failures are propagated rather than silently ignored. This avoids
some directory-window eviction, without allowing simultaneous mutations
of shared FATFS state.

## WAL2 transactional metadata

Only explicitly provisioned, freshly formatted volumes use WAL2.
`mkimages pair-wal2` creates both FAT32 and exFAT fixtures; newly built
release D: images use WAL2. The system boot volume C: and unmarked external
media retain their old format. WAL1 volumes remain supported.

Outside the filesystem's declared geometry, the WAL2 tail holds:

* A single commit sector.
* 32 map sectors, each storing 32 entries of target LBA, payload CRC and
  reserved field.
* 1024 redo payload sectors (each 512 bytes).
* A checked format footer.

Total reservation: 1058 sectors (529 KiB). No on-the-fly repartitioning,
formatting or migration of user media is performed. The map is disk-backed
and just one map sector per bound volume is resident.

The serialized storage domain owns a batch for mkdir, unlink, rename and
new/append writer scopes. Writes stage noncontiguous sectors and collapse
repeated updates to the same sector. Reads see the overlay. Full-sector
data for new files/append remains ordered before metadata publication.
The private scratch-file data buffer retains its existing drain barriers.

At scope completion, check the full descriptor/payload set, sync staged
data, write a checksummed commit header, and sync again. Until that point,
home metadata is unchanged. After publication reads still see the overlay;
applying it is idempotent. Replay checks every descriptor and payload before
writing any home sector; sync home writes before clearing the commit record.
Mount repeats pending redo before exposing the filesystem. Damaged records
and read-only volumes with pending redo fail closed.

Overflow rejects a transaction instead of silently splitting an otherwise
atomic operation. The maximum is 1024 unique staged sectors, not 1024 file
data sectors. Very large/fragmented operations may exceed it. The design
assumes the block driver's sync is an effective persistence barrier and
does not guarantee recovery from arbitrary media failure or torn commit
sector writes. Legacy media do not gain WAL2 atomicity automatically.

## Asynchronous application

The scheduler polls committed redo records and reserves their physical I/O
domain before applying them. Remote-safe storage can run on an idle AP
with its own bounded supervisor stack. UP/legacy controllers only perform
the idle BSP fallback when there is no ready task. Further mutation and
explicit CTRL_SYNC can drain a pending record immediately. Shutdown waits
for active replay; hotplug scanning cannot detach its device while the gate
is held. Scheduler counters report completed, failed and active background
applies.

This is deferred durable **metadata** writeback. It is not a general dirty
file-data cache surviving arbitrary syscalls, and at most one published
WAL2 batch per volume is outstanding. No new AHCI/NVMe request queue or
independent FAT/directory mutation locks are claimed. Physical-domain
parallelism remains the existing controller-dependent mechanism.

## Tests

* WAL2 memory fixture: fault injection at 12 write/sync boundaries, including
  simulated partial home writes; duplicate sector updates; read-your-writes;
  abort; corruption; read-only recovery rejection; capacity rejection.
* Fresh FAT32/exFAT WAL2 pairs: versioned document and FileOps fixtures.
* Fresh FAT32/exFAT WAL2 pairs: 30 abrupt process-exit boundaries
  (mkdir/unlink/cross-directory rename, 5 sync points, 2 filesystems).
* Actual release WAL2 D: in QEMU AHCI, 4 CPU, 64 MiB: filesystem cache
  diagnostic passed, two background applies completed, no failed/active
  writes, zero surviving memory blocks at clean shutdown.
* The same release WAL2 check in QEMU IDE, 1 CPU, 16 MiB also passed:
  two background applies, zero errors/active work, zero live memory
  blocks; peak managed allocation 868 KiB.
* Final host regression: 51/51 CTest tests passed, including the 30
  metadata-crash boundaries. Earlier runs encountered formatter failures
  while disk space was exhausted; final run completed successfully.
* Stock QEMU regressions: AHCI cache (1/4 CPU 64 MiB, 1 CPU 8 MiB),
  and concurrent files (1/4 CPU 16 MiB) all passed. The four-CPU
  independent-disk test reached two simultaneous physical workers,
  210 remote phases; that is not evidence of same-volume write concurrency.

Build: `build/fine-metadata/system-a6159445a19c` (BIOS and UEFI artifacts).
Kernel SHA-256:
`77116C5FF86AD57E3C84B316A140B8BE6B9A91F5AC398FA80AEDBC667BF182D9`.
Logs: `build/fine-metadata/host-all.log`, `qemu-cache.log`,
`qemu-files.log`, `qemu-wal2/wal.log`, `qemu-wal2-ide/wal.log`.
Seven QEMU cases passed in total. Disposable images for successful checks
were removed after preserving logs, while the release images were kept.
The previous release checkpoint remains available. Local changes only.
Physical hardware, actual power-loss behavior and broad sustained-load
performance have not been checked.

## Remaining

Before simultaneous same-volume writers are enabled, separate mutable FAT,
bitmap and directory state; give each transaction isolated sector ownership
and allocation reservations, define ordered fine-grained locking, and
introduce a multi-transaction journal. Then introduce independent controller
request queues with safe cancellation/completion and a bounded data writeback
cache with explicit durability and eviction rules. Keep serialized mutation
until those mechanisms have passed concurrency and power-failure tests.
