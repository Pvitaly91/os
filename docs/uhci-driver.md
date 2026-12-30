# UHCI Driver 1.0

Resident `C:\OS\Drivers\uhci.drv` (module ID 40) implements the USB 1.x
Universal Host Controller Interface using USB Host ABI 1. Module ABI 38
and syscall ABI 32 are unchanged. This is a working first hardware backend,
not yet a high-throughput general-purpose USB stack.

## Hardware ownership

- Match PCI class/subclass/programming interface 0c/03/00 rather than a
  single vendor/device ID. Require exact, conflict-free 32-byte BAR4 I/O
  resource and I/O decode. On the verified QEMU i440FX root PCI topology,
  the existing Resource Manager can size and assign a previously unassigned
  BAR while command I/O, MMIO and bus-master bits are all disabled; no
  guessed physical-hardware aperture is used.
- Disable bus mastering and legacy USB SMI, halt/reset the controller,
  detect root ports, and initialize USBFRNUM, USBFLBASEADD and USBSOF.
- Use a 4-KiB-aligned 1024-entry frame list, 16-byte aligned QH and TD, and
  a 64-byte DMA bounce buffer in the resident driver's identity-mapped
  memory. Hardware Resource Manager records all four regions (4192 bytes).
  HCD registration precedes enabling PCI bus mastering.
- No IRQ is attached: hardware performs the packet on its frame schedule,
  and bounded result polling runs on the serialized scheduler path. Root
  reset and SET_ADDRESS recovery are tick-based, without a busy wait for
  USB protocol delays.
- On cancellation, timeout and detach, stop the schedule or revoke and
  verify PCI bus mastering before allowing the caller to release buffers.
  Inaccessible controllers are not touched via stale I/O ports. Failed DMA
  revocation quarantines the driver and prevents resident memory release
  at shutdown. PCI resource conflicts revoke I/O and DMA.

## Transfer contract and limits

Control SETUP/DATA/STATUS stages, DATA0/DATA1, short IN packets, bounded
retries, stall, timeout and cancellation are handled by a conservative
single-packet DMA engine. Bulk and interrupt endpoint handling is present;
periodic endpoints use eligible frame-list entries (interval rounded up to
power of two). A failed non-control transfer requires endpoint reset after
clearing halt to avoid ambiguous toggle reuse. The HCD uses one active
transfer at a time and returns USB_BUSY rather than corrupting another job.
The transfer length limit in this revision is 4096 bytes (client may split
larger requests); timeout range is 1..60000 ms. The engine halts/restarts
between packets to prove descriptor ownership; this is not optimized for
throughput. Additional UHCI instances await multi-instance resident driver
loading. Low/full-speed root devices are supported by the contract; only
full-speed emulated devices were exercised. Root port power is always on;
external hubs, selective suspend/resume, isochronous and class drivers
are not yet implemented.

`usb_root_probe.inc` is a minimal class-neutral root-port discovery client
of `UsbHostApi` only: connection detection, reset, eight-byte device
header, EP0 max packet adjustment, SET_ADDRESS, complete 18-byte device
descriptor, VID/PID logging, handle release and re-probe on reattachment.
It does not configure interfaces, expose USB children in Device Manager,
or provide operating-system input or disk access. Full enumeration and
class-driver binding follow in the next USB stack milestones.

## Verification

- 39/39 host regression tests, including exact UHCI BAR resource gate.
- QEMU group `uhci-driver`: real controller DMA control transfers on two
  full-speed devices (USB mouse/tablet), detach/reconnect, separate run
  with emulated Pentium II and 8 MiB RAM, live PCI UHCI hotplug with verified
  I/O assignment, real descriptor transfer and controller removal. All
  scenarios end with clean shutdown and MEM EXIT blocks=0. The interactive USB-hub profile and Ring 3 resource/driver inventory were also checked.
- USB Controller API, Plug & Play, Driver Manager and Device Manager
  QEMU regression groups pass. Driver Manager tests select RTL8139 by its
  registry row rather than assuming it is last.
- Actual bulk/interrupt hardware transactions, physical hardware, and USB
  HID or Mass Storage functionality are not claimed verified yet.

Build: `build/uhci/system-bb29ee79a4b3`. Logs: `build/uhci/host3.log`,
`build/uhci/final-uhci-driver-ui.log`, `build/uhci/final-driver-manager.log`,
`build/uhci/verified-usb-controller.log`, `build/uhci/verified-plug-and-play.log`,
`build/uhci/verified-device-manager.log`.

Interactive profile (a USB hub as a descriptor-only device, leaving QEMU's
PS/2 keyboard/mouse input intact):

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\uhci -RamMiB 64 -Uhci
```
