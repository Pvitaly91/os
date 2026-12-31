# Multicore Scheduler — parallel Ring 3 slices

Historical stage (ABI 35). For the current architecture and verification, see
[SMP Kernel Synchronization](smp-kernel-synchronization.md).

The original SMP compute-worker API remains supported. The scheduler now also
dispatches ordinary Ring 3 instruction streams to idle application processors
(APs), at safe syscall-return and timer boundaries, when another task is ready.
This does not migrate kernel stacks or execute arbitrary kernel code on APs.

## Execution and ownership

- BSP owns task tables, scheduler policy, IPC, drivers, kernel allocations,
  filesystem operations, and all validated system calls. Each AP has its own
  worker stack, interrupt stack, GDT, TSS, IDT gates, FPU save area and mailbox.
- An AP runs the process's actual CR3 and complete user interrupt frame. The
  private local APIC timer is calibrated on BSP against the HAL clock. User
  traps save registers, flags, x87/SSE state, error code and CR2 (if applicable).
  INT 80h and user exceptions are handled on BSP after returning the frame.
- A task in RunningRemote is not eligible for BSP dispatch until its AP
  publishes completion. APs are selected round-robin; kernel continuations
  stay on BSP. On single-CPU/PIC systems the original scheduler is used.
- Before removing private pages or changing common supervisor mappings, the
  BSP sends IPIs to affected APs and waits for their return to kernel CR3.
  This is a synchronous, conservative TLB shootdown via address-space
  eviction, rather than concurrent INVLPG handling. The same barrier is used
  during task reaping and before display RPC composition.
- No AP holds a kernel allocator, filesystem or IPC lock while executing
  user instructions. Shared user memory still requires the public
  synchronization API; no new implicit synchronization is promised.
- The new ABI 35 call SmpCpuStats (0x030f) returns cumulative busy time in
  nominal 10 ms units for each online APIC ID. Task Manager displays the
  average CPU load and individual CPU loads; F6 pages through the cores.
  AP counters update at slice completion; BSP tracks kernel work as before.
- AP metadata still fits a single physical page plus the existing 16 KiB
  stack. The low-memory AP startup budget and clean INIT teardown remain.

## Reproduce

```powershell
Set-Location D:\DEV\CPP\OS
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\multicore -RamMiB 64 -Cores 4
$env:OS_QEMU_STOCK_GROUP='scheduler'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\multicore -Cores 4
$env:OS_QEMU_STOCK_GROUP='ring3'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\multicore -Cores 4
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

## Remaining development

Parallel Ring 0 execution, per-CPU kernel run queues, load-aware scheduling
and migration of arbitrary blocked kernel continuations are not implemented.
The current shared BSP broker deliberately preserves the existing subsystem
ownership model. Physical hardware validation, heterogeneous CPU validation
and exhaustive long-duration SMP stress testing are still required.

## QEMU verification

Candidate: `build/multicore/system-4c08fe897064`, kernel SHA-256
`E3C7669C1F7B08EA8F27D8D7E6FDA31D1571BCC47D1DCBF53C7F670497FABD28`.

- Host CTest: 43/43 passed (ABI 35).
- Scheduler: 4 CPUs, 3 MiB RAM; worker/Editor overlap, x87, SSE and PIT
  fallback, actual local APIC preemption. SSE run: CPU 1/2/3 executed
  93/93/92 user slices, respectively, including 2/2/1 local timer traps.
- Ring 3: 4 CPUs, isolation, denied I/O and privileged instructions, fault
  reclamation. These deliberate fault cases happened on BSP; a dedicated
  remote-fault injection regression is still needed.
- SMP topology and GUI: BIOS with 1/2/4/8 CPUs and PIC fallback; UEFI with
  4 CPUs. New CPU statistics syscall checked by the diagnostic application.
- IPC, synchronization and windows regression groups passed with 4 CPUs.
- Clean teardown: no surviving tasks, address spaces or allocated blocks in
  the tested scenarios. This is not proof of arbitrary SMP race freedom.

Logs: `build/multicore/final-{scheduler,ring3,smp,ipc,windows,uefi}.log`.
