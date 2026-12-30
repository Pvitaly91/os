# GPT / MBR Partition Manager

The common storage layer discovers partitions on initialized physical
512-byte-sector BlockDevices. IDE and USB Mass Storage use the same parser;
future AHCI and NVMe drivers can expose the same BlockDevice interface.

## Discovery and mapping

* Unpartitioned FAT12/16/32 and exFAT (SFD) remain supported, including the
  current BIOS/UEFI system and data images.
* MBR: four primary entries and chained EBR logical partitions. Extended
  containers are not mounted. Invalid ranges, overlaps and EBR cycles are rejected.
* GPT: 64-bit LBA, protective MBR, GPT 1.0 header and entry-array CRC32, usable
  LBA ranges, partition overlap checks, and backup GPT fallback if the primary
  is invalid. Discovery never repairs or writes the partition table.
* FAT/exFAT data partitions are mounted separately with individual drive letters.
  GPT EFI System Partitions and unrelated types are recognized but not mounted
  as ordinary data volumes. Basic data GPT read-only attributes are enforced.
  Filesystems such as NTFS or ext are not mounted.
* Block slices translate volume-relative sector addresses and independently
  check all read/write bounds. The original device remains the source of
  physical capacity, online state and write protection. USB removal detaches
  every mounted partition of that device.
* Existing C: and D: IDE conventions are retained for the first data partition
  of each IDE disk. Extra IDE volumes and USB volumes use free E:–Z: letters.
  The partition catalog is independent of the existing 24-volume FAT limit:
  up to 128 populated partitions, with bounded GPT scanning (4096 entries,
  up to 2 MiB of entry data). Larger tables are not partially mounted.

## Verification

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\build.ps1 -BuildRoot .\build\partitions
$env:OS_QEMU_STOCK_GROUP='partitions'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -Test -BuildRoot .\build\partitions
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

The independent partition test covers MBR and EBR, GPT CRC and backup recovery,
malformed and overlapping entries, 64-bit LBAs, SFD and partition read/write
bounds. QEMU fixtures contain two exFAT volumes with MBR/EBR or GPT, tested on
IDE and xHCI USB including live disconnection and reconnection.

## Scope and follow-up

This stage is discovery and safe access, not a disk provisioning utility:
partition creation, resizing, deletion, formatting and automatic GPT repairs
are intentionally excluded. BIOS boot still uses the existing system image;
the separate GPT/ESP boot profile is described in
[EFI System Partition](efi-system-partition.md). The
existing ATA controller still uses LBA28. Other sector sizes, physical hardware,
AHCI/NVMe, and non-FAT filesystem support require further work.
