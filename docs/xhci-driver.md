# xHCI Driver 1.0

Independent resident Ring 0 driver, module 43, installed in
`C:\OS\Drivers\XHCI.DRV`. Uses USB Host ABI 1 without adding a syscall or
requiring changes to USB clients. PCI class 0C/03/30. Driver Manager handles
binding and PnP handles removal with the Hardware Resource Manager.

## Implementation

- Validates 32-bit and 64-bit PCI BAR0 apertures below 4 GiB, sizes them
  while memory and bus master decoding are disabled. Owns MMIO only within
  the verified ledger; maps each required register page.
- Firmware legacy handoff, halt/reset, page-size validation, Supported
  Protocol port ranges and slot type, root-port power/reset/status.
- Device/endpoint contexts in both 32- and 64-byte layouts, DCBAA,
  scratchpad pointers, command ring, event ring and transfer rings.
- Enable Slot, Address Device, Evaluate Context, Configure Endpoint,
  Disable Slot, Stop Endpoint, Reset Endpoint and Set TR Dequeue Pointer.
  xHCI sets the USB address natively; the common API does not issue a
  duplicate SET_ADDRESS setup request.
- Control, bulk and interrupt DMA; terminal completion, short IN, timeout
  and explicit cancellation. DMA ownership is revoked on fatal error or
  removal before resource release. One serialized in-flight transfer per
  controller, shared 4 KiB bounce buffer; no busy-loop polling of transfers.
- Global core enumerator recognizes all 255 possible root ports and
  decodes the SuperSpeed EP0 packet exponent.

The initial implementation uses bounded resident DMA storage, not an
unlimited device/endpoint allocator: eight slots, 24 endpoint rings, up to
16 scratchpad pages and one controller instance per HCD type (same existing
Driver Manager policy as older HCDs). Requests outside these capacities
fail rather than silently overrun. The xHCI image is 140 KiB including
resident DMA storage. Supported Protocol PSI custom speed mapping, BARs
above 4 GiB, physical firmware ownership behavior, multiple instances of
one HCD type, isochronous transfers, streams, MSI/MSI-X, external hubs,
and general HID/Mass Storage class drivers remain future work. Standard
speed IDs are recognized; SuperSpeedPlus and full/low-speed xHCI transfers
are not verified by this stage. The proof of USB 3.x is 5 Gbit/s SuperSpeed
enumeration, not a throughput benchmark or a claim of USB 3.2 compatibility.
The diagnostic mass-storage client performs read-only SCSI INQUIRY; it
does not mount a filesystem.

Specification: [Intel xHCI 1.2b](https://cdrdv2-public.intel.com/625472/625472_xHCI_Rev1_2b.pdf).

## Validation

- Host suite 39/39, including updated xHCI MMIO resource validation.
- QEMU release: high-speed and SuperSpeed real descriptor transfers,
  25 device reconnect cycles (command/event ring wrap), Ring 3 device/resource API, all four HCDs simultaneously,
  Pentium II + 8 MiB RAM, PCI controller arrival, resource assignment,
  transfer and detach. Clean task, VMM and memory shutdown in all four
  scenarios.
- QEMU diagnostic: repeated short control reads across transfer-ring wrap on both speeds, SuperSpeed read-only BOT INQUIRY, short IN and CSW,
  high-speed interrupt report and cancellation. EHCI bulk and interrupt
  tests also pass on the same diagnostic kernel.
- First initialization attempt failed because QEMU reads the ERST through
  DMA when the table register is configured; bus mastering must be
  enabled after binding/claims but before ERST programming. Re-tested.

Release: `build/xhci/system-5cc6c59ec894`.
Diagnostic: `build/xhci-diagnostics/system-01113c6fdc84`.
Evidence: `build/xhci/host-final.log`, `build/xhci/verified-final.log`,
`build/xhci-diagnostics/transfers-final.log`,
`build/xhci-diagnostics/ehci-regression.log`.
Driver image SHA-256 (both builds):
5564B9EF6D7AE9252B993E9C666227DD3258B5C9FAAE012CAF2A90A82C5830A6.

## Run and tests

```powershell
Set-Location D:\DEV\CPP\OS
powershell -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\xhci -RamMiB 64 -Xhci
```

The interactive hardware profile attaches a USB 2 mouse and read-only USB
3 storage for discovery only. They do not replace the current PS/2 input
or IDE drivers. For four controller models pass `-Uhci -Ohci -Ehci -Xhci`.

```powershell
$env:OS_QEMU_STOCK_GROUP='xhci-driver'
powershell -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\xhci
$env:OS_QEMU_STOCK_GROUP='xhci-transfers'
powershell -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\xhci-diagnostics
Remove-Item Env:OS_QEMU_STOCK_GROUP
```
