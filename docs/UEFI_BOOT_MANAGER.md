# UEFI Boot Manager 1.0

The separate GPT/ESP image profile is now available; see
[EFI System Partition](efi-system-partition.md) for the current layout and
launch options. The original SFD profile below remains available as
`-Uefi -UefiLegacy`.

## Scope

The same 32-bit x86 flat `kernel.bin` is loaded by the existing BIOS HDD / El
Torito code or by a new x64 UEFI application. This does not port the kernel to
x86-64; only the EFI loader executes in 64-bit mode. After the handoff, both
paths use the existing x86 HAL, IA-32 paging, scheduler, drivers and applications.

```
BIOS (HDD / ISO)           x64 UEFI (HDD)
 E820 + highload          EFI/BOOT/BOOTX64.EFI
          \                /   EFI map, ACPI RSDP, GOP
           verified OS32 kernel at 1 MiB
                  x86 HAL
             common kernel session
```

## Implementation

* `platform/uefi/loader.c`: freestanding PE32+ EFI application, loaded image
  and Simple File System protocols, exact file-size/read checks, OS32 header,
  executable range and additive checksum validation, destination allocation,
  graphics output protocol and ACPI table discovery. `GetMemoryMap` is followed
  by `ExitBootServices`; stale keys are retried without unrelated firmware
  calls. The checksum detects corruption; it is not a signature.
* `platform/uefi/transition.asm`: copied trampoline and reserved stack, local
  GDT, compatibility-mode entry, paging and long-mode exit, then the existing
  IA-32 kernel entry. Firmware services are not used after the handoff.
* `src/core/boot_info.h`, `platform/x86/boot_info.cpp`: bounded fixed-width
  handoff carrying physical ranges, the firmware RSDP and BGR GOP surface.
  The EFI memory map is normalized to the existing memory manager's range
  semantics. Runtime/ACPI/reserved regions remain unavailable to allocation;
  an extra 128 KiB adjacent to the kernel protects the handoff, trampoline and
  initial stack. Overflow or an unrepresentable map fails rather than truncates.
* `platform/x86/machine.c`, `physical.cpp`, `virtual.cpp`, `kernel.cpp`,
  `power_runtime.cpp`: firmware selection, common memory management and HAL,
  extra boot-span mappings, ACPI configuration-table discovery. BIOS still
  uses E820/legacy GDT and the original low boot stack.
* `platform/x86/drivers/vga.c`: optional GOP framebuffer path, with rasterized
  80x25 text console and existing GUI renderer on the same framebuffer. The
  BIOS VGA mode path remains. The existing driver table base and USB extension
  lengths are preserved; a new size-negotiated framebuffer extension is sent
  only to the display driver. Use the matching rebuilt VGA driver for UEFI.
* `tools/mkimages.cpp`: installs `EFI/BOOT/BOOTX64.EFI` on the FAT32 system
  volume. `tools/build.ps1` builds the EFI application with MSVC x64 and MASM64;
  `tools/system.ps1` includes it in the artifact hash manifest.
* `tools/vm.ps1`, `tools/uefi-firmware.ps1`: selectable `-Uefi` QEMU x64/OVMF
  profile, separate per-run writable variable store, read-only firmware code.
  If no vendor template is supplied the helper generates an empty store for
  the specific 4 MiB non-secure OVMF layout. The local verified QEMU archive
  supplies the firmware and executable. No external firmware download is
  needed. `-UefiCode` and `-UefiVarsTemplate` allow matching firmware overrides.

## Run

Working build: `build/uefi/system-5dbce3d01393`.

```powershell
Set-Location "D:\DEV\CPP\OS"
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Uefi -NoBuild -BuildRoot .\build\uefi -RamMiB 128
```

BIOS, same build and system disk:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\uefi -RamMiB 64
```

Do not launch both VMs simultaneously against the same disk pair. UEFI
currently raises RAM below 128 MiB to 128 MiB for the OVMF test profile;
the existing low-RAM BIOS profile is unchanged. The release settings start
in graphics as before. Press Esc to switch to text and F10 to shut down.

## Verification (2026-12-30)

* Host tests: 42/42 passed, including EFI memory type mapping, coalescing,
  range overflow, reservation and capacity checks.
* BIOS HAL regression: 3/3 passed — 64 MiB HPET, 16 MiB legacy CPU/PIT with
  GUI and transfer, 8 MiB no-ACPI/no-HPET with clean halt. Scheduler 4/4 and
  Ring 3 isolation 1/1 additionally passed at 3 MiB (8 BIOS scenarios total).
* OVMF x64 QEMU boot: native UEFI logs confirmed loading the FAT32 drive,
  kernel entry in IA-32, HAL UEFI identity, ACPI revision 2 and HPET, C: FAT32
  and D: exFAT mounts, text console, copying HELLO.TXT C: to D:, F9 graphics
  at 1600x900, Task Manager GUI and automatic statistic refresh, ACPI S5.
  All 11 address spaces, IPC objects, tasks and managed blocks released;
  managed memory 123432 KiB, peak 12032 KiB in this scenario.
  The production configuration also booted directly into the graphical shell.
* Independent FAT32 verification matched the installed `BOOTX64.EFI` (6656
  bytes) to the build artifact by SHA-256; `efi-integrity.log` records this.
* Logs: `build/uefi/build.log`, `host-final.log`, `guest.log`, `bios-hal.log`,
  `bios-scheduler-final.log`, `bios-ring3-final.log`, `uefi-accept-final.log`,
  `qmp-valid.log`, `efi-integrity.log`.
* Acceptance command (private disk fixture):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Uefi -Test -NoBuild -SystemBuild .\build\uefi\system-5dbce3d01393 -RamMiB 128
```

## Compatibility limits and roadmap

This is the first verified UEFI **HDD** path, not a universal physical PC
installer. The current raw FAT32 system volume is recognized by OVMF;
firmware requiring a partitioned GPT/ESP layout will need a disk provisioning
step. The BIOS ISO remains BIOS bootable; dual-mode El Torito ISO is not yet
generated. Secure Boot signing, native x64/ARM kernels, IA32 UEFI, EFI Runtime
Services/SetVirtualAddressMap, GOP RGB/bit-mask modes, GOP framebuffers above
4 GiB or within the IA-32 private address window, changing GOP modes after
ExitBootServices, and physical hardware testing are not implemented. The GOP
mode is selected before handoff, so Settings exposes only the current mode on
this backend. The loader prefers 1600x900; other firmware may expose different
compatible sizes. IDE/PIC/PIT and existing x86 platform dependencies remain;
modern AHCI/NVMe and APIC/IOAPIC, and a GPT/ESP installer are needed for broad
new-hardware compatibility. Firmware with a map over the shared 128-range
contract after coalescing is rejected rather than risking memory corruption.

References: [UEFI specification](https://uefi.org/specifications),
[ACPI UEFI memory map interface](https://uefi.org/htmlspecs/ACPI_Spec_6_4_html/15_System_Address_Map_Interfaces/uefi-getmemorymap-boot-services-function.html),
[TianoCore OVMF variable store structure](https://qemu.googlesource.com/edk2/+/refs/tags/edk2-stable202202/OvmfPkg/VarStore.fdf.inc).
