# APIC / IOAPIC Manager (IA-32)

The existing `OsInterrupts` interface remains unchanged. The x86 HAL discovers
MADT via ACPI, checks CPU APIC/MSR capabilities and validates firmware topology
and IOAPIC hardware ranges before selecting the xAPIC backend. Legacy PIC
remapping is retained as an automatic fallback. The 8259 PIC is masked while
IOAPIC owns interrupt delivery. Each ISA IRQ is mapped to its ACPI GSI,
including polarity and edge/level overrides, then directed to the BSP.

- PIT IRQ0 remains the 100 Hz scheduler source in both modes. Boot validates
  delivery of two actual interrupts before continuing. Failed APIC PIT delivery
  restores the saved APIC configuration before attempting PIC.
- PS/2 keyboard/mouse and existing registered interrupt handlers use the same API.
  LAPIC EOI follows handler completion; unexpected routed lines are masked and
  the APIC spurious vector does not receive EOI.
- Device Manager exposes LAPIC and IOAPIC devices and their MMIO claims; PIC
  is marked offline when APIC delivery is active. Firmware CPU count and BSP
  APIC ID are available for the subsequent SMP work.
- Firmware topology containing unsupported enabled x2APIC or IOAPIC NMI entries
  is rejected rather than partly routing interrupts. The current backend supports
  xAPIC MMIO below 4 GiB, up to 16 I/O APIC controllers, and ISA logical lines
  0–15 (2 reserved). This does not implement PCI ACPI _PRT routing, MSI/MSI-X,
  LAPIC timer, IPIs, AP boot, x2APIC or SMP scheduling. Unsupported hardware with
  no functioning PIC can fail the timer boot probe. NMI handling is not extended.

## Reproduce on Windows

```powershell
Set-Location D:\DEV\CPP\OS
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\build.ps1 -BuildRoot .\build\apic
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\apic -RamMiB 64
# Force a CPU without APIC support in QEMU (BIOS test profile)
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\apic -RamMiB 64 -Pic
# Automated BIOS regressions
$env:OS_QEMU_STOCK_GROUP='apic'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -Test -NoBuild -BuildRoot .\build\apic
Remove-Item Env:OS_QEMU_STOCK_GROUP
```

Serial indicators: `IRQ CONTROLLER APIC/IOAPIC` or `IRQ CONTROLLER PIC8259`,
`IRQ READY PIT Hz=100`, `IRQ EXIT ... unhandled=0`; `APIC READY` reports
firmware-enabled processor topology, not started application processors.

## Validation record (2026-12-30)

Release guest: `build/apic/system-8d83ddc8c767`. Kernel SHA-256:
`3C4299B39E3DB51A1AA3CBAB0386245465327FDB0239FCA6DAFA72CDEAEAE9A6`.
The initial clean host/guest build (`system-4161f5165f7b`) completed, and
all 43 host tests passed again after updating ACPI/interrupt fixtures. The final
GuestOnly build updates the diagnostic application and version marker; kernel
hash is identical. Final `apic` acceptance passed all four profiles (normal,
Pentium II/no HPET, CPU without APIC, no ACPI/no HPET); each confirmed correct
Device API inventory, mouse IRQs, scheduler statistics, no unhandled interrupts
and no allocated blocks at shutdown. `device-manager` acceptance passed both
text and graphical/NIC profiles. `uefi` and `scheduler` passed on the identical
kernel, including 194–196 involuntary switches per scheduler scenario. Logs:
`build/apic/qemu-final.log`, `qemu-devices-final2.log`, `qemu-uefi.log`,
`qemu-scheduler.log`. Physical hardware and deliberate APIC PIT runtime rollback
were not tested; unsupported-topology and missing-CPU/ACPI fallback were tested.
