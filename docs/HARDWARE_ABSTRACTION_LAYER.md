# Hardware Abstraction Layer (HAL) 1.0

HAL separates the common kernel lifecycle and resource policies from machine
operations. It does not add a background process or a per-operation IPC layer.
The kernel binds one immutable machine descriptor before starting the system.
Only the x86 BIOS backend is executable in this release.

## Architecture

```
Ring 3 applications / libraries / services
                  |
           existing system calls
                  |
     kernel policies and session services
                  |
         HAL machine contract (ABI 1)
                  |
       x86 BIOS backend (implemented)
       x86-64 / ARM32 / ARM64 (future)
```

| Component | Responsibility |
| --- | --- |
| `src/core/hal.hpp`, `hal.cpp` | Versioned machine descriptor, architecture and firmware identity, mandatory callbacks, API validation and binding. |
| `src/core/kernel_boot.cpp` | Common startup, session execution, failure rollback, shutdown and resource checks. |
| `src/core/hal_clock.h`, `hal_clock.hpp` | Fixed-unit monotonic clock API for C and C++ and portable counter conversion. |
| `platform/x86/kernel.cpp` | BIOS boot data, native memory and interrupt setup, machine adapter, and architecture-specific session services. |
| `platform/x86/clock_runtime.cpp` | Native IRQ save/restore, ACPI-discovered HPET and PIT fallback. |
| `platform/x86/task_runtime.cpp` | Existing task policy using HAL timer, address-space and execution operations; native initial stack frames and x86-specific integration remain here. |

The contract groups interrupt state, idle, scheduler ticks, memory allocation,
user-range validation, MMIO mapping, address-space creation and destruction,
context switching, floating-point context, user-mode entry, a monotonic
clock, power transitions, and boot/shutdown callbacks. Address spaces and
saved execution contexts are opaque to this interface. A backend must remain
alive for the lifetime of the kernel; runtime backend replacement is rejected.
HAL is an internal kernel interface, not a Ring 3 or driver module ABI change.
Existing applications, libraries and modules retain their existing ABIs.

## Timekeeping and older hardware

The scheduler keeps its existing 100 Hz tick contract. The short-interval
monotonic clock exposes unsigned 32-bit values in 10 ns units (not a promise
of 10 ns measurement resolution). Compute elapsed time by unsigned subtraction;
the clock wraps approximately every 42.95 seconds. It is not a wall clock.

The backend discovers the HPET physical address from validated ACPI tables
instead of mapping a fixed MMIO address unconditionally. It validates the
registers and counter, and normalizes the advertised counter period to the
HAL unit. The common 10 ns period retains a single-register fast path.
HPET hardware specification: [Intel HPET 1.0a](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/software-developers-hpet-spec-1-0a.pdf).

If HPET is absent, invalid or unavailable, PIT channel 0 supplies both the
periodic scheduler interrupt and a latched sub-tick clock. The conversion
preserves fractional remainders and samples on delivered timer interrupts.
There is no permanent polling task; PC speaker channel 2 is unaffected.
The fallback cannot reconstruct arbitrary time intervals during which timer
interrupts are masked for multiple periods. Short IRQ critical sections are
therefore still important. Final power transition waits have bounded fallbacks.

## Boot and resource ownership

The common lifecycle prepares interrupts and physical memory, discovers
power firmware, starts virtual memory, the clock and periodic timer,
diagnostics and tasks, discovers devices, and runs the existing OS session.
Shutdown stops background work and driver hardware, releases device resources,
stops interrupts and diagnostics, finalizes tasks and modules, and checks
virtual and physical memory. Failed startup stages unwind completed stages;
the backend is responsible for cleaning its own partially completed stage.
`HAL READY` and `HAL EXIT clean` mark successful lifecycle boundaries in serial
logs. Hardware power-off/reset is performed after ordinary kernel cleanup.

Local IRQ masking is not an SMP lock. No multiprocessor scheduler or cross-CPU
memory synchronization is introduced by this stage.

## Verification

Candidate: `build/hal/system-baa616bda159`.

* Host tests: 41/41 passed. The HAL test covers contract validation, binding,
  simulated ARM64 metadata (not ARM execution), startup failure rollback,
  cleanup, IRQ state and clock arithmetic. ACPI tests cover HPET table discovery
  and malformed tables.
* QEMU: 14 scenarios passed across five selected stock groups:

| Group | Scenarios | Verified scope |
| --- | ---: | --- |
| `hal` | 3 | 64 MiB HPET disk transfer; 16 MiB legacy CPU without HPET, disk transfer and GUI; 8 MiB without ACPI or HPET, clean halt. |
| `scheduler` | 4 | 3 MiB task switching, preemption, legacy floating-point path and PIT preemption; keyboard and Editor responsiveness in the preemption tests. |
| `ring3` | 1 | 3 MiB user-mode isolation, pointer validation, fault termination and address-space reclamation. |
| `acpi-power` | 5 | 64 MiB shutdown, restart, graphics, missing ACPI, USB synchronization before shutdown. |
| `usb-storage` | 1 | 64 MiB xHCI USB storage, independent exFAT image contents verified. |

All 14 scenarios passed their managed-memory release checks. This is not a
performance benchmark, exhaustive USB controller test, or physical hardware
certification. Non-10-ns HPET conversion was exercised in host arithmetic tests,
not on a physical alternative HPET implementation.

Logs: `build/hal/host-final.log`, `guest-final.log`, and
`qemu-{hal,scheduler,ring3,acpi-power,usb-storage}-final.log` in the same directory.

Run the candidate in PowerShell:

```powershell
Set-Location "D:\DEV\CPP\OS"
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\hal -RamMiB 64
```

## Remaining portability work

The contract is a foundation, not a completed architecture port. Common
policies still have native dependencies at several integration boundaries.
An x86-64 or ARM backend needs its own boot protocol, exception and syscall
entry/return, initial context frames and FP state, MMU and page tables,
interrupt controller, timer, device and DMA interfaces, firmware discovery,
toolchain, executable and relocation support, and ABI/compatibility decisions.
UEFI, ARM Device Tree, real hardware validation, full ACPI AML and embedded
controller support, and SMP remain subsequent work. Prefer moving one working
native operation at a time through the contract rather than duplicating the
existing kernel or advertising untested architectures as supported.
