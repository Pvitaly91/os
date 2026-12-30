# EHCI Driver 1.0

`C:\OS\Drivers\EHCI.DRV` (module ID 42) is the independent USB 2.0
High-Speed PCI host controller backend (class 0c/03/20). It uses the same
UsbHostApi (ABI 1), driver registry and root-probe client as UHCI/OHCI.
Module ABI 38 and syscall ABI 32 remain unchanged.

## Hardware and resource management

- The Hardware Resource Manager now shares a single exact MMIO BAR0
  acquisition path for OHCI and EHCI. It validates a conflict-free,
  naturally aligned 32-bit non-prefetchable aperture of at least 256 bytes.
  For the verified QEMU TCG i440FX root topology only, it may resize the
  observation or relocate a conflicting/unassigned BAR. It does not probe
  active physical DMA engines or guess physical hardware apertures.
- Supervisor-only uncached MMIO, capability/operational register validation,
  bounded BIOS/OS ownership handoff and legacy SMI disable, controller
  reset and frame scheduling. Low/full-speed ports are routed to a companion
  when the controller reports one; split transactions behind a USB 2.0 hub
  are not yet implemented.
- DMA regions: 4 KiB periodic frame list, 68-byte QH, 64-byte qTD and
  1024-byte page-aligned bounce buffer (5252 bytes). The HCD binds before
  enabling PCI bus mastering. DMA remains below 4 GiB on this 32-bit OS.
- Async list for control and bulk; periodic list for interrupt transactions.
  Schedule enable is cleared and schedule status acknowledged before
  descriptor reuse. On host-system fault or failed quiescence, disable
  and verify PCI bus mastering rather than release live DMA. Controller
  detach/revocation uses the same PnP resource ownership contract as UHCI/OHCI.

## Transfer scope

Control SETUP/DATA/STATUS, high-speed EP0 max packet 64, SET_ADDRESS,
bulk IN/OUT, short IN, interrupt reports, explicit toggles, timeout and
cancellation. The HCD uses polling on the serialized scheduler path.
One active transfer at a time per HCD, at most 4096 bytes per request,
one USB packet per qTD. Requests may be split by the client; throughput
is not yet optimized or benchmarked at 480 Mbit/s. Interrupt interval
is expressed as USB 2.0 bInterval (1..14), one transaction per microframe;
high-bandwidth multiplier, isochronous, suspend/resume and downstream
hub/transaction-translator operation are not supported.

The current resident module loader supports one instance per HCD type.
The generic root probe reads device descriptors; it does not configure
HID devices, mount USB disks, or expose USB input. The test-only
`usb_transfer_diagnostics.inc` explicitly configures QEMU fixtures and
exercises the public USB API; it is excluded from release builds.

Specification: [Intel EHCI 1.0](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/ehci-specification-for-usb.pdf),
in particular queue-head/qTD layouts and schedule-deactivation rules.

## Verification

- 39/39 host tests, including exact EHCI BAR admission and estimated resource rejection.
- QEMU: real high-speed control transfers on two root devices, repeated
  attachment, simultaneous UHCI/OHCI/EHCI, Pentium II profile with 8 MiB RAM,
  PCI controller hotplug/live MMIO mapping, device enumeration and safe detach, and a controller advertising 64-bit DMA addressing (still using 32-bit physical memory).
- Isolated QEMU diagnostics: a synthetic read-only USB disk verifies
  Bulk OUT CBW, short Bulk IN INQUIRY response and valid Bulk IN CSW; a
  high-speed tablet verifies a real periodic IN report and cancellation
  of a subsequent transfer. These are controller tests, not general USB
  Mass Storage/HID class drivers. No real disk writes.
- All scenarios include clean memory, task and virtual-address-space shutdown. UHCI, OHCI, USB Controller API, Driver Manager, Plug & Play, and Device Manager regression groups pass. The release and diagnostic EHCI.DRV SHA-256 hashes are identical: EA1D4E09CC6343226D3DDFB6E059E5E96851B7B54BEAD7B84841DC86E52B58ED.
- Physical hardware, firmware handoff on physical hardware, companion
  routing with real shared ports and high-throughput stress remain unverified.

Release: `build/ehci/system-7013f3761d21`.
Test-only: `build/ehci-diagnostics/system-336d4cdae7fa`.
Evidence: `build/ehci/host.log`, `build/ehci/final-*.log`,
`build/ehci-diagnostics/final-transfers.log`.

## Run release

From the project root:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\ehci -RamMiB 64 -Ehci
```

The interactive fixture is a synthetic read-only USB storage device with
no host backing file, so the PS/2 keyboard and mouse remain available.
Use `-Uhci -Ohci -Ehci` for three independent controllers.

## Re-run acceptance

```powershell
$env:OS_QEMU_STOCK_GROUP='ehci-driver'
powershell -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\ehci
$env:OS_QEMU_STOCK_GROUP='ehci-transfers'
powershell -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\ehci-diagnostics
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

The diagnostic build is restricted to QEMU test use by the VM launcher.
It is not recommended for booting on physical equipment. A fresh
diagnostic build uses `-GuestOnly -UsbDiagnostics` and a separate
explicit BuildRoot with already verified host build tools.
