# AHCI SATA storage (IA-32)

AHCI is a boot-critical, built-in x86 storage driver. It is registered as
`AHCI.BOOT` in Driver Manager, not a disk-resident module: the system disk
must be readable before files under OS/Drivers can be loaded. Absence of an
AHCI controller is not a boot failure. The policy cannot disable this driver
from the running system. The existing primary IDE driver remains separate.

## Architecture

* PCI class 01/06/01 discovery, firmware-assigned 32-bit BAR5, MMIO mapping
  and DMA resource claims through the Hardware Resource Manager.
* Resolve overlapping conservative PCI BAR estimates only during boot.
  Probe inactive 32-bit memory BARs with decoding disabled and restore them.
  QEMU Standard VGA BAR2 has a documented fixed 4 KiB aperture
  (https://www.qemu.org/docs/master/specs/standard-vga.html); its framebuffer
  BAR is sized rather than assuming the default video-memory size.
* Firmware ownership handoff when advertised, bounded waits, quiesced port
  engines, one command list/FIS/table and 16 KiB DMA bounce buffer per disk,
  512-byte logical sector IDENTIFY, LBA48/LBA28 DMA reads/writes and cache flush.
* Each SATA ATA disk implements the existing BlockDevice interface.
  The same partition scanner and FAT/exFAT mounting path is used for IDE/SATA;
  UEFI selects C by the boot manifest's GPT partition GUID.
* SATA devices and controller appear in Device Manager. DMA allocation and
  MMIO are reported in the resource inventory. Normal shutdown stops engines
  and verifies PCI bus mastering is disabled before freeing DMA allocations.
* Unexpected PCI resource change quarantines the controller; disk access is
  revoked and DMA pages retained rather than risking use-after-free.

## Run and test

From the repository root (Windows PowerShell):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\ahci -Ahci -RamMiB 64
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\ahci -Ahci -Uefi -RamMiB 128
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\ahci -Ahci -Test
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\ahci -Ahci -Uefi -Test
```

Omit -Ahci for the legacy IDE profile. Acceptance tests use independent
copies of disk images. They check driver and partition logs, copy files from
FAT32 to exFAT, compare copied bytes independently and check clean shutdown.

## Scope and limitations

Initial polling transport, no NCQ, IRQ/MSI, ATAPI, port multipliers, SATA
hotplug, TRIM, 4Kn logical sectors, automatic assignment of an unconfigured
AHCI BAR, or controller recovery after a timed-out command. Firmware-assigned
BARs with unresolved resource conflicts are rejected rather than guessed.
Physical hardware and SATA link loss have not been validated. Native BIOS
mixed-disk boot uses IDE-first enumeration; UEFI GPT uses explicit identity.
The existing drive-letter limit remains 24 mounted block slots.

## Validation (2026-12-30)

* Host CTest: 43/43, including AHCI class matching and protected boot policy.
* QEMU SeaBIOS, 64 MiB: two SATA disks, FAT32/exFAT, independent readback
  of HELLO.TXT (82 bytes) and FILES.APP (94,208 bytes), clean shutdown.
* QEMU OVMF, 128 MiB: GPT/ESP boot with system GUID selection, both files
  independently verified on the exFAT SATA disk, clean shutdown.
* Legacy IDE HAL regression: HPET/PIT, old CPU profile, 8 MiB RAM,
  graphical mode, disk transfer and ACPI-less boot passed.
* Final guest: build/ahci/system-c38a14105480.
