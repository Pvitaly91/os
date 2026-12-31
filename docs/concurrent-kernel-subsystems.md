# Concurrent Kernel Subsystems (syscall ABI 36)

This stage adds actual AP-side subsystem operations on top of the SMP Ring 3
dispatcher. No public syscall number, wire layout or capability was changed.
There is no global kernel lock. Blocking kernel continuations still belong to
the BSP; the AP never calls a BSP-only scheduler or accesses its task table.

## Execution and ownership

| Subsystem | Local operations on an AP | Operations retained by BSP |
| --- | --- | --- |
| IPC | Find, Send, Reply, Receive with zero timeout | Open/close, blocking receive, RPC reservation and wait, FileOps request policy, scheduler wake |
| Shared memory | Authorized SharedInfo snapshot | Create, grant, map, unmap, retire, physical backing and PTE changes |
| Synchronization | Zero-timeout Wait, Signal without queued waiters, Reset, Info | Create, grant, close, blocked waits, waiter expiry/handoff, abandoned mutex cleanup |
| Memory | Stats, MemoryDetails | New virtual mappings, page-table changes, address-space destruction |
| File notification | FileWatch with zero timeout, consistent generation snapshot | Publication, blocking watch, all filesystem and block-device I/O |

The scalar capability policy is checked before any AP dispatch. Service
contexts carrying PanelService, DisplayService or WmService remain brokered.
User requests are copied, checked and validated against the active CR3; output
buffers are checked before side effects. AP execution uses the pinned process
ID rather than `currentTask()`. The existing FileOps request type always goes
through the BSP broker to preserve its extra program-specific authorization.

Each subsystem uses an independent spinlock. An AP tries the relevant lock
once and falls back to the BSP without changing state if it cannot acquire
it. This is particularly important for Shared Memory: the BSP may hold the
registry lock while quiescing user address spaces for mapping changes. AP
readers never spin on that lock. No AP modifies the shared registry or returns
a raw kernel object pointer. BSP-only surface backing consumers retain the
existing ownership and lifetime rules.

IPC queue mutations and lookup/close are serialized under the IPC lock.
AP send/reply does not touch the scheduler; BSP checks `ipcPending()` as part
of dispatch and timer processing, including authenticated reserved RPC replies.
The IPC lock is released before sleeping or waking a BSP task. A sync wait
releases the registry lock before suspension, while BSP interrupts stay off
until the waiting state is published. AP signals cannot hand off a waiter.

The file notification lock covers only the update or copy of the 26-drive
generation table, never actual disk I/O. Memory statistics use the existing
physical allocator lock. BSP registry allocation/release can enter the
physical allocator, but no physical allocator operation enters a registry.
AP operations hold at most one subsystem lock. Shutdown disables the new AP
subsystem path before BSP starts draining tasks; in-flight operations finish
before address-space eviction. On a single CPU the BSP skips SMP locks and
uses the original service semantics.

## Regression workload

SYSCALL.APP (`T`) and its IPC.APP peer use the public API to map the same
shared page and each perform 512 mutex-protected increments. The expected
final value is exactly 1024. They also validate shared/sync metadata, memory
details, IPC FIFO token/payload identity, RPC reply authentication, stale
shared handles after scratch allocations and file notification snapshots.
The client verifies 32 RPC echoes after the workload. The QEMU group runs
with background CPU tasks and requires per-subsystem AP completion counters
on SMP boots and none on the UP boot. Counters include calls returning API
errors as well as successful calls; the independent application checks
verify the successful results. They are not CPU speed benchmarks.

```powershell
Set-Location D:\DEV\CPP\OS
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\concurrent-kernel -RamMiB 64 -Cores 4

$env:OS_QEMU_STOCK_GROUP='smp-subsystems'
$env:OS_SMP_SUBSYSTEM_ROUNDS='12'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\concurrent-kernel
Remove-Item Env:OS_QEMU_STOCK_GROUP,Env:OS_SMP_SUBSYSTEM_ROUNDS
```

## Verified candidate

`build/concurrent-kernel/system-03aa33bf140e` (release); `kernel.bin` SHA-256:
`57FC60B2F452E3DA463D0BD7210CED408A21955A8F07728CEE726C4D83236DDE`.
Host tests: 43/43 passed after the final source changes.

Extended run (12 iterations on each CPU configuration; 64 MiB RAM):

| Metric | 1 CPU | 2 CPUs | 4 CPUs |
| --- | ---: | ---: | ---: |
| Correct protected increments | 12,288 | 12,288 | 12,288 |
| RPC echoes verified | 384 | 384 | 384 |
| AP IPC calls | 0 | 4,188 | 6,744 |
| AP shared info calls | 0 | 2,637 | 4,187 |
| AP synchronization calls | 0 | 7,805 | 12,402 |
| AP memory detail calls | 0 | 2,604 | 4,136 |
| AP file watch calls | 0 | 1,024 | 1,537 |
| Peak managed physical memory (KiB) | 1,132 | 1,180 | 1,220 |
| Live tasks and allocated blocks at shutdown | 0 | 0 | 0 |

The original SMP kernel stress also passes (72 CPU tasks, 48 deliberate
PROBE faults captured on APs, no live allocations). Passed guest groups:
`ipc` (IPC/SHM/sync, including fault and abandoned mutex cleanup),
`clipboard-library`, `fileops`, `scheduler`, `ring3`, `windows`,
`smp-kernel`, `smp-subsystems`, `smp` BIOS 1/2/4/8 CPUs and PIC fallback,
and `smp` UEFI 4 CPUs. Evidence: `build/concurrent-kernel/*.log`, with
`stress-extended.log` containing the extended workload results.

## Remaining work

Do not treat this as a fully parallel kernel. Parallel PTE mutations and
actual filesystem/block-device operations require further changes to VMM
ownership and the serialized FatFs/storage transaction model. Independent
blocking kernel continuations and per-CPU kernel run queues have not yet
been implemented. No physical hardware or multi-hour soak was tested, and
no performance improvement is claimed from the AP operation counts alone.
