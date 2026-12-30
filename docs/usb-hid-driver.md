# USB HID Driver 1.0

Shared kernel-resident HID class driver using the existing USB Host API 2.0
and USB Hub Manager. No new application, syscall or module ABI. The class
logic is separate from HCD register/DMA logic; it is currently built into
KERNEL.BIN, not an independently loadable HID.DRV module.

## Implementation

- `src/core/usb_hid.hpp`: bounded alternate-zero interface discovery, Boot
  keyboard decoding (six simultaneous ordinary keys, left/right Ctrl/Shift
  masks, Caps Lock, key edges, rollover rejection, autorepeat), US character
  layout and existing system navigation/function/clipboard commands.
- Relative mouse support: Boot 3-byte mouse fallback; validated HID short
  report descriptor parser for relative X/Y, first three buttons, wheel,
  signed 8/16-bit and other widths up to 16 bits, report ID, padding and
  usage ranges. Do not infer the wheel from an arbitrary fourth Boot byte.
  Absolute tablet/touch reports are not interpreted as relative motion.
- Detects multiple eligible interfaces in one device. Each active interface
  has independent held state and an interrupt IN endpoint; aggregate
  button/modifier counts prevent one USB device releasing another's state.
- USB Hub Manager sets the configuration and selects Boot keyboard or
  mouse Report protocol (falling back to Boot mouse when appropriate).
  Non-Boot relative mouse interfaces may bind by report descriptor. Every
  active leaf record is exposed in Device Manager as a ready USB HID device.
- `pollHid` serializes progress and rotates HID endpoints between topology
  scans. The current HCDs have one in-flight transfer per controller; a
  bounded 30 ms request timeout permits the topology scanner to proceed
  even when an idle keyboard or mouse NAKs. Interrupt IN idle timeout is
  reusable without spuriously resetting the legacy data toggle; legacy HCDs
  re-check DMA retirement after quiescence at the timeout boundary.
- Session input merges USB and existing PS/2 events with fair source order.
  Existing text/graphics APIs, Ring 3 window routing and application code
  need no new input calls. The USB event queue is bounded and overflow
  restores an authoritative button snapshot; losses are logged on exit.
- Device removal releases held keys/buttons and endpoints before freeing
  memory. A fatal interrupt error releases held state, marks a leaf as
  DriverFailed when no active interface remains, and requires reconnect.
  Stop/revoke DMA before releasing a controller's HID and hub tree.
- USB-only boot: when PS/2 initialization fails and at least one USB HCD
  successfully binds, the boot proceeds to allow USB keyboard enumeration.
  The normal required-driver configuration and failure when neither input
  path is available are retained. This was exercised with QEMU i8042=off.

## Build and launch

Release: `build/usb-hid/system-bf11b635dadf`.

```powershell
Set-Location 'D:\DEV\CPP\OS'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\usb-hid -UsbHid
```

Use `-UsbHidOnly` instead of `-UsbHid` to disable the emulated PS/2 controller.
Both profiles use xHCI with an external USB hub, keyboard and mouse.

## Validation

- Final host suite: 39/39 passed, including descriptor bounds/malformed
  reports, keyboard state and repeat, clipboard chord, multi-device button
  ownership, signed mouse motion, wheel and detach.
- QEMU UHCI/OHCI direct FS, EHCI direct HS, xHCI direct FS, xHCI behind hub:
  text application launch, graphical Ring 3 key and click, wheel, mouse
  remove/reconnect while holding a button, keyboard unplug, PS/2 fallback,
  USB keyboard reconnect, clean shutdown with no live memory blocks.
- QEMU xHCI USB-only (`i8042=off`): desktop and GUI interaction, wheel,
  mouse and keyboard reconnect without PS/2, zero PS/2 IRQs, clean shutdown.
- Existing Driver Manager, USB Controller, USB Hub and four HCD regression
  groups are also exercised. Use the following command for the HID suite:

```powershell
$env:OS_QEMU_STOCK_GROUP='usb-hid'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\usb-hid
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

For an individual fixture set `OS_QEMU_HID_PROFILE` to UHCI, OHCI, EHCI,
XHCI, XHCI-HUB or USBONLY. Logs remain under the release acceptance directories.

## Limitations and subsequent work

The current implementation is not a complete generalized HID stack. Report
protocol keyboards/NKRO, keyboard LED output, media keys, touch/tablets,
gamepads, additional mouse buttons, report layouts split across multiple
mouse IDs, and non-US keyboard layout are not implemented. Boot compatible
keyboards and standard relative mice are supported; arbitrary vendor-defined
HID devices are not claimed. PS/2 modifier snapshots cannot be shared fully
with USB devices; USB-to-USB modifier aggregation works. Endpoint stall
recovery requires disconnect/reconnect. HCD resource limits, EHCI split
transactions, single-job polling latency and native hardware verification
remain as described in USB Hub Manager. No physical hardware was tested.

Specification: USB-IF HID Class Definition 1.11,
<https://www.usb.org/sites/default/files/hid1_11.pdf> (Boot reports and
Set_Protocol; report protocol descriptor parsing).
