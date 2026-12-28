# Native Settings and display modes

> The current x86 guest now uses six separate Ring 3 applications and a
> configuration-driven Settings launcher. See [Modular Settings](modular-settings.md).
> The description below documents the earlier combined frontend.

`SETTINGS.APP` has two frontends: the existing text interface for native text
and compact 320×200 graphics, and a Ring 3 GUI client for 640×480 or larger
graphics modes. The latter uses the same GUI.LIB, GDI.LIB, window broker and
shared client-surface protocol as Files and Editor. The system UI rights remain
separate from filesystem and driver rights.

- Display: filter the driver's mode list by aspect ratio, select a resolution,
  and click Apply. Up/Down, Left/Right (ratio), Home/End, PageUp/PageDown
  and Enter provide keyboard navigation.
- Mouse: toggle the existing 1x/2x pointer speed.
- Keyboard: show the currently implemented US layout and keyboard IRQ count.
- System info: managed memory statistics, timer ticks and Task manager.
- Other: desktop accent, speaker test and network adapter status.
- Tasks: task list and existing Worker/CPU/Probe test controls; F1 opens Tasks.

Display modes have native pixel geometry; the aspect filter does not stretch
the desktop. The VGA driver keeps mode indices 0–3 for 800×600, 1024×768,
640×480 and 320×200 where available. Additional modes are bounded by the
adapter's reported maximum dimensions and framebuffer capacity. Actual
geometry is validated when the mode is opened. F6 on the desktop remains a
quick cycle through the original modes, while Settings exposes the full list.

Apply commits the preferred mode, closes Settings and returns to the shell
once all application windows have exited. Existing windows are not forcibly
closed, so pending document edits are not discarded to change resolution.
Preferences remain session-local. The current window system does not yet
recreate live surfaces across a resolution change.

The native GUI uses one 6×10 bitmap glyph set on a 7-pixel advance for both
driver rendering and Ring 3 GDI, including printable ASCII and Ukrainian/
Cyrillic characters. The BIOS text font is unchanged.

The syscall wire ABI is version 19: SystemSnapshot has space for 20 modes and
the native-graphics flag. Existing syscall numbers are unchanged; rebuild
all system applications and the kernel together.
