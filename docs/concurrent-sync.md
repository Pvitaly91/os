# Concurrent Synchronization Manager - stage 4

## Architecture

The public SYSTEM.LIB v1 ABI, syscall numbers, object handles, ACLs, status
codes, and Mutex/Semaphore/AutoEvent/ManualEvent semantics are unchanged.

- The registry lock protects object identity and lifetime. Each slot has an
  independent persistent spinlock. An object lease validates the handle,
  pins its slot under the registry lock, and releases the registry before
  accessing grants, ownership, permits, event state or the FIFO. Close and
  teardown take the registry before the slot and cannot recycle an object
  while a lease is active.
- APs use nonblocking try-lock and defer contention before mutating object
  state. Ready waits (including nonzero timeouts), signals, reset and info
  can complete on APs. Unavailable blocking waits, creation, grant and
  retirement remain brokered on BSP. No lock is held across suspension.
- Each waiting task has a kernel completion record indexed by scheduler slot.
  The FIFO waiter contains its slot ticket; task ID validates the ticket.
  Publication occurs while holding the associated object lock. Completion
  is an atomic store after FIFO removal and any ownership/permit transfer.
  The BSP scheduler alone updates TaskState. It checks the completion even
  if an AP signals between enqueue and suspension; completion may outlive
  the closed object. Timeout/cancellation is arbitrated by the same slot
  lock, and teardown cannot recycle a task's record until outstanding
  publishers are done.
- A signal on an AP that completes one or more waits sends a fixed LAPIC
  wake IPI (vector F3) to BSP after releasing the object lock. It acknowledges
  the interrupt without modifying task state inside the ISR. The next safe
  scheduler pass consumes published completions; PIT polling is the fallback.
  An IRQ arriving while BSP is already busy is not a guarantee of immediate
  dispatch. On UP/PIC no AP notification or SMP locking is needed.
- The scheduler no longer searches all objects to poll a blocked task. The
  normal poll tests one record; expiration/interruption looks up only its
  handle, and delivery wakes its scheduler slot directly.
- Lock ordering: registry -> slot; no reverse acquisition, no AP blocking on
  a BSP lock, no scheduler call while holding a lock. Nonrecursive mutex
  acquisition by the owner returns Busy. Tests exercise a circular two-mutex
  dependency with bounded waits, verify timeout recovery, and exercise
  owner fault, abandonment, close, shutdown and cleanup. This is not a general
  deadlock detector for arbitrary user-space locking graphs.

Capacity remains 16 live sync objects and up to app::MaxTasks FIFO waiters
per object. The queue ticket adds four bytes per reserved waiter (4 KiB in
the full registry at 64 tasks); per-task completion records are fixed kernel
metadata. The registry is allocated only when needed and released when empty.

Diagnostics: SMP SYNC reports local AP wait/signal calls, successful ready
timed waits, waiter completions (handoff or expiry) and broker deferrals.
SMP SYNC IPI reports sends and receipts. SYNC CONCURRENT reports completed
SMP object leases, peak simultaneous leases, active leases and pending wait
records. Peak >=2 proves independent object operations overlapped, not a
measured speedup versus the previous kernel.

## Build and acceptance

Host build: build/concurrent-sync/system-40450b7ba1aa, 43/43 host tests.
The initial host run encountered temporary disk-image creation failures
in two filesystem tests; removing obsolete acceptance-only disk images
resolved the issue and the complete host suite was rerun successfully.
Guest final: build/concurrent-sync/system-60a9277d97d4 (BIOS and UEFI media).
Kernel SHA-256: DFFC19B9D310A4670AAD29318599FCB9F80D2E7971CA929FF4A1E09546A815CD.
SYSTEM.LIB SHA-256: 60F2D46F072064543C44CE929C55DB5434C9C3CBE1AE3D3EA90712D316C3C8BF
(byte-identical to the previous IPC and shared-memory stages).

The smp-sync QEMU group uses two Ring 3 participants through public API
calls: private mutex/semaphore/manual event operations; shared auto-event
and semaphore queued handoff; contention on a shared mutex; mutual timed
mutex waits; shared counter accuracy and the existing IPC/SHM workload.
Five rounds per profile, 64 MiB RAM:

| CPUs | AP wait | AP signal | Ready timed waits | AP completions | Deferrals | Peak | IPI received |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| 2 | 7053 | 5606 | 5629 | 31 | 92 | 2 | 31 |
| 4 | 6765 | 5378 | 5395 | 36 | 134 | 2 | 36 |
| 8 | 7117 | 5649 | 5678 | 17 | 112 | 2 | 17 |

All four profiles passed and shut down with zero remaining sync objects,
waiters, held mutexes, active leases, completion records and allocator blocks.
The measured peak proves overlapping object leases. No wall-clock throughput
claim is made.

Run the final candidate in PowerShell 7:

```powershell
Set-Location 'D:\DEV\CPP\OS'
$env:OS_QEMU_STOCK_GROUP='smp-sync'
$env:OS_SMP_SUBSYSTEM_ROUNDS='5'
.\tools\vm.ps1 -NoBuild -Test -SystemBuild .\build\concurrent-sync\system-60a9277d97d4
```

Evidence: build/concurrent-sync/host-full-retry.log, final-build.log,
final-smp-sync.log, final-results.txt and acceptance logs. No physical
hardware or multi-hour stress testing was conducted.

Additional final-candidate acceptance groups all passed: ipc (including
3 MiB synchronization and read-only faults), system-api, smp-ipc (three
rounds for each of 1/2/4/8 CPUs), smp-shared-lifetime, clipboard-library,
fileops, and smp-sync-lifetime (4 CPUs / 64 MiB, text and graphics).
The latter explicitly verified blocked-task close, mutex-owner fault and
abandonment, shutdown interruption and zero leaked wait records. Its two
intentional owner faults were handled on BSP; no claim of an AP fault in
that particular scenario is made. See final-<group>.log and final-results.txt.
