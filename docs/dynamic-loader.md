# Dynamic Kernel and Module Loading 1.0 (ABI 36)

## Design

- HDD (FAT32) and El Torito boot loaders share highload.inc. BIOS disk reads
  go to a conventional-memory bounce buffer; short 386 protected-mode
  transitions copy into high RAM. The complete destination is checked
  against enabled E820 descriptors before the first copy. A20 is verified,
  and the header, entry, image size and additive checksum are validated.
- The kernel is still linked at physical/identity virtual address 1 MiB.
  Its actual page-aligned extent, rather than a fixed 224 KiB low-memory
  slot, is excluded from the physical allocator. VMM explicitly maps it
  with read-only kernel code pages and supervisor-only identity mappings.
- Trusted resident drivers and supervisor libraries use a link preference
  of 16 MiB; the OSM1 packer preserves HIGHLOW relocations. The kernel
  allocates contiguous physical pages sized to each actual image, validates
  the whole image and relocates it before publishing any entry point.
  Resident images are cached and freed at orderly shutdown after stopping
  interrupts and quiescing the RTL8139 bus master. Programs and user-mode
  libraries keep independently mapped Ring 3 addresses.
- Clipboard service startup remains on demand. Passive Files/desktop
  clipboard refresh checks for an existing IPC endpoint instead of creating
  a service or loading a library merely to show an empty clipboard.
- Module ABI 36 includes the network stop callback; syscall ABI remains 30.
  Rebuild ABI 35 modules rather than mixing them with this kernel.

## Remaining boundaries

This is not a fully relocatable kernel, nor live driver loading/unloading
and hotplug. Driver selection still uses the compile-time trusted manifest.
Driver relocation metadata must fit the OSM1 header page, Ring 3 image and
library windows retain their own address-space limits, and physical
allocation is limited by the implemented 32-bit memory layout. The
checksum detects accidental corruption, not malicious signed-image attacks.
BIOS EDD, E820 and current platform timer/storage/display support are needed.
No physical hardware, UEFI or ARM validation has been performed.

## Reproduction

From the project root in PowerShell (use the current verified build path):

    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tests\dynamic-loader.ps1 -Build .\build\dynamic-loader\system-9466820a8b34
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tests\dynamic-loader-negative.ps1 -Build .\build\dynamic-loader\system-9466820a8b34

The test copies are isolated from the shipped disk pair. The first test
re-packs a PE image with 128 KiB of extra zero-initialized extent (348 KiB
total). The second mutates signature, checksum, entry or declared size
on HDD and ISO fixtures; each must stop in the real-mode rejection halt
loop (IF=0, PE=0) without reaching the kernel. Test results and diagnostic
logs stay in the generated build tree.

Measured on QEMU (December 29, 2026):
- 35/35 host regression cases on the updated source.
- 30/30 selected QEMU regression groups on the final build, including
  low-ram, window-api, compact-windows, clipboard, clipboard-library,
  fileops, recursive-fileops, context-menu, files-context, editor-clipboard,
  desktop-selection, multi-selection, clipboard-history, dynamic-loader,
  driver-manager, device-manager, scheduler, memory, ring3, syscalls, ipc,
  services, applications, desktop, display, many-windows, editor, negative,
  storage and task-manager. This is the selected loader/integration matrix,
  not an exhaustive run of every optional application feature group.
- All 65 artifact SHA-256 hashes matched the publication manifest; the
  production disk pair and its FAT32 system files passed independent
  read-only verification. Normal kernel image: 225280 bytes (220 KiB).
  Final build: `build/dynamic-loader/system-9466820a8b34`.
- Oversized image: 356352 bytes, verified HDD at 8 MiB with Pentium II
  profile and ISO at 64 MiB, six distinct resident images in valid,
  non-overlapping allocated ranges, clean shutdown.
- All eight invalid-boot cases rejected.
- Low RAM: 2 MiB Files direct rendering, 3 MiB Files/Editor and teardown;
  managed memory 672/1696 KiB, peak allocator use 540/748 KiB.
- 1600x900: 16 concurrent Files at 64 MiB (peak 43448 KiB),
  32 at 128 MiB (peak 85632 KiB), all allocated blocks reclaimed.

Peak allocator measurements exclude the reserved kernel and allocator
metadata; they are not total system RAM consumption.

During regression testing, an unnecessary Clipboard service startup under
2 MiB RAM was fixed and two harness assertions were corrected (count only
WINDOW.APP starts in the window API test; restore the actual working image
directory after the compact-window test). All three groups passed on retest.
The final selected-group results are saved in
`build/dynamic-loader/final-acceptance.txt`, host results in
`build/dynamic-loader/host-tests-retest.log`, and the independent disk
verification in the final build's `verified-system.log`.
