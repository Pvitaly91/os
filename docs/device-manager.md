# Device Manager (v1.0)

**Update:** [Plug & Play Manager 1.0](plug-and-play.md) supersedes the
boot-only PCI snapshot described below (Device Manager 1.2, ABI 31).
The text and graphical Devices views now track live PCI changes; ATA and
legacy interfaces remain boot inventory with cached status.

The x86 kernel inventories the boot CPU, managed memory, PIC/PIT/HPET,
legacy interfaces, initialized resident drivers, ATA disks and conventional PCI
functions. PCI configuration mechanism #1 is used during startup only. All
256 bus numbers are considered; multifunction headers determine which functions
are enumerated. No PCI BAR sizing or PCI configuration data writes are performed.
The address latch is restored. PCI IRQ information is a firmware hint and the
BAR entries are assigned bases, not resource lengths.

The register grows geometrically on demand. A failed allocation leaves existing
records valid and sets the catalog's Incomplete flag. Its memory is returned
before final kernel memory accounting. No recurring hardware polling task is
created. The catalog is a boot snapshot; ATA Ready/Offline reflects the
existing block layer's cached status. F5 rereads the catalog and status, not
the hardware buses. Hardware interfaces represented as legacy entries can be
related to PCI controller entries but are not duplicate driver bindings.

## User mode

Open Settings / Devices in graphics mode (embedded in the existing Settings
window), or select Devices in text Settings. The module is also directly
launchable at C:\OS\Apps\Settings\devices.app, with its own window or text
interface according to launch mode.

- Up/Down, Home/End and PageUp/PageDown navigate the inventory.
- Enter / Details reveals device class, driver, IRQ or IRQ hint, I/O ports,
  assigned BARs and capacity where applicable.
- F5 refreshes the snapshot; Back closes the detail view.
- Tab selects the next configured Settings section when hosted.

Settings availability is configured in settings.cfg, Section.Devices.
No per-user hardware settings are written by this read-only component.

## API contract

Syscall ABI 29 appends DeviceCatalog (0x0303) and DeviceRecord (0x0304);
both require Basic capability and validate writable user buffers. Existing call
numbers and module ABI 35 are unchanged. No user-mode port I/O privilege or
arbitrary register access is granted.

See src/core/device_inventory.hpp for pointer-free fixed-width structures and
src/apps/device_api.hpp for typed wrappers. The catalog reports count and flags;
record IDs distinguish legacy interfaces from PCI bus/device/function
identifiers. PCI vendor/device IDs and class/revision are raw numeric values.
Unbound PCI functions remain Detected. The RTL8139 driver binding is reported
only for the first matching bus-0/function-0 candidate of the current driver.
Legacy Ready means the current OS initialized that interface; it does not
assert that an external peripheral is physically connected.

## Scope and validation

No USB enumeration, ACPI device model, PnP/hotplug, dynamic driver binding,
driver install/uninstall, enable/disable, IRQ re-routing or BAR sizing in v1.0.
Unknown PCI devices expose class and vendor/device IDs rather than fabricated
friendly names. The current PC-specific IDE, PS/2, PIC/PIT, and HPET
architecture is preserved.

Host tests: device_inventory, stable_api_contract, module_format_and_utf8.
Guest regression: OS_QEMU_STOCK_GROUP=device-manager (QEMU test runner).
SYSCALL.APP key D checks the catalog, invalid pointers/indices, required boot
devices and reports ATA and bound RTL8139 records over serial. Tests exercise
the normal two-disk configuration without a NIC and a single-disk configuration
with the QEMU RTL8139 device.

Since ABI 30, F2 opens the [Driver Manager](driver-manager.md) for registered resident driver status and next-boot policy. Binding now uses the trusted driver descriptor manifest.
