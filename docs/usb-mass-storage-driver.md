# USB Mass Storage Driver 1.0

Shared kernel-resident USB class driver on USB Host API 2.0 / USB Hub Manager.
The UHCI, OHCI, EHCI and xHCI drivers retain responsibility for hardware
registers, DMA, endpoint toggles and scheduling. The class driver is shared,
not four duplicated implementations, and is built into KERNEL.BIN (like HID).

## Interface and storage integration

- Detect alternate-setting zero Mass Storage / SCSI Transparent / Bulk-Only
  interfaces (08/06/50) and validate both bulk endpoints, packet sizes, and
  SuperSpeed companion burst field.
- BOT CBW, optional data phase, CSW with signature/tag/residue/status checks.
  Clear an endpoint halt when appropriate, retry a stalled CSW once, and
  perform BOT reset recovery on phase/transport error. Never replay writes
  automatically. SCSI sense is logged on command failure.
- INQUIRY, TEST UNIT READY, REQUEST SENSE, MODE SENSE(6), READ CAPACITY(10/16),
  READ/WRITE(10/16), SYNCHRONIZE CACHE(10). 64-bit sector count and LBA; transfer
  size is bounded by the host API (up to eight 512-byte blocks per request).
- The BlockDevice adapter registers with the common diskio layer; mounted
  FAT12/16/32 and exFAT volumes are available to text and graphics programs
  through the existing Files API. C/D are reserved for the existing IDE
  devices; automatically assign the first free E-Z letter. FatFs uses named
  C-Z volumes with numeric 0-9 compatibility for existing host tools.
- No formatting, partition creation, repair of arbitrary media, or automatic
  writing to an unrecognized filesystem. MODE SENSE write-protect is honored;
  if write capability cannot be confirmed, treat the medium as read-only.
- Publish file changes and refresh Files on mount/unmount. Device Manager
  reports class state, parent, speed and capacity. Physical surprise removal
  unregisters the filesystem without attempting to flush the absent device.
  F10 normal shutdown synchronizes all still-mounted writable volumes.
- Serialize USB class commands against active topology/HID transactions.
  Disk checkpoints permit other tasks to run during ordinary task-context
  transfers; topology teardown waits until the storage guard is released.
- For removable-media devices, periodically check readiness on the idle
  topology path; after SCSI media change/no-media sense, discard the old
  mount and attempt re-identification. A failed transport is not blindly
  retried as a write.
- The phased FileOps state includes source and destination mount generations:
  Step/Commit/Abort and conflict retries are rejected if a drive has been
  replaced. The internal FileOps transfer state grew from 80 to 88 bytes;
  use the kernel and FILEOPS.APP from the same build.

## Launch

In PowerShell:

    Set-Location D:\DEV\CPP\OS
    powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\usb-storage -UsbStorage

A separate persistent usb-demo.img is copied from D.img once. The active
C.img and D.img are not attached a second time. Choose -UsbStorageController
UHCI, OHCI, EHCI or XHCI (default), and optionally -UsbStorageImage with a
separate raw image or -UsbStorageReadOnly. Do not attach a physical disk
directly to this experimental build.

## Verification

Host USB API tests cover descriptor rejection, CBW/CSW tag/signature/residue
validation, READ/WRITE(10/16) and large-capacity encoding. Files tests cover
replacement-media transfer rejection and named slots beyond 0-9.

    $env:OS_QEMU_STOCK_GROUP='usb-storage'
    powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\usb-storage

Runs private exFAT fixtures on all four HCDs and xHCI with an external hub:
copy C to E, detach, reattach, copy E to D, detach, clean shutdown. Raw exFAT
readback validates the bytes on the USB image independently of FatFs.

    $env:OS_QEMU_STOCK_GROUP='usb-storage-multi'
    powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\usb-storage

Tests E: writable exFAT and F: read-only FAT32 simultaneously, rejected
mkdir on F, copy from F to E and independent image content verification
of HELLO.TXT (82 bytes) and FILES.APP (94,208 bytes in the accepted build).

    $env:OS_QEMU_STOCK_GROUP='usb-storage-gui'
    powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\usb-storage

Verifies a live graphical Files window reflects USB attach/remove/reconnect
without reopening it, and E: is synchronized on clean shutdown.

Accepted release: build/usb-storage/system-b31fdf2f7769.
Host CTest 39/39 PASS; five BOT controller/topology cases PASS;
multi-drive, read-only SHA256 unchanged, independent byte readback PASS;
graphical live mount/unmount PASS; USB HID XHCI-HUB and FileOps regressions PASS.
Each QEMU run reports all managed blocks released, no live tasks/VM mappings.
Evidence: build/usb-storage/host-final2.log, qemu-final-all.log,
qemu-final-multi.log, qemu-final-gui.log, regression-hid.log,
regression-fileops.log.

## Scope and limitations

### Import files from a Windows ISO

`tools/vm.ps1 -UsbIso <file.iso>` extracts an ISO9660 image and creates a new
exFAT USB image in the selected build's `usb-imports` directory. It verifies
all imported files byte for byte, then attaches the image as USB Mass Storage
(xHCI by default). The guest can copy files to its ordinary disks. The source
ISO is never changed: this is a host-side conversion, not native ISO9660 file
system support in the guest. Windows `tar.exe` (bsdtar) and the existing
Visual Studio C++ tools are used; only the small host `mkusb` utility builds
on demand, not the OS kernel. `-UsbStorageController` selects another
controller if needed. `-UsbStorageReadOnly` makes the generated USB read-only.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\uefi -RamMiB 64 -UsbIso "D:\Exchange\files.iso"
```

The `usb-iso` QEMU stock group imports the build's ISO, checks the xHCI disk
mount as E:, copies `BOOT.BIN` to D:, and checks clean guest shutdown.
Verified against build `system-5dbce3d01393` on 2026-12-30. Separate host
verification covered nested directories, Cyrillic names and empty files.

### Live USB hotplug from PowerShell

Start the VM using `-UsbStorage` or `-UsbIso`. These options expose QMP only
on localhost (default TCP port 4444; override with `-QmpPort`). In a second
PowerShell window, from the project directory:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\usb-hotplug.ps1 -Action Disconnect
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\usb-hotplug.ps1 -Action Connect
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\usb-hotplug.ps1 -Action Status
```

Use the same `-QmpPort` on both commands if overridden. Disconnect simulates
physical removal, so finish all writes first. Connect reattaches the same image
and preserves its contents; Status reports QEMU attachment, not guest mount status.
Files uses the additive read-only FileRemovableMask syscall to draw a USB-specific
icon and sidebar label, independently of the drive letter or filesystem.

- Partition Manager now discovers multiple FAT/exFAT partitions per block
  device. See [partition-manager.md](partition-manager.md).
  LUN 0 is still the only supported LUN. Multiple LUNs, NTFS/ext filesystems, UAS, optical
  devices, non-SCSI-transparent protocols, 4Kn/other logical sector sizes and
  physical-device qualification are not implemented/tested at this stage.
  Single-slot BOT card readers use this driver; card exchange without USB
  disconnect still needs physical qualification.
- This is not a benchmark or guarantee of high-speed/SuperSpeed throughput;
  currently one transfer in flight per controller, bounded synchronous BOT
  phases and cooperative disk waits. Initial enumeration/mount on scheduler
  path is synchronous. Explicit safe-eject UI is not yet available; do not
  physically disconnect during writes. Surprise removal can lose unflushed
  data and leave scratch files requiring recovery. Path-only queued operations
  and open documents do not yet have a persistent physical-media identity
  across all possible detach/reattach cases.
