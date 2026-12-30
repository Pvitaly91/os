# Plug & Play Manager 1.0

> Update: module ABI 38 / syscall ABI 32 adds the
> [Hardware Resource Manager](hardware-resource-manager.md).
> The architecture and results below describe the original ABI 37
> PnP milestone. Current PnP tests no longer assign RTL8139's BAR externally.

## Architecture

The x86 PCI inventory is now live. A platform-independent Tracker in
`src/core/pnp_manager.hpp` compares PCI function identities and assigned
resources with the kernel-owned dynamic device registry. Arrivals, removals,
replacement at a BDF and BAR/IRQ/decode changes are distinct events.
Records are removed instead of accumulating stale copies; stable PCI BDF
IDs identify present functions. OOM preserves the existing registry and
marks it partial; subsequent scans can retry a missing insertion.

The boot scan seeds bus zero, discovered bus numbers and configured bridge
ranges. Runtime scans advance at most eight slots per 20 ms scheduling
interval, then rest for one second between sweeps. No worker process, busy
wait, recurring full 256-bus probe or event queue is allocated. Scans run
on the normal scheduler stack outside IRQs and frozen graphics RPCs. They
read config registers via mechanism #1 and restore the address latch; they
do not size or allocate BARs, write PCI device configuration or change IRQ
routing. Bridges with no assigned secondary bus cannot expose downstream
devices until configured by firmware or a future resource manager.

The generic driver manager handles optional drivers explicitly marked
Hotplug. Boot-enabled policy is held for the session; next-boot settings
remain staged. Driver attempts follow discovery and resource availability,
and are not repeated endlessly on unchanged failures. The current runtime
driver is RTL8139, using one instance and the exact selected BDF rather
than scanning bus 0 for an arbitrary first matching device. It requires
assigned I/O BAR 0 and enabled I/O decoding. An unconfigured device stays
in Needs resources. Unsupported devices stay Detected. A valid arrival
reuses the validated relocatable resident image (or loads it on demand);
start is deferred while a storage transaction is active. Rare initial
module loading is still synchronous at the safe scheduler boundary.

Removal revokes Ethernet callbacks and stops hardware if the same function
is still present; the driver checks identity and assigned I/O BAR before
accessing ports. Bus mastering is disabled on the still-present function.
On surprise removal no old BAR is touched. The image remains resident
until clean shutdown, allowing safe reinitialization without repeated image
allocation. No live unload of arbitrary driver code is claimed.

## User interface and API

Settings / Devices works in text and graphical mode. The device list
shows live arrival/removal/resource-change counters. It and the Drivers
view refresh automatically when the inventory revision changes. F5 rereads
the current inventory; selected device IDs are preserved across insertion
and removal where possible. Driver enable/disable remains next-boot policy.

Syscall ABI 31 adds **PnpStatus (0x0308, Basic)**, returning a 24-byte
pointer-free `pnp::Status`: revision, added, removed, changed, flags, sweeps.
Existing DeviceCatalog/DeviceRecord and DriverCatalog/DriverRecord calls
retain their wire layouts and numbers. Other programs may sample the
revision before and after reading a catalog; if it changed, reread. Counters
coalesce changes (not a lossless event journal); each application tracks
its own cursor. Devices.app receives scheduler input-refresh notifications,
while other clients can poll PnpStatus at their own interval. No ring-3
register access is added. Module ABI 37 appends the exact PCI-target field
to the kernel-owned driver startup table. Rebuild ABI 36 modules.

## Scope

This is PCI discovery and safe runtime binding of the supported optional
driver on preassigned resources, not a general PCI resource allocator,
ACPI eject implementation, live driver installation/unloading, multi-NIC
driver-instance framework or USB/ATA hotplug. Polling can miss a remove /
reinsert of an indistinguishable function entirely between scans. PCIe
extended configuration, physical machines, UEFI and ARM are not validated.
No built-in assumption of a particular virtual slot is used by the kernel.

## Validation and reproducibility

Host: `plug_and_play`, `driver_manager`, `device_inventory` and
`stable_api_contract`; tests cover bridge discovery, OOM, revision,
resource changes, replacement/removal, safe activation boundaries,
no duplicate activation, policy and allocation cleanup.

QEMU: set `OS_QEMU_STOCK_GROUP=plug-and-play` in the test environment and
run the ordinary acceptance runner with a disposable system pair. The
fixture adds/removes real PCI functions with QMP. For RTL8139 it first
checks Needs resources, assigns a non-conflicting I/O BAR/enable externally
while the VM is stopped, and lets the guest discover and bind it. QEMU's
PIIX4 ACPI eject acknowledgement is also supplied by the fixture, not by
OS. The test verifies absence of an unsupported driver binding, change
notifications in text and hosted graphical Settings, two reconnect cycles,
resident image reuse, Ring 3 API buffer checks and clean resource shutdown.

Final build: `build/pnp/system-40c5de8aa2c3` (ABI 37 / syscall ABI 31).

Measured acceptance (December 29, 2026):

- 36/36 host regression cases; 9/9 selected QEMU regression groups:
  plug-and-play, device-manager, driver-manager, dynamic-loader, low-ram,
  scheduler, memory, window-api, syscalls.
- QEMU E1000 (unsupported) arrived and was removed without loading RTL8139.
  Two RTL8139 insert/configure/remove cycles succeeded; exactly one
  resident image allocated (24 KiB), and no managed allocations or address
  spaces leaked at shutdown.
- The 2 MiB and 3 MiB profiles still passed, with allocator peaks of
  540 and 748 KiB respectively. The PnP test at 64 MiB peaked at 3412 KiB
  of managed allocations, including the tested UI/services (not total RAM).
- The 352 KiB enlarged-kernel HDD/Pentium II and ISO tests passed; all eight
  malformed boot fixtures were rejected. All 65 artifact hashes and the
  installed FAT32 contents matched the publication.

Evidence: `build/pnp/final-acceptance.txt`,
`build/pnp/accept-plug-and-play-7a14c5/test.log`,
`build/pnp/large-kernel.log`, `build/pnp/boot-rejection.log`, and the
final build's `verified-system.log`. Host results are in
`build/pnp/build.log`; the initially unresolved guest linker symbol was
fixed before the successful `guest-build.log` publication.

