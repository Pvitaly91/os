# EFI System Partition (ESP)

The UEFI profile now uses a standard GPT disk, independently from the
existing BIOS image. Both profiles build the same IA-32 kernel and modules.

| Region | Size | Contents |
|---|---:|---|
| Protective MBR, primary GPT and alignment | 1 MiB | Partition metadata |
| EFI System Partition (FAT32) | 64 MiB | EFI/BOOT/BOOTX64.EFI, EFI/OS/SYSTEM.ID |
| OS System (FAT32, C:) | 128 MiB | OS/kernel.bin, programs, drivers, libraries and configs |
| Tail alignment and backup GPT | 1 MiB | Backup entries and header |

Total disk: 194 MiB. D: remains the independent 256 MiB exFAT disk.
This is the default image provisioning profile, not a runtime partition
size/location limit. ESP is not assigned an ordinary drive letter.

## Boot selection

The image creator generates unique GUIDs and both CRC-protected GPT tables.
The EFI loader reads the fixed-size SYSTEM.ID manifest on the ESP, locates
the requested GPT partition GUID on the same physical EFI device path, and
loads the checked kernel from that partition. BootInfo passes the GUID to
the kernel; the Partition Manager independently selects it as C: and rejects
missing or ambiguous GUIDs. The old UEFI SFD path remains supported.
There is no duplicate kernel on the ESP.

## Launch

```powershell
Set-Location "D:\DEV\CPP\OS"
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\esp -Uefi -RamMiB 128
```

The launcher uses `disks-uefi\C.img` for new UEFI builds, leaving the BIOS pair
in `disks\C.img`. Use `-Uefi -UefiLegacy` for the older SFD UEFI profile or
omit both switches for BIOS. Profiles retain independent data and settings.
Older builds without an ESP image use the legacy path.

## Verification

The builder generates the GPT disk without touching existing disks. It
reopens read-only and verifies both GPT copies and CRCs (the backup is
checked with the primary header unavailable to the reader), both FAT32
volumes, EFI loader, target manifest, kernel and all modules against the
build artifacts, and the separation of EFI and OS files.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\esp -Uefi -Test -RamMiB 128
```

Verified build `system-02460134f259`: 43/43 Windows host tests;
OVMF GPT/ESP boot and GUID selection, C/D copy, GOP GUI, task statistics
and clean ACPI shutdown; legacy UEFI SFD boot; three BIOS HAL scenarios
(64, 16 and 8 MiB); four IDE/USB MBR/GPT partition scenarios. All tested
guest sessions released their managed blocks and address spaces.
Evidence: `build/esp/build.log`, `qemu-gpt.log`, `qemu-legacy-uefi.log`,
`qemu-bios.log`, and `qemu-partitions.log` in the same directory.

## Scope

This is image provisioning, not a physical-disk installer. Secure Boot,
persistent firmware boot-entry registration, non-IDE boot storage drivers,
BIOS boot from this GPT image and physical-machine qualification are future
work. The fallback EFI loader is x64; the kernel is still IA-32. Physical
firmware may require selecting the loader manually.
