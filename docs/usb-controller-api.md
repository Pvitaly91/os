# USB Controller API

**Current ABI 2:** see [USB Hub Manager](usb-hub-manager.md) for the new `configureHub` callback, downstream addressing, port disable operation and topology rules. The original ABI 1 milestone is retained below for historical context.

**Update:** [UHCI Driver 1.0](uhci-driver.md) is the first real backend. The following describes the initial API milestone and its original scope.

This is the **Ring 0 host-controller abstraction**, not an implementation of
the four physical host-controller drivers. No USB HID, storage, enumeration
or external hub driver is installed by this milestone.

## Hardware discovery

The existing PCI Device Manager recognizes the four standard programming
interfaces within class 0C/03: UHCI (00), OHCI (10), EHCI (20), xHCI (30).
USB candidates are logged and named individually in Devices, including
arrival/changes through Plug & Play. Other USB programming interfaces remain
unknown. UHCI uses an I/O BAR4; the other supported HCI types describe MMIO
BAR0, including a 64-bit BAR pair. No BAR sizing, reset, DMA setup or legacy
USB handoff is attempted on an unbound controller.

The registration gate requires a known HCI type, valid descriptor, matching
PCI identity, a decoded and precisely accounted, non-conflicting register
range in the Hardware Resource Manager. Conservative estimated reservations
do not grant hardware access. Future controller drivers need verified BAR
acquisition, IRQ routing, DMA allocation/mapping and controller ownership
handoff; the current stage deliberately does not synthesize those operations.

## Driver contract

`src/core/usb_host.h` is a C-compatible versioned contract, with
`USB_HOST_ABI=1` (macro `OS_USB_HOST_ABI`). A USB driver receives the
optional `Devices.usb` extension and obtains the table using
`devices_usb(d)`. Its capability table describes type, root port count,
supported speeds and max transfer length. `UsbHcdOps` is the backend
implemented by a UHCI/OHCI/EHCI/xHCI driver. The resident driver owns
controller-specific registers, schedules/rings, device-address assignment,
transaction translators, DMA bounce buffers and timeout implementation.
The kernel does not assume a particular controller format.

The prior Devices table prefix and its byte count are preserved for existing
non-USB drivers. The USB extension has its own ABI and size; no Ring 3
syscall, module file format, syscall ABI or portable application ABI changes.

`src/core/usb_controller.hpp` implements a dynamic, serialized manager:
controller objects are identified by PCI owner ID and non-recycled handles;
device objects capture root/parent hub topology; endpoint objects capture
direction/type/packet/interval and use private HCD cookies. Several controllers
and outstanding transfers can coexist; no fixed four-controller or job count.
All allocation failures are explicit. Controller binding by class code is
supported in Driver Manager matching, but true multi-instance resident
driver loading is a subsequent hardware-driver integration task.

## Transfer lifecycle

1. Query root port status; request reset or power changes using port commands.
2. Open a device, allowing a root port or an already addressed parent hub.
3. Open EP0, perform control transfers, and address the device through the
   HCD-specific Address Device operation.
4. Open configured bulk/interrupt endpoints after addressing.
5. Submit a transfer. USB_OK means accepted, not completed; the descriptor
   is borrowed only for the duration of submit, and the HCD copies it.
   The caller retains its kernel buffer until result reports terminal USB_OK.
6. Poll result (USB_PENDING means still owned); request cancellation if needed.
   Cancellation is asynchronous, and never authorizes early buffer release.
7. Reset an endpoint after clearing its halt, only once its outstanding
   transfers are terminal; close endpoints and then devices (busy if
   children/transfers remain).

Control setup length and direction are checked. Endpoint and packet
parameters, speeds and root port ranges are validated. Terminal completions
cannot report more bytes than submitted. Bulk and interrupt transfers are
defined alongside control. Isochronous transfers intentionally return
USB_UNSUPPORTED until a per-packet scheduling/completion contract is added.
The backend is responsible for bounded and nonblocking submission,
cancellation, port commands and result polling. Open/close operations must
finish or reject without leaving an untracked backend object; hardware
addressing may report pending and be retried. IRQ handlers must not call
the manager directly; their HCD collects events for later serialized use.

## Disconnect and shutdown

PnP revokes a bound USB controller on resource/identity change or removal.
Accessible and physically removed cases are distinct. A changed/removed
function must not be accessed via stale MMIO or I/O addresses; if still
present its bus mastering must be disabled and verified before revocation.
HCD stop must acknowledge that DMA is quiesced before the core releases
controller/device/endpoint records. All outstanding requests subsequently
return USB_DISCONNECTED. A failure to establish quiescence quarantines the
controller and retains its ownership and buffers, rather than pretending
that the transfer was cancelled. Ring 3 receives no raw controller callback,
DMA physical address, or register access through this API.

## Test coverage

- Host tests: all four HCI types, malformed BARs and 64-bit MMIO, legacy
  Devices prefix, class matching, independent handles, topology, control
  transfers, bulk/cancel, invalid arguments, OOM, stale handles after detach,
  quarantine/retry, resource registration gates, endpoint reset and complete dynamic cleanup.
- QEMU: PCI inventory with all four controller models and a subsequent xHCI
  hotplug and removal; no false Ready state or DMA claims for an unbound controller.
- Real USB control DMA transfers are verified in QEMU for UHCI, OHCI, EHCI and xHCI. EHCI and xHCI also have isolated bulk IN/OUT and interrupt DMA hardware tests. See [UHCI](uhci-driver.md), [OHCI](ohci-driver.md), [EHCI](ehci-driver.md) and [xHCI](xhci-driver.md). Physical hardware and general USB class drivers remain unverified.

