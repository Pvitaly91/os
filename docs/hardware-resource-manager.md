# Hardware Resource Manager 1.0

The resource manager is a kernel service, independent of the Device Manager
and Driver Manager. The latter discover and bind drivers, respectively;
the resource manager tracks address ranges, reports conflicts, and provides
the exclusive reservation mechanism. No Ring 3 application can program
ports, IRQs, DMA or PCI configuration through this API.

## Resource model

`src/core/hardware_resources.hpp` is a platform-independent dynamic ledger.
Records have a device owner ID, resource kind, flags, slot, 64-bit start
and length. Resources currently include I/O ports, MMIO, IRQ, ISA DMA
channels and physical DMA buffers. It distinguishes fixed platform
resources, firmware allocations, conservative reservations, OS assignments
and informational IRQ hints. Existing overlapping reservations are
reported rather than silently dropped; new exclusive allocations fail on
overlap. IRQ sharing is supported by the ledger only when both claims
explicitly opt in. No IRQ handler routing is implied by this flag.

There is no fixed device or reservation count. The ledger grows on demand;
allocation failure is visible and disables new claims rather than risking
overlap. Checked half-open ranges avoid wraparound, and aligned first-fit
allocation is available by kind and aperture. Releasing an owner frees
its reservations, without removing those of another device.

## x86 integration

- On boot reserve the legacy interfaces used by the kernel and record
  firmware PCI BARs and IRQ hints. All PCI discovery remains read-only.
- Known RTL8139 I/O BAR0 and PIIX IDE bus-master BAR4 have exact sizes.
  Unknown nonzero BAR sizes are represented as conservative aligned
  reservation bounds, not as measured device sizes. 64-bit BAR pairs
  are kept as one MMIO range.
- Before RTL8139 starts, check that its I/O range is recorded, precisely
  sized, nonconflicting, aligned and decoded. A firmware-assigned BAR is
  accepted independently of CPU model or QEMU identification.
- Automatic allocation is currently enabled only for the validated
  QEMU TCG i440FX/PIIX root-bus profile, within its conservative
  0xc000–0xcfff I/O aperture. No arbitrary aperture is assumed on real
  hardware or behind PCI bridges. For the recognized, unconfigured
  RTL8139, verify that I/O, MMIO and bus mastering are disabled, probe
  only BAR0, restore it, reserve an aligned 256-byte range, program
  the BAR and enable I/O decode. Verify readback and roll back on failure.
  Do not write unrelated or unsupported devices.
- PnP updates reservations on arrival, resource change, and removal.
  If another observed device reserves an overlapping range, the bound
  RTL8139 is suspended: disable its I/O decode and bus mastering,
  detach callbacks and release DMA claims. Resume the same owned BAR
  after the conflicting reservation disappears, if the function and BAR
  are unchanged. A removed device frees the BAR reservation.
- The trusted driver startup callback validates that both RTL8139 DMA
  buffers are inside its own resident image and do not overlap another
  registered DMA buffer before allowing bus mastering. Failed starts,
  removal and shutdown release the registrations only after quiescing
  hardware where applicable. This is physical ownership accounting,
  not an IOMMU or a security boundary against a malicious Ring 0 driver.

## API and UI

Syscall ABI 32 adds `ResourceCatalog` (0x0309, Basic) and
`ResourceRecord` (0x030a, Basic). The read-only pointer-free ABI has
an 8-byte catalog and 32-byte resource record. Across Ring 3 the DMA
buffer physical base is zeroed to avoid disclosing resident kernel module
addresses. Device details in Settings / Devices display resource
base, size, source, conflicts and incomplete status. PCI IRQ hints
are not exclusive routing assignments. As with the device catalog,
clients should sample the PnP revision before and after a multi-record read.

Module ABI 38 adds `claimDma` to the driver startup table. Rebuild the
kernel and all modules together; existing call IDs/capabilities are
unchanged. The callback is scoped to the current synchronous driver
start and is not a user-mode API.

## Validation

`hardware_resource_manager` host test checks exact and overlapping
ranges, first-fit alignment, reuse, IRQ sharing/hints, DMA claims,
64-bit MMIO, overflow, more than 600 registered ranges, and out-of-memory
handling and cleanup. `stable_api_contract` checks the new calls without
changing the established numbering.

The `plug-and-play` QEMU group verifies automatic BAR allocation with
no fixture BAR assignment for RTL8139, reservation reuse after removal,
DMA registration and cleanup, unbound PCI functions, conflict suspension
and recovery, live text/GUI inventory refresh, and the Ring 3 API.
The conflict fixture assigns an overlapping address to an unsupported
function **with decode disabled**. ACPI eject acknowledgement in the
fixture is still external; OS ACPI hotplug is not implemented here.

## Remaining work

Full platform resource discovery (ACPI _CRS, PCI bridge windows,
firmware-reserved ranges), general unconfigured PCI MMIO/IRQ
assignment and interrupt routing, actual ISA DMA channel programming,
hardware DMA mapping/IOMMU, PCIe/UEFI and ARM backends, multiple
instances of a network driver, and physical hardware validation.
The present OS still supports only its registered drivers. The
generic ledger is not a claim of universal device support.

## Build and measured acceptance (December 29, 2026)

Published candidate: `build/resources/system-3fbdf74ecc91`.
Module ABI 38 / syscall ABI 32; SHA-256 of kernel:
`305AB42FD37E1905332C442E2163F1C7AC0ABB30F97964C3BF9C2BFAD5DFFB7F`.

- Host CTest: 37/37 passed (including the new ledger test).
- Final candidate QEMU acceptance: 9/9 selected groups passed:
  plug-and-play, device-manager, driver-manager, dynamic-loader,
  low-ram, scheduler, memory, window-api, syscalls.
- RTL8139 hotplug automatically obtained I/O 0xC100–0xC1FF (256 bytes).
  An intentionally conflicting reservation suspended the driver and
  removal of that reservation resumed it. After unplug/replug the
  same I/O range was reused. The resident driver image was loaded once.
  Both DMA buffers (10,256 and 1,514 bytes) were claimed on all three
  successful starts; Ring 3 verified no DMA claims after removal.
- Text and graphical resource details verified visually. Clean shutdown
  in the PnP test reported all managed memory blocks released.
- HDD/Pentium II (8 MiB) and ISO (64 MiB) dynamic-loader tests passed.
  This is an emulated CPU profile, not physical Pentium II certification.

Evidence: `build/resources/build.log` (host tests),
`build/resources/guest-final.log`, `build/resources/final-regressions.txt`,
`build/resources/pnp-ui-final.log`,
`build/resources/accept-0e2e74efcdf4/disks/plug-and-play.log` and
`resource-graphics-details.png`, `resource-text-details.png` in the same
directory. Disposable acceptance disk images are not needed for
reproduction; the published system pair remains untouched.
