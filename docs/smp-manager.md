# SMP Manager 1.0 — AP bring-up and compute workers

## Boundary

This stage is a real, limited SMP implementation. Firmware-discovered logical
processors run independent Ring 0 worker loops. Ring 3 clients can send bounded,
value-only computation requests through ABI 34; the owning process waits via the
existing task scheduler. General Ring 3 program execution and the filesystem,
GUI, allocator, VMM and IPC remain on the BSP. There is not yet arbitrary
process migration, a per-CPU preemptive user scheduler or per-CPU user TSS/FPU
state. The compute operation is a deterministic integer workload, not execution
of arbitrary uploaded code or a general thread API.

## Implementation

- ACPI MADT xAPIC IDs are used to enumerate enabled logical processors, not a
  hardcoded core count. INIT/SIPI brings APs online sequentially, using a
  relocation-free real/protected-mode trampoline in a usable E820 page below
  1 MiB. AP startup verifies identity and APIC MSR compatibility.
- The BSP shares only stable identity-mapped kernel pages with APs. Each AP has
  an independent 16 KiB kernel stack, canary, private control block and mailbox.
  The APs use a dedicated immutable IDT and a common immutable flat GDT. All
  external hardware interrupts remain on BSP; APs receive a dedicated fixed
  IPI vector F1 and acknowledge it through their own LAPIC.
- Idle APs use STI/HLT, not permanent busy polling. A locked x86 XCHG spinlock
  protects shared job counters; interprocessor work publication uses XCHG.
  Round-robin idle-worker selection distributes value-only requests, with
  bounded BSP execution if none is available. Each AP uses five physical pages
  (20 KiB); aggregate startup memory is limited to one quarter of initially free
  pages so low RAM can defer APs rather than exhaust the application allocator.
- `SmpInfo` (0x030d) returns detected/online/BSP/active/completed/remote/IPI
  counters. `SmpCompute` (0x030e) accepts `smp::Compute` with seed and bounded
  rounds, returning result and actual APIC ID. User addresses are validated
  before dispatch. APs never receive user addresses. Task exit abandons unclaimed
  value-only results, and a timed-out caller does not free a running AP's storage.
- During shutdown, APs are asked to park, INIT-reset, and their stacks and
  control blocks are freed before interrupt/VM shutdown. The code fails closed
  if an AP cannot be safely reset. No AP enters the existing global user scheduler.
- Device Manager exposes discovered CPU records and online status; graphical
  System info reports online/detected CPU count. CPU.APP uses the new API when
  multiple CPUs are online. Task Manager labels its existing CPU metric `BSP`
  on SMP (AP usage is not yet included in per-process CPU accounting).

## Reproduce

```powershell
Set-Location D:\DEV\CPP\OS
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\smp -RamMiB 64 -Cores 4
# UEFI
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\smp -Uefi -Cores 4
# Test suite
$env:OS_QEMU_STOCK_GROUP='smp'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\smp
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\smp -Uefi
$env:OS_QEMU_STOCK_GROUP='scheduler'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\smp -Cores 4
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

## Next architectural work

Split `RuntimeState` and the scheduler's current task, kernel stack, TSS, FPU
state and timer accounting per CPU. Introduce a kernel serialization strategy,
lock ordering and IRQ-safe locking, AP local timer preemption, inter-CPU wakeup,
per-process execution ownership, TLB shootdown before freeing/remapping memory,
plus race/fault/termination tests. Only then enable general Ring 3 processes on
APs. x2APIC, physical hardware, CPU hotplug and AP fault injection remain untested
or outside this implementation. QEMU tests establish logical processor execution,
not a measurement of speedup on physical cores.

## Validation (2026-12-30)

Final release: `build/smp/system-ca911d7136d1`, kernel SHA-256
`19308A86554E0A6D89377E01FB8D83BA0A8C9191230DAF8228ADABD39C6A4336`.
Clean host configuration/build passed 43/43 CTest tests, including ABI numbers,
capability and deterministic compute validation. The final guest build passed:

- BIOS: 1, 2, 4 and 8 logical processors, PIC-only 1; positive and invalid Ring 3
  requests; independent AP barrier; spinlock counts 1024, 2048 and 4096; no
  unhandled IRQ or outstanding memory allocations on exit.
- UEFI: 4 online processors and successful AP computation.
- Four-CPU scheduler regression, including 3 MiB RAM, legacy Pentium II and PIT
  clock fallback: CPU.APP tasks 4, 5, 11 used APIC IDs 1, 2, 3 respectively;
  existing preemption, GUI and cleanup passed.
- Low-RAM budget: 24 detected logical CPUs, 20 online, 3 MiB RAM; 4 deferred,
  10,240 synchronized increments, 820 KiB peak, all blocks released at shutdown.
- Four-CPU Device Manager GUI/text regression with independent PCI NIC passed.

Evidence: `build/smp/qemu-final.log`, `qemu-uefi-final.log`,
`qemu-scheduler-final.log`, `qemu-budget.log`, `qemu-devices.log`.
