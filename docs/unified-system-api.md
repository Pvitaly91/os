# Unified System API — SYSTEM.LIB v1

## Contract

This is an optional Ring 3, relocatable OS module, installed at
`C:\OS\Libs\system.lib`. It is not a new process, background service, kernel
driver, or mandatory per-program runtime. It uses the existing library loader
(module ID 45, reserved slot 5; the five existing library slots are unchanged).
The existing module ABI 38 and syscall ABI 36, syscall numbers, wire structs
and kernel capability policy are preserved. All 12 KiB of the tested library
image are mapped read-only and shared among concurrent clients; it has no
per-process writable image and never allocates persistent library state.

The process-local ABI is a typed table in `src/core/system_api.hpp`, exported
by `system_main(version, capacity, out)` in `src/libs/system_lib.cpp`. The
initial version is 0x00010000; the table contains 43 function pointers, is 180
bytes on IA-32, and reports its byte length. The caller supplies writable
storage for the table. A null output, unsupported version or insufficient
capacity is rejected before writing the table. A larger buffer is accepted
without writing beyond the v1 prefix. The library requires kernel syscall
ABI >=36; future kernels must preserve that ABI's calls. The loader pins
the module until the process exits.

Public C++ example (current IA-32 toolchain):

```cpp
#include "sdk/system.hpp"

os::system::Client system;
if (system.open() == os::user::Ok) {
    auto block = system.api.allocate(1024 * 1024);
    if (block.status == os::user::Ok) {
        // use block.data
        system.api.release(block.data);
    }
}
```

Supported categories:
- memory allocate/release, memory statistics and physical-memory details;
- current process, current CPU, wrapping ticks, sleep/yield, stopping,
  log and exit;
- installed module process launch, process info, arguments, wait, detach,
  process list and terminate (existing capability checks apply);
- IPC open/find/send/receive/call/reply/close;
- shared memory create/grant/map/unmap/close/info;
- sync create/grant/wait/signal/reset/close/info;
- CPU topology and CPU statistics, kernel ABI, capabilities and library feature
  discovery, error strings.

The status values reuse the stable syscall error constants. Scalar handles,
PIDs and byte counts use a separate status/value record; memory allocations
return status and a native pointer. A valid high user virtual address must
NOT be classified as a negative error. Legacy flag returns are translated
to Ok or a relevant status. The library does not invent a more specific
failure when the existing kernel cannot distinguish the cause (for example
SharedCreate can return Unavailable). No global last-error state is used.
Pointers passed to local library-only routines must be valid caller memory;
kernel-facing request/output addresses remain checked by the kernel.

CPU/OS feature bits describe implemented API groups, not rights. Query the
capability mask separately. The library grants no capabilities, and privileged
task operations, physical CR3 visibility, panel/WM service restrictions,
and application launch restrictions are unchanged.

Multiple concurrent threads within one process, thread creation/join/TLS and
general same-CR3 TLB shootdown are not implemented yet. The Threads feature
bit is clear. The current execution API is usable now; separate thread
functions will be introduced as an additive version after Thread Manager.
The current library binary is IA-32 only; moving to x86-64 or ARM requires
a native backend/loader and native ABI version, not just copying this binary.
Existing graphics, clipboard, file-dialog and filesystem interfaces remain
separate. Portable executable launch by path still uses the existing
document/application registry APIs.

## Integration

WORKER.APP uses the SYSTEM.LIB interface for arguments, allocation, scheduling,
release and exit. It checks that loading the library has not granted IPC,
Shared Memory, sync or application-launch capabilities to a Basic-only task.
SYSCALL.APP (Q) runs the versioned library test.

The shared document adapter (FILES, EDITOR, DESKTOP, SHELL, SETTINGS and settings
providers) and the portable PHOTO.APP use `SystemMemoryAdapter` to access
allocation and statistics through SYSTEM.LIB, including photo decoder
allocations. It opens the library lazily once, and uses the legacy ABI if
the module is unavailable or loading fails under memory pressure. Existing
apps and specialist libraries that still call the old ABI remain supported.
This does not force all existing apps to migrate every call at once.

The image builder, installed file verification, artifact manifest and QEMU
library accounting recognize the new module. Old immutable builds without
the new manifest/version marker can still be verified. New marked builds
must include SYSTEM.LIB. No old syscall number was changed.

## Acceptance

Host: 43/43 tests passed (`build/system-api/host-rebuild.log`).
Final guest: `build/system-api/system-2194cc73a527`.
Kernel SHA-256: D081AC7945FC212BE195FA78A799FF8CA5FE739BA03990DFCE6999E64B2ADAD9.
SYSTEM.LIB SHA-256: 60F2D46F072064543C44CE929C55DB5434C9C3CBE1AE3D3EA90712D316C3C8BF.

The final `system-api` QEMU group passed three rounds each at 1, 2, 4 CPUs
(64 MiB RAM), including version negotiation, error conversion, invalid
memory requests, IPC, shared mapping, synchronization, process receipts,
denied capability checks, shared read-only code and zero image/mapping/
physical block leaks on shutdown. The context-menu regression includes
portable Photo Viewer loading BMP and PNG with the actual SYSTEM.LIB mapped.

Final regression groups passed: applications, windows, context-menu, ipc,
smp-vmm (1/2/4/8 CPUs), memory (including fragmented 8 MiB), clipboard-library.
See `build/system-api/final-*.log`. The previous VMM build's original
manifest also matches via the updated Get-SystemArtifacts tool; the old
kernel ABI has not changed. Legacy syscall paths were exercised on the
new kernel, but not every historical compiled application was individually
retested.

The associations group has a pre-existing navigation fixture failure:
hardcoded two Down presses in C:\ select the EFI directory, not OS.
Both the previous VMM build and the final build reproduced this failure.
This test did not reach its association assertions. See
`baseline-associations.log` and `final-associations.log`.

The 2 MiB GUI `low-ram` scenario still fails while opening Files/GUI.LIB.
The same failure was reproduced on the previous Concurrent VMM candidate
`system-c02d5d16b381` (516 KiB managed RAM, GUI USER ERROR before Files
ready). This extremely low-memory configuration is not certified, and
the remainder of that test group (3 MiB) was not run following the failure.
The current FILES.APP image is 96 KiB, at the existing image-size limit.
Future code growth may require compaction or a revised executable layout.
No hardware test or long-duration stress test was conducted.

Reproduce from project root:

```powershell
$env:OS_QEMU_STOCK_GROUP='system-api'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -SystemBuild .\build\system-api\system-2194cc73a527
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

Interactive:
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\system-api -RamMiB 64 -Cores 4
```
