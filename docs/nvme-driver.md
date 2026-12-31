# NVMe boot storage (IA-32)

The NVMe driver is independent of ATA/IDE and AHCI. Driver Manager registers
it as `NVME.BOOT` (PCI class 01/08/02), an optional boot-critical driver that
cannot be disabled from the system disk. All three transports implement the
same BlockDevice interface and use the same partition and FAT/exFAT drivers.

## Implementation

* PCI BAR0/1 sizing with decoding and bus mastering disabled, checked MMIO
  resource claims and mapping. The firmware queue is reset before enabling
  PCI DMA for the new queue addresses; MSI/MSI-X are disabled for polling.
* CAP.MQES, CAP.DSTRD, CAP.TO and 4 KiB memory-page support are checked.
  One administrative and one I/O SQ/CQ pair per controller; completion
  phase, command ID, SQ ID, and SQ head are checked. Queue sizes are chosen
  from the controller capability (up to 16 entries).
* Identify Controller and paginated Identify Active Namespace ID List,
  including non-contiguous namespace IDs. Namespace capacity is 64-bit.
  A namespace becomes a separate BlockDevice and Device Manager entry.
* NVM read/write/flush, 64-bit LBA, bounded PRP1/PRP2 transfers up to 8 KiB.
  DMA buffers are physical, page-aligned and registered with Hardware
  Resource Manager. The existing storage transaction lock serializes I/O.
* UEFI GPT system volume matching uses the boot manifest GUID. BIOS uses
  legacy IDE-first, then AHCI, then NVMe enumeration.
* Bounded monotonic polling, failure quarantine, normal NVMe shutdown and
  reset, PCI bus master revocation before releasing DMA pages.
  Surprise PCI resource changes quarantine the controller and retain DMA.

## Run

```powershell
Set-Location "D:\DEV\CPP\OS"
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\nvme -Nvme -RamMiB 64
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\nvme -Nvme -Uefi -RamMiB 128
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\nvme -Nvme -Test
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\nvme -Nvme -Uefi -Test
```

The QEMU profile exposes two images as namespaces 1 and 7 on a single
controller. Use -Ahci for SATA or omit both switches for IDE. Tests use
isolated image copies, not the interactive disk images.

## Limits

The current kernel is non-PAE IA-32; MMIO and DMA addresses must be below
4 GiB. OVMF normally assigns the NVMe 64-bit BAR above 4 GiB (observed
via QMP); the test profile disables its experimental high PCI aperture
using opt/ovmf/X-PciMmio64Mb=0. This is a VM firmware setting, not an
automatic physical PCI BAR relocation. A physical machine assigning the BAR
above 4 GiB will need an appropriate firmware setting or future PAE/64-bit
MMIO support.

The initial driver supports NVM namespaces using 512-byte logical LBAs,
without metadata or protection information. It uses the active namespace
list command (NVMe 1.1+), one outstanding command, polling and a two-page
bounce buffer. No IRQ/MSI-X transport, multi-queue asynchronous I/O, TRIM,
4Kn, zoned namespaces, hotplug, namespace management, or error recovery
after a timeout. Physical hardware has not been tested. Separate storage
controllers can be enumerated independently but mixed/hotplug hardware
has not been validated. The existing 24 mounted block slots still apply.

Specification: https://nvmexpress.org/wp-content/uploads/NVM-Express-1_4b-2020.09.21-Ratified.pdf
OVMF aperture: https://github.com/tianocore/edk2/blob/master/OvmfPkg/Library/PlatformInitLib/MemDetect.c
