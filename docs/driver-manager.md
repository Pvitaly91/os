# Driver Manager 1.0

**Update:** [Plug & Play Manager 1.0](plug-and-play.md) adds runtime PCI
arrival/removal tracking and optional RTL8139 binding on assigned resources,
using the exact selected BDF (module ABI 37, syscall ABI 31). The boot
policy and remaining limitations below continue to apply; the startup-only
and bus-0/function-0 restrictions are superseded for this driver.

Device Manager / Drivers (F2) displays the registered resident drivers. The
table separates the actual state of this boot from the next-boot policy.
Enter opens details; F3 or the Enable/Disable button stages a change, then
F3/Apply confirms it. VGA and PS/2 are required by the current boot workflow.
Speaker, RTL8139 and UHCI are optional. The changes are written to
C:\OS\Configs\drivers.cfg and applied on the next boot, not to live hardware.

## Boot and registration

The common manager in src/core/driver_manager.hpp owns a compile-time manifest
of trusted resident module descriptors. Each descriptor gives its stable
module identity, device class, matching rule, required/optional flag and
optional secondary interface. A compile-time consistency check requires every
registered .DRV module to have a descriptor. The session uses the same generic
loader/activation loop for all entries. The platform supplies matching against
Device Manager's boot inventory, without probing devices again.

Legacy VGA, PS/2 and speaker interfaces are candidates. For RTL8139, only the
first PCI 10EC:8139 bus-0/function-0 candidate is supported by the existing
driver. With no matching PCI hardware, the binary is not loaded. Optional
missing, invalid, failed and disabled drivers do not stop boot; a required
driver failure stops boot. Only validated OSM1 images with the correct role,
identity, architecture, ABI, bounds, checksum and system/read-only attributes
enter the current driver initialization interface. The loader publishes the
driver callback table only on success and when the promised service is present.
The existing resident driver format is not a signature/security sandbox.

Policy uses strict versioned key/value records. Unknown/duplicate driver IDs,
invalid values and attempted disabling of required drivers cause fallback to
safe boot defaults. Missing records default to enabled. No automatic config
rewrite on startup; a confirmed settings change creates or transactionally
updates the file. Revision checks reject stale concurrent edits. Failed saves
do not publish a new policy to the in-memory catalog.

## ABI and security

Syscall ABI 30 (module ABI 36 since [Dynamic Loader](dynamic-loader.md)):
- DriverCatalog 0x0305: Basic, returns count/revision/config-fallback flags.
- DriverRecord 0x0306: Basic, returns pointer-free status and match metadata.
- DriverConfigure 0x0307: SystemUI; additionally restricted to the installed
  Devices.app provider. Validates request and policy, serializes storage,
  saves before publishing. No direct hardware access or resident addresses.

## Current scope

This is configuration/registration and startup lifecycle management for the
resident x86 drivers, not a dynamic driver installation framework. New trusted
drivers require a build-time module and descriptor, including a compatible relocatable image. ATA storage, PIT, PIC and HPET still bootstrap as
built-in code before the system volume is available. No live unload, runtime
hotplug, driver swapping, signature verification, per-device multiple instances,
resource allocation or ARM driver binaries in v1.0. Those require subsequent
PnP/resource/driver ABI work. Driver initialization cannot in general undo
hardware side effects on partial failure; live rollback is not implemented.

Validation: tests/drivers.cpp tests registry, matching, strict config, absent
hardware, optional/critical failure, stale revision, denied critical disable,
failed save and simulated reboot. QEMU regression group driver-manager exercises
the actual Ring 3 UI and persistent policy across HDD boots with a virtual NIC.
