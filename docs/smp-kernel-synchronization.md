# SMP Kernel Synchronization (ABI 36)

For the subsequent AP-side IPC, shared-memory, synchronization and notification
operations, see [Concurrent Kernel Subsystems](concurrent-kernel-subsystems.md).

This stage extends the parallel Ring 3 scheduler with bounded concurrent Ring 0
execution, per-AP user dispatch queues and synchronized physical memory metadata.
It does not introduce arbitrary concurrent kernel continuations.

## Ownership and synchronization

- Each AP has a spinlock-protected intrusive FIFO of runnable user contexts.
  BSP remains the task-table owner and dispatcher. It selects the AP with the
  fewest outstanding contexts; ties rotate. A core busy on a dedicated compute
  request is excluded. The queues grow with the admitted tasks and available RAM.
- One supervisor-only context page per remotely dispatched task is reused across
  slices. It is released at task exit or under memory pressure (fewer than 32
  free physical pages). A failed context allocation falls back to BSP.
- APs execute Current, Version, Capabilities, Ticks and CurrentCpu locally,
  including capability checks, and return directly to the same user frame.
  Stats takes a synchronized physical allocator snapshot. SmpCompute uses local
  execution up to 200,000 iterations, with a checked writable user buffer;
  longer requests use the existing broker. Privileged GUI service contexts
  remain brokered. CurrentCpu (0x0310) reports the executing APIC ID, not affinity.
- `smp_lock.hpp` provides an x86 atomic exchange spinlock and IRQ-saving guard.
  Physical PagePool allocation, release and queries use the same lock whenever
  the SMP user scheduler is enabled. Memory zeroing and virtual-memory mapping
  occur outside this lock. The single-CPU path avoids acquiring the lock.
- No subsystem lock may be held through an IPI/quiescence wait, a scheduler
  call, device I/O, or address-space destruction. Queue locks are released before
  executing a task, allocating memory or signaling the AP. Completion is
  published only after saving the frame and FPU state and leaving user CR3.
- Before changing mappings or destroying an address space, quiescence removes
  matching queued jobs, interrupts running AP contexts, and waits for their
  completion. User faults are captured on the AP; BSP converts them into normal
  process termination and releases task, address-space and context resources.
- The BSP retains filesystem, IPC, GUI, VMM mutations and blocking kernel
  syscall continuations. AP load balancing is based on outstanding queue length,
  not a CPU utilization prediction; migration happens at user slice boundaries.

## Reproduce

```powershell
Set-Location D:\DEV\CPP\OS
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\smp-kernel -RamMiB 64 -Cores 4

$env:OS_QEMU_STOCK_GROUP='smp-kernel'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\smp-kernel
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

Use `OS_QEMU_STOCK_GROUP` values `scheduler`, `ring3`, `task-manager`, `ipc`,
`windows` and `smp` to reproduce the corresponding regression tests. Add
`-Uefi` to the `smp` group for the UEFI topology scenario.

## Verification (QEMU)

Candidate `build/smp-kernel/system-7d82f760ed93`, kernel SHA-256:
`EC4E330C518270C8853188E972F2DF33152BB040794E5728D67B074AEB1EA0A6`.
Host tests passed 43/43 in the ABI 36 build; the final guest-only rebuild adds
the physical allocator lock and AP Stats handling.

The stress group launches 72 CPU.APP and 48 deliberate PROBE.APP faults across
two scenarios. Results from the final candidate:

| Metric | 2 CPUs, 64 MiB | 4 CPUs, 64 MiB |
| --- | ---: | ---: |
| AP local syscall completions | 16,459 | 7,726 |
| Local bounded compute completions | 32 | 16 |
| Local Stats snapshots | 64 | 32 |
| User faults captured on AP | 32 | 16 |
| APs executing user tasks | 1 | 3 |
| Maximum outstanding jobs on an AP | 7 | 2 |
| Physical allocation calls | 512 | 292 |
| Allocation failures | 0 | 0 |
| Peak managed allocations (KiB) | 1,324 | 1,364 |
| Live tasks / allocated blocks at exit | 0 / 0 | 0 / 0 |

The initial two-CPU implementation allocated 17,034 physical blocks over the
same stress scenario; context reuse reduces allocator calls by about 97% in
these runs. This is not a measured system throughput improvement.

Final guest regression groups: scheduler, ring3, task-manager (GUI and text),
ipc/shared memory/synchronization, windows, SMP BIOS (1/2/4/8 CPU and PIC
fallback), SMP UEFI (4 CPUs), and SMP kernel stress all passed. The scheduler,
Ring 3, IPC and windows tests also ran with 3 MiB RAM. Logs are in
`build/smp-kernel/locked-*.log`. No physical hardware or multi-hour soak was
tested. The next architectural work is safe concurrent ownership of IPC, VMM,
filesystem and other mutable kernel objects, followed by per-CPU scheduling
of blocking kernel continuations and utilization-aware load balancing.
