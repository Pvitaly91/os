# USB Hub Manager 1.0

**Update:** [USB HID Driver 1.0](usb-hid-driver.md) now binds eligible USB keyboards and relative mice. The scope and verification below describe the original hub milestone.

Common Ring 0 enumerator for the four USB Host Controller API backends.
It owns a per-controller dynamic tree (root hub, external hubs, downstream
ports and devices). The Device Manager exposes the topology to Ring 3;
no raw DMA or controller operations are exposed to applications.

## Architecture

- `src/core/usb_host.h` USB Host ABI 2 adds `configureHub` and
  `USB_PORT_DISABLE`. Non-USB module ABI and syscall ABI are unchanged.
- `src/core/usb_controller.hpp` validates controller ownership, configured
  parent hubs, downstream port ranges, endpoint and transfer lifetimes.
- `src/core/usb_hub.hpp` validates device, configuration and USB2/USB3 hub
  descriptors before using them. USB2 accepts the shorter legacy/emulated
  PortPwrCtrlMask length on multiples of eight ports; the removable bitmap
  is always present. Class detection uses the device class or the first
  alternate-setting-zero interface of the first configuration.
- `platform/x86/usb_root_probe.inc` is a nonblocking enumeration state
  machine, with dynamically allocated hub nodes and port records. One
  in-flight control request per controller keeps DMA buffers owned until
  terminal completion. Round-robin port status polling uses the same
  control transfer API for all non-root hubs. No continuously busy loop.
- Enumeration resets the port, opens EP0, reads the first eight descriptor
  bytes, adjusts EP0, assigns an address, reads full descriptors, configures
  hubs, powers switched ports and observes the power-good delay. Address-zero
  failures on legacy HCDs disable the affected port before another device
  can use the default address; if disable cannot be established, scanning
  that controller is conservatively stopped until controller rebind.
- The HCD owns physical address/slot assignment. UHCI/OHCI/EHCI support
  independent addresses and parent topology. xHCI uses route strings,
  parent slot context and transaction-translator topology; Configure
  Endpoint updates the hub slot context. A single-TT configuration is used.
- Disconnect is leaf-first, releasing endpoints, HCD devices, inventory
  entries and RAM. Controller removal/stop revokes DMA before the hub tree
  is released. Ring 3 inventory is read-only, with a generation notification
  via Plug & Play. Existing Driver Manager loads the HCD modules; USB
  leaf-class driver matching is not implemented yet.

In Settings > Devices, USB records show class, VID/PID, upstream ID, port,
speed and hub port count. Hubs are marked ready, leaf devices are marked
`Class driver pending` until their actual class drivers exist.

## Scope and limitations

The tree itself has no fixed software hub/device count: it allocates as
needed subject to USB topology/address bounds, available RAM and HCD
resources. Legacy USB addresses are limited by the protocol to 127;
legacy software endpoint capacity is 128 per controller. The current xHCI
backend retains 8 slots and 24 endpoint rings; no more than one resident
controller instance per HCD type. USB topology is bounded to six external
levels after the root, with hardware routing constraints on xHCI.

Current polling uses hub control requests instead of status-change
interrupt endpoints. EHCI supports high-speed children; split transactions
for full/low-speed children behind high-speed EHCI hubs are not implemented.
QEMU's `usb-hub` device is full-speed, so downstream EHCI and SuperSpeed
external hubs are not validated by this fixture. Native USB 3 hub operation,
physical-hardware tests, composite-device interface binding, HID input and
mass-storage block/filesystem support remain future work. Recognizing a
storage device does not mount it; recognizing a keyboard does not yet make
it an input device. No USB diagnostic transfer client runs in release builds.

## Build and tests

Release: `build/usb-hub/system-4ddcd6a613f3` (x86 BIOS).
Host regression suite: 39/39 passed. QEMU UHCI, OHCI and xHCI: two nested
hubs, HID leaf detection at depth 2/3 and mass-storage class at depth 2, leaf reconnect, subtree removal,
Ring 3 inventory and clean shutdown (zero outstanding memory blocks).
Existing UHCI, OHCI, EHCI and xHCI root/PCI hotplug regression groups and the USB Controller group also passed.

Test command (Windows PowerShell):

```powershell
Set-Location 'D:\DEV\CPP\OS'
$env:OS_QEMU_STOCK_GROUP='usb-hub'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\usb-hub
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

Interactive profile `-UsbHub` attaches two hubs and a read-only synthetic
USB storage device behind them while retaining PS/2 keyboard/mouse for
OS interaction. It does not provide USB class I/O.
