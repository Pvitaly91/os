# Persistent Settings

New builds separate the section catalogue (`settings.cfg`, Version=2) from
six per-provider configuration files in `C:\OS\Configs`. See
[Modular Settings](modular-settings.md) for the current file format,
provider-specific write rules and legacy compatibility. The remainder of
this document describes the original combined preference format.

Settings saves user preferences on the writable system volume in
C:\OS\CONFIGS\SETTINGS.CFG. The configuration is loaded after the drivers are
available and before DESKTOP.APP or SHELL.APP is started.

- Display: selected resolution and pixel format; aspect ratio is a filter
  in the resolution list, derived from each resolution, not a separate
  stretching setting. F6 on the desktop also persists a mode change.
- Mouse: 1x or 2x pointer speed.
- Other: Mint/Blue/Amber accent, text or graphical startup. Choose
  Settings > Other > Startup or press 5 in Settings. New builds use the captured release template in configs/SETTINGS.CFG.
- The PC speaker tone is a transient diagnostic action, not a preference.
  No additional keyboard layouts are currently installed.

An example of the versioned configuration:

```ini
Version=1
Accent=1
MouseSpeed=2
StartGraphics=1
Width=1024
Height=768
Format=1
```

Format 1 is XRGB8888 and format 2 is RGB332. Resolution is stored as a tuple
rather than its index, so reordering the driver mode list does not change
the selected resolution. Invalid/truncated files load safe defaults;
unavailable modes fall back to the first advertised mode. Without graphics,
the supervisor returns to the text desktop. Settings uses the kernel's
validated SystemUpdate call (ABI 23); writes are performed using the
filesystem's replacement operation, then synchronized to C:. Identical
preferences do not cause repeated writes, and a write failure is indicated
in Settings and retried at shutdown. A fresh disk starts with the captured release defaults. The safe built-in fallback remains text startup.

System info, text Settings and both Task Manager frontends display memory
in MiB (1 MiB = 1024 KiB), rounded to two decimal places. The kernel
continues using KiB counters internally. Process RAM is mapped resident
memory as defined in the task manager documentation.

Verification: 22/22 x64 and 22/22 Win32 host tests. QEMU persisted four
changes in text mode on a real test disk, automatically booted the next
session at 1024x768x32, updated all preferences in graphical mode, and
booted a third time in text mode with 640x480x32 retained. The independent
FAT32 verifier checked the on-disk values; unchanged preferences did not
rewrite the configuration. All three sessions shut down cleanly.

Full regression: build/system-beac7bcc2e88, QEMU acceptance exit code 0, 44 successful task/VM lifecycle scenarios (including the three settings persistence boots). Host tests: 44/44 across x64 and Win32. Logs: build/settings-persistence-build.log and build/settings-persistence-full-qemu.log.

## Configuration directory and build defaults

The build copies the versioned configs/SETTINGS.CFG into guest/SETTINGS.CFG and seeds C:\OS\CONFIGS\SETTINGS.CFG when creating a production disk. The captured values from the previous working disk are Mint, pointer speed 1x, graphical startup, 1600x900 XRGB8888. The template is included in the build artifact hashes. Subsequent Settings changes affect only the current disk, not the source template. The kernel loads the settings file once during session initialization, keeps preferences in RAM and writes on changes. Other config types can use independent named files in CONFIGS with their own validated boot-time readers; there is currently only SETTINGS.CFG. For compatibility, the old C:\OS\SETTINGS.CFG is read if the new path is missing. On the next change the new directory/file are created. The legacy file is left intact. The QEMU regression fixture deliberately uses a text/800x600 starting profile so its keyboard and graphics scenarios remain reproducible; a separate production-profile test verifies the captured values.

Release build system-0f252b82c589: 44/44 host tests and complete QEMU acceptance PASS (45 task/VM lifecycle scenarios, including actual 1600x900 graphical release defaults). Logs: build/config-defaults-build.log, build/config-defaults-qemu.log.
