# OHCI Driver 1.0

`C:\OS\Drivers\ohci.drv` (module ID 41) is a separate resident PCI USB 1.x
Open Host Controller Interface backend. Uses the existing USB Host ABI 1;
module ABI 38 and syscall ABI 32 are unchanged. UHCI and OHCI share the
software packet/control sequencer in `usb_legacy_packet.inc`, and register
independently through UsbHostApi. Each bound host has its own root probe.

## Resource and DMA ownership

- PCI class/subclass/programming interface 0c/03/10; no vendor ID required.
- The Resource Manager determines the exact 32-bit non-prefetchable BAR0
  aperture with memory decoding and DMA disabled. Estimated resources are
  replaced only with conflict-free records. An active physical DMA engine
  is not size-probed; firmware-assigned resources must be safely acquirable.
- Only the verified QEMU TCG i440FX root PCI profile may relocate a
  conflicting or unassigned BAR to a known bounded MMIO aperture. No
  guessed hardware allocation apertures are used on physical machines.
- The VMM can map a high MMIO register page after processes have started.
  Supervisor-only uncached mappings propagate to existing address spaces.
  Mappings are kept until VMM shutdown; no USB client accesses a revoked BAR.
- Firmware ownership handoff, HCR reset, frame/periodic timing, HCCA,
  root-hub power and port reset are implemented. Five aligned resident
  DMA ranges (256-byte HCCA, 3 x 16-byte descriptors, 64-byte bounce
  buffer: 368 bytes total) are tracked by Hardware Resource Manager.
  Register HCD before enabling PCI bus mastering.
- Control, bulk and periodic interrupt scheduling use separate OHCI
  hardware lists. DMA descriptor ownership is checked before reuse;
  cancellation, timeout and disconnect stop scheduling or revoke PCI bus
  mastering. If DMA cannot be stopped, retain/quarantine ownership.

## Current scope

Real control transfers perform SETUP/DATA/STATUS, short IN, DATA toggle
tracking, SET_ADDRESS and error/timeout handling. USB 1.x low/full speeds
are accepted. One active transfer per controller, up to 4096 bytes each,
timeouts 1..60000 ms; interrupt intervals up to 32 ms, rounded to a
power-of-two frame period. Hardware root port count is read from OHCI;
up to 15 ports are represented. Polling (not interrupts) is used. One
resident instance per HCD type is supported by the current module loader.
Bulk and interrupt transfer paths exist but are not yet verified by
hardware transaction tests.

Root probes use only the generic USB API: reset, 8-byte header, SET_ADDRESS,
18-byte device descriptor, VID/PID and reconnect. This is not full USB
device enumeration: external hubs, configuration/interface drivers, USB
HID, storage, isochronous transfers and physical hardware verification
remain future stages.

## Verification

Host regression suite: 39/39, including OHCI BAR size, refinement,
conflict rejection and QEMU-aperture relocation ledger tests.

QEMU: two root devices, reconnect, real control DMA, simultaneous UHCI
and OHCI descriptor reads, Ring 3 inventory/resource API and Pentium II
profile with 8 MiB RAM. Clean shutdown checks require zero live tasks,
address spaces and allocated memory blocks.

Build: `build/ohci/system-fa5ddd643dab`.
Logs: `build/ohci/host2.log`, `build/ohci/final-ohci-driver.log`.
QEMU regression groups UHCI driver, USB Controller API, Driver Manager,
Plug & Play and Device Manager pass (reg-*.log). PCI OHCI controller
hotplug is explicitly skipped because the QEMU pci-ohci model rejects
device_add; USB root device reconnect is verified. The live MMIO mapping
path for OHCI PCI hotplug is therefore not hardware-tested.

Interactive profile uses a USB hub as a descriptor-only device, leaving
the PS/2 input available. From the project root:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\ohci -RamMiB 64 -Ohci
```

Use both `-Uhci -Ohci` to attach both hardware models.

Automated acceptance:

```powershell
$env:OS_QEMU_STOCK_GROUP='ohci-driver'
powershell -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\ohci
Remove-Item Env:OS_QEMU_STOCK_GROUP
```
