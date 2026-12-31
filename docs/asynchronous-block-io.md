# Stage 20 — Asynchronous Block I/O Manager

## Contract and architecture

The manager is a kernel-private C11 layer (`src/storage/block_io.{h,c}`).
It does not change the Ring 3 file API, the BlockDevice driver ABI, on-disk
formats or the existing filesystem reservation protocol.

* `block_io_submit` validates and queues a caller-owned request without
  running a device callback. `block_io_poll` reports its lifetime;
  `block_io_service` executes one request; `block_io_reap` returns its
  real backend result and makes the descriptor reusable.
* Each configured physical I/O domain has a FIFO with one active request.
  The 32 domains are the existing storage-gate namespace, not a 32-request
  limit. Intrusive queues require no request-pool allocation or per-request
  data copy. A short IRQ-safe metadata lock protects queue and completion
  transitions; it is released before invoking any driver or scheduler.
* Flush is an ordered command, not a flag on a write. The ordinary
  filesystem/cache/WAL path calls the synchronous compatibility adapter,
  which waits for each command's actual completion. WAL write/flush/commit
  ordering and physical-domain reservations are unchanged.
* Mounted devices use a transparent binding adapter in `diskio.c`.
  The underlying driver and partition callbacks are raw, avoiding nested
  submission to the same domain. Cache identities still refer to the raw
  device and absolute LBA so overlapping partition aliases remain coherent.
  Boot discovery, unmounted image formatting/provisioning and hardware
  probe commands retain their existing direct access path.
* A caller must keep its kernel descriptor, kernel buffer, device and
  physical-domain reservation alive through reap. Pending requests may
  be cancelled; active requests cannot be falsely reported as cancelled.
  The filesystem retains its syscall stack and reservation until completion,
  including when termination has been requested. A raw submission must not
  bypass the filesystem's cache, journal or hotplug ownership protocol.

## Execution on x86

When a mounted device is marked remote-safe, a BSP storage syscall already
owns its domain, and an AP is idle, an eligible raw request can be serviced by
the AP on a temporary 16 KiB supervisor stack. The caller sleeps in
`WaitingDisk` until the worker's completion signal. There is no nested AP
dispatch from a storage worker; existing whole-operation AP work is preserved.
The threshold is 32 sectors for transfers; flushes are also eligible.
This is a policy to avoid creating a worker stack for every 512-byte WAL
operation, not a request-size limit. Allocation/worker scarcity falls back
to the normal driver path. No worker stack is allocated on single-core
systems, at boot, or in scheduler/GUI critical paths.

IDE/AHCI/NVMe and USB storage retain their cooperative hardware checkpoints.
On UP the current task may yield/sleep at those checkpoints, keeping its
domain reservation. Small requests, unsupported devices, and early boot
remain synchronous at the driver boundary. The manager does not add
interrupt-driven device completions, NCQ, independent hardware submission
queues, nor a background dirty-data cache; these require subsequent stages.

## Diagnostics and tests

`BLOCK IO EXIT` reports submitted/completed/failed/cancelled requests,
pending and active depths, their peaks, raw worker dispatches, read/write/flush
counts and waits. Clean shutdown checks that every submission completed or
was cancelled and no request remains active or queued.

`asynchronous_block_io` tests no-I/O submission, FIFO and flush ordering,
queued cancellation and active drain, simultaneous independent domains,
128 queued descriptors, failure/offline/read-only propagation, and the
mounted disk adapter. The existing FAT32/exFAT, cache, WAL1/WAL2/WAL3 and
transaction mutation tests remain in the suite.

The QEMU regression script `tests/wal-qemu.ps1 -RequireBlockIo` checks
balanced request accounting, zero live requests, actual read/write/flush,
and no AP dispatch on a single-core VM, in addition to the durable journal
and memory cleanup checks. `-RequireParallelBlockIo` additionally requires
at least two simultaneously active requests and actual AP dispatch.

### Verified build (2026-12-31)

* Final BIOS/UEFI release: `build/async-block-io/system-79cb8a961ba9`.
  Kernel 507904 bytes (496 KiB, same padded size as the stage 19 checkpoint).
  SHA-256 `7D21207226A9DC8760A3EF792E249071BB7942C61913A51BFB022174A34F0843`.
  ABI 38 / syscall ABI 36 unchanged. Independent FAT32/GPT/ESP verification passed.
* Host build and CTest: 57/57 passed after the final shared-domain dispatch
  safeguard (including all crash-recovery tests); `final-host.log`,
  `final-ctest.log`, `final-guest.log` under `build/async-block-io`.
* QEMU WAL3/exFAT cache, concurrent save/copy, Recycle, Undo/Redo and
  clean shutdown, including strict parallel block activity for both AHCI runs:

| Profile | CPUs | RAM MiB | Requests completed | AP dispatches | Peak active requests | Explicit WAL3 commits | Peak managed KiB |
|---|---:|---:|---:|---:|---:|---:|---:|
| AHCI | 4 | 64 | 21732 | 668 | 2 | 106 | 1516 |
| AHCI | 4 | 16 | 31287 | 668 | 2 | 106 | 1192 |
| IDE | 1 | 16 | 22921 | 0 | 1 | 78 | 940 |

All requests completed with zero failures in these scenarios. All three
profiles ended with zero live requests, transaction banks, and allocated
memory blocks. IDE reported 67 cooperative yields and 6 hardware-wait
sleeps. The observed request counts vary with scheduling and polling and
are not throughput benchmarks. The two active requests represent separate
I/O domains, not multiple queued hardware commands on one controller.
Logs: `final-ahci64/wal.log`, `final-ahci16/wal.log`, `final-ide16/wal.log`.

The earlier candidate passed the same three WAL profiles and stock NVMe,
Recycle GUI and XHCI mount/copy/detach/reconnect tests. All stock groups
were repeated on the final image:

* `final-nvme.log`: two namespaces, text and executable byte-for-byte
  copies, single-namespace offline D, clean DMA shutdown.
* `final-recycle-manager.log`: graphical Files/Recycle operations, clean
  application, window, surface, memory and VMM teardown.
* `final-usb-storage.log`: XHCI exFAT mount, copy to/from USB,
  detach/reconnect, independent 82-byte content verification.

One preliminary NVMe test invocation omitted the required `-Nvme` switch
and stopped before running the guest; the corrected invocation and final
retest passed. 38 disposable disk image copies from successful runs
(7.25 GiB logical size) were removed after verification. Logs, seed images,
release builds and the previous stage checkpoint were kept.

Hardware interrupts for asynchronous completion, intra-controller
command queueing, and long-running physical hardware stress/benchmarking
remain unverified or future work. No commit or push; previous checkpoint
and user disk images retained.
