# Concurrent IPC Manager — stage 3

## Architecture

The public SYSTEM.LIB v1 ABI, syscall numbers, wire records and IPC queue
capacity (4 normal messages plus one reserved RPC response) are unchanged.
The new kernel uses:

- A registry lock for endpoint names, ownership and slot lifetime.
- One persistent kernel spinlock per mailbox slot, not mapped into userspace.
  A queue transaction resolves endpoints under the registry lock, obtains
  their slot locks in index order and drops the registry lock before
  copying or mutating FIFO/RPC payloads. Self-send locks only once.
- AP operations use try-lock exclusively; contention defers to BSP before
  any message/reservation mutation. BSP can wait only for bounded queue
  operations which never acquire the registry again or call the scheduler.
  The BSP keeps interrupts disabled until the final slot lock is released.
- Endpoint teardown holds the registry and waits for its slot lease before
  clearing identity; remaining reserved callers are marked disconnected
  under their own locks. A same-PID reopen cannot revive an old RPC.
  An already committed response survives peer closure; late replies cannot
  pollute the FIFO. The entire table is freed only after the last endpoint
  closes, after all its queue leases have ended.
- An AP can fulfill a receive with a nonzero/forever timeout immediately
  when a message is already queued. Empty blocking receives and reserved
  calls use BSP waiting/deadline handling. No AP directly changes task
  state. The scheduler rechecks readiness after publishing WaitingIpc;
  timeout cancellation atomically excludes late replies, and ordinary FIFO
  messages do not wake a reserved-RPC waiter.
- Existing reserved service-name and FileOps request policies are retained
  by brokering those operations on BSP. No user ABI/capability changes.
- The registry still bounds endpoint count by app::MaxTasks. It is not
  lock-free or a fully AP-resident blocking syscall implementation.

Per-AP SMP IPC counters report successful send, receive, reply, ready
blocking receives (subset of receive), and broker deferrals. IPC CONCURRENT
reports completed SMP queue leases, peak simultaneous leases and active
leases. Scheduler readiness polling is excluded from these measurements.
Peak >=2 proves simultaneous independently locked queue transactions,
not a wall-clock throughput improvement. No CPU benchmark claim is made.

## Tests

Host tests: 43/43, including FIFO order/wrap, payload copy, capacity,
reserved reply, peer close and same-PID reopen, response committed before
peer closes, stale response rejection and endpoint cleanup.
Host full-build candidate: system-627050d6d43b; final guest builds reused
the unchanged host tools.

Final candidate: build/concurrent-ipc/system-047f6cfc1da5.
Kernel SHA-256: 9A74B509C39A2A145EA7DD051657F448FE893ACDACA3F68474869795BB0BA283.
SYSTEM.LIB SHA-256: 60F2D46F072064543C44CE929C55DB5434C9C3CBE1AE3D3EA90712D316C3C8BF
(byte-identical to stage 2).

The smp-ipc group uses two independent Ring 3 participants through
SYSTEM.LIB. Each exercises its own queue, full FIFO rejection, ordered data,
ready timed receives, empty nonblocking and timed reads, a shared mutex
counter, small/large shared buffer lifecycle, grant/revoke, and RPC
close/reopen. A shared readiness handshake prevents control messages from
contaminating the self-loop queues. 3 rounds per profile, 64 MiB RAM:

| CPUs | AP send | AP receive | AP reply | AP ready wait | AP defer | Peak |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0 | 0 | 0 | 0 | 0 | 0 |
| 2 | 2750 | 2777 | 40 | 2777 | 153 | 2 |
| 4 | 3656 | 3690 | 46 | 3690 | 167 | 2 |
| 8 | 2980 | 3014 | 44 | 3014 | 152 | 2 |

Every profile passed, including shared-memory AP operations and revocation,
and ended with zero IPC endpoints, queued messages, active queue leases,
shared objects/mappings and allocator blocks.

Reproduce in PowerShell 7:
```powershell
Set-Location 'D:\DEV\CPP\OS'
$env:OS_QEMU_STOCK_GROUP='smp-ipc'
$env:OS_SMP_SUBSYSTEM_ROUNDS='3'
.\tools\vm.ps1 -NoBuild -Test -BuildRoot .\build\concurrent-ipc
```

Evidence: build/concurrent-ipc/build.log, final-build2.log,
final-smp-ipc.log, and acceptance logs in the final candidate directory.
No physical hardware or multi-hour stress testing has been performed.
Additional final-candidate QEMU regression groups: ipc, clipboard-library,
fileops, system-api, and smp-shared-lifetime all passed. This includes text
and GUI paths, 3 MiB low-RAM IPC/synchronization, reserved RPC under a full
normal queue, fault/owner-exit cleanup, and system/library compatibility.
Logs: build/concurrent-ipc/regression-<group>.log.
