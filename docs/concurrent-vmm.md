# Concurrent Virtual Memory Manager

## Architecture

The x86 VMM now supports concurrent private heap allocation and release in
distinct Ring 3 address spaces. The scheduler owns the execution lease of each
CR3: a process is not executed on two CPUs concurrently. The AP syscall path
uses the current, scheduler-owned CR3 and task ID, and a per-address-space heap
transaction. It does not invoke the BSP quiescence broker for private mappings.
The physical page allocator remains synchronized by its existing short pool
metadata lock. The shared VMM telemetry lock protects only transaction counters.

Heap operations reserve missing page tables before allocating data pages,
support physically scattered backing, and roll back on allocation failure.
Unmapping clears the PTEs and flushes the local CR3 before releasing backing
frames. Empty tables are removed from the directory and the paging-structure
cache is flushed before releasing their frames. The scheduler evacuates a CR3
before BSP modifications of a foreign address space or its destruction. Shared
mappings, library mapping, kernel aliases, device mappings and address-space
registration/destruction still use the existing BSP path and quiescence barrier.
This is not concurrent multi-thread execution within a single address space.

AP heap requests are handled locally up to 256 pages (1 MiB) per request. Larger
requests use the existing BSP continuation without changing the public API or
its allocation limit. An AP free examines the block only up to this budget
before deferring. This is an interrupt-latency policy, not a hardware or process
memory limit. Private metadata contention is not resolved by waiting on the
BSP. The physical pool and APIC scheduling policies are unchanged.

Per-space resident-page counts include the page directory, private page
tables, private user pages and writable library backing (shared read-only
library pages and shared data are not double-counted). The committed counter is
published atomically, allowing Task Manager to sample RAM without traversing
page tables that an AP might concurrently free. A separate reference walk at
process destruction verifies the count under quiescence.

## Acceptance evidence (2026-12-30)

Candidate: `build/concurrent-vmm/system-c02d5d16b381`
Kernel SHA-256:
`EF4102C9A3A4E2630D61CB20AD57B37D2361E4E1D76547144490B7D2B4761F16`

Host: 43/43 tests passed in the initial host build; later guest-only builds
corrected the guest code and workload. The regression candidate
`system-318d413bb670` has a byte-identical kernel. All 11 selected QEMU groups
passed: memory (including 8 MiB fragmentation), ipc, clipboard-library,
scheduler, ring3, windows, task-manager, applications, smp-subsystems,
smp-kernel and smp. Logs: `build/concurrent-vmm/reg-*.log`.

Dedicated QEMU group `smp-vmm` on the final candidate, 64 MiB per guest,
three batches of eight probes per CPU configuration:

| CPUs | AP alloc | AP free | AP rejected | BSP deferrals | AP stale-access faults | Peak overlapping VMM transactions |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0 | 0 | 0 | 0 | 0 | 0 (SMP metrics disabled) |
| 2 | 3057 | 3083 | 2867 | 36 | 6 | 2 |
| 4 | 3074 | 3099 | 2880 | 36 | 6 | 3 |
| 8 | 3073 | 3099 | 2880 | 36 | 6 | 4 |

Each batch checks four normal workers (128 allocation/free iterations per
worker), two deliberate reads after freeing a mapped page and two deliberate
faults while retaining a 1 MiB allocation. The test also checks unique
sentinels, zero-initialized pages, PDE boundary crossing, invalid interior
and double frees, large-request fallback, process receipts, task-private
physical-page counts and hidden CR3 addresses from an unprivileged client.
All 96 probes completed with the expected 48 deliberate faults, including
18 stale-access faults recorded directly in the AP trap. Every guest finished
with zero live VMM directories and zero allocated physical blocks. The eight
CPU guest peaked at 19724 KiB (~19.26 MiB) managed RAM. These are workload
observations, not general performance benchmarks. The UP metrics do not track
heap transaction overlap.

Final test log: `build/concurrent-vmm/stress5.log` (all four configurations
PASS). A previous guest diagnostic incorrectly expected physical CR3/RAM
details in the basic unprivileged task-list response; the final test uses the
dispatch count, hides CR3, and checks memory statistics via the public
MemoryDetails API. The Task Manager snapshot supplies privileged RAM metrics.

Reproduce in PowerShell from the project root:

```powershell
$env:OS_QEMU_STOCK_GROUP = 'smp-vmm'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -SystemBuild .\build\concurrent-vmm\system-c02d5d16b381 -QmpPort 4496
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

Launch the final candidate interactively:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\concurrent-vmm -RamMiB 64 -Cores 4
```

Physical-machine validation, multihour stress and general same-address-space
TLB shootdown for concurrent threads remain outside the verified scope.
