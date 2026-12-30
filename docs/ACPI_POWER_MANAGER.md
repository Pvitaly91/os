# ACPI and Power Manager (x86 BIOS)

## Architecture

* `src/core/acpi.hpp`: portable firmware-table reader. Validates RSDP
  (including extended checksum), RSDT/XSDT, FADT, DSDT, SSDT lengths and
  checksums. Copies fixed power registers and simple literal AML information.
* `platform/x86/power_runtime.cpp`: discovers tables before paging, using
  the boot memory map; performs hardware transitions after the ordinary OS
  shutdown and device cleanup. No QEMU-specific S5 port is hardcoded.
* `src/core/power.hpp` and `src/apps/power_api.hpp`: fixed-width status
  structure and Ring 3 API. `PowerStatus` is read-only (Basic capability).
  `PowerRequest` requires SystemUI and the installed Power provider identity.
  It exits the requesting provider via the normal Action::Shutdown path.
* `C:\OS\Apps\Settings\power.app`: independent text/graphical settings
  provider, embedded by Settings, with confirmation. Close other application
  windows before requesting shutdown or restart. Settings catalog defines its
  location and enabled state. There are no mutable power preferences yet.

## Supported transitions

S5: legacy PM1 control registers (I/O or memory GAS), ACPI enable through
SMI_CMD if required, or hardware-reduced sleep control. Drives must first
synchronize, including dynamically mounted volumes. When sync fails, the
existing retry/cancel dialog is retained; cancel clears the restart intent.

Restart: FADT reset register when the firmware advertises it and the register
is supported, then the 8042 reset fallback when permitted. When firmware
cannot perform shutdown, F10 still stops after clean teardown, allowing
manual power-off. No unverified emulator-specific power writes.

Firmware data: RSDP revision, available literal sleep states, battery device
objects, first battery's literal _BIF/_BIX/_BST data, and static _PSR adapter
status where available. Unknown values are represented as 0xffffffff.
These are boot-time observations, not live sensors.

## Deliberate initial-release boundaries

This is not a full AML interpreter. The static recognizer does not evaluate
general AML methods, OperationRegions, embedded controller transactions,
notifications, or dynamic battery measurements. Battery readings may remain
unknown even when physical batteries exist. Sleep S1/S3/S4 transitions are
not enabled: device suspend/resume, firmware wake vectors, and power policy
must precede actual sleep. The existing scheduler already uses interrupt
wait/HLT for idle CPU time. ACPI SCI and fixed power button event dispatch,
PCI configuration-space GAS access, and firmware tables above 4 GiB are not
implemented in this stage. Full hardware validation remains open.

## Tests

Host: acpi_power_manager covers firmware table checksums, S5, register layout,
static battery discovery and unknown fields, and malformed/missing tables.
The ABI contract and module tests cover the new syscall IDs, capabilities,
metadata, icon, catalog, and install folder.

QEMU group: OS_QEMU_STOCK_GROUP=acpi-power. Test clean S5, restart, Settings GUI
navigation, and no-ACPI safe halt using isolated disk snapshots.

```powershell
Set-Location 'D:\DEV\CPP\OS'
$env:OS_QEMU_STOCK_GROUP='acpi-power'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\acpi-power
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

## Verified development build (2026-12-30)

Build: `build/acpi-power/system-c84d0c7a8d91`

* 40/40 host tests passed, including malformed table and static battery
  measurement fixtures and rejection of a fake sleep name in a buffer.
* Five isolated QEMU pc/64 MiB cases passed: text S5, restart using 8042,
  hosted graphical S5, no-ACPI safe halt, and USB XHCI E: sync before S5.
* In each scenario, the memory, task, VMM and interrupt teardown checks
  passed; no live tasks or allocation blocks remained.
* The QEMU firmware advertises RSDP revision 0 and did not expose a battery
  or FADT reset register; actual battery sensors and ACPI reset GAS hardware
  still require real-device validation.
