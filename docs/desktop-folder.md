# Desktop folder and program shortcuts (layout 3)

Both text DESKTOP.APP and graphical SHELL.APP enumerate the same writable
`C:\DESKTOP` directory. The system modules remain in `C:\OS\SYSTEM` and installed
user applications remain in `C:\OS\APPS`. The new disk image creates three ordinary
shortcut files in the desktop directory. Neither shell regenerates them at boot.

| Shortcut | Target |
| --- | --- |
| FILES.LNK | C:\OS\APPS\FILES.APP |
| EDITOR.LNK | C:\OS\APPS\EDITOR.APP |
| SETTINGS.LNK | C:\OS\APPS\SETTINGS.APP |

The OS-native `.LNK` file format is UTF-8/ASCII, with two LF-terminated lines:

```text
OSLINK1
C:\OS\APPS\FILES.APP
```

Only a registered user-application target is accepted; system modules, tools,
arbitrary executable paths, nested shortcuts, malformed records and missing
targets cannot launch through this mechanism. The kernel validates a desktop
open (`SystemOpen`, syscall ABI 18) against the actual selected direct child
and resolves its link, then returns the foreground action. Existing ABI 17
call numbers and wire layouts are unchanged. The shell has file-read access,
not arbitrary filesystem write access. Files.APP performs file operations.

## Use

In retained graphical modes (640x480 or larger, with enough memory), exposed
desktop items remain clickable while another application is open. The window
manager routes only unclaimed desktop clicks to the launcher. A new Files or
Editor process receives its own session, stack and address space; Settings uses
the same window manager with a private 80x25 text-cell buffer. Its window can be
dragged, resized, minimized and restored just like a native graphical window.
The taskbar lists actual open windows. Closing the first app does not terminate
the remaining apps. At most four retained windows can be open at once. The
320x200 and insufficient-memory paths retain the existing single-window fallback.
No user-mode API or module ABI changes are required.

Verification (build `system-e4337f768ccb`): 22/22 x64 and 22/22 Win32
host checks; full QEMU acceptance PASS, including 34 clean-shutdown scenarios
and the four boot/interrupt fault cases. The `desktop-multi` scenario checks
three simultaneous taskbar slots, survival of Files and Editor after closing
Settings, and 15,840 sampled console pixels after movement and restoration.
The flat kernel remains 128 KiB; the kernel build uses size-oriented LTCG
without modifying the boot or resident driver layout.

- Desktop: Enter or double-click to open an item; a single click selects it.
  F5 refresh; F7 open the desktop
  directory in Files.APP. Text F4 still opens developer tools. F9 switches modes.
- Files.APP: select a file, F5, press D (or click Desktop in Locations), then F6.
- In graphical Files.APP, one left click selects an item; a double click
  opens a drive, directory, file or shortcut using the same action as Enter
  or Open. The second click must be on the same item within 500 ms and
  5 pixels of the original position, with a release in between.
- To create a shortcut: select a registered APP in `C:\OS\APPS`, press L
  (or use the graphical Link+ toolbar button), edit the shortcut name and
  confirm. It is created in `C:\DESKTOP` without overwriting any existing file.
- F7 creates an ordinary directory at the current location. Delete removes a
  selected item after confirmation; directories must be empty. The desktop
  root and system paths are protected from ordinary file-manager removal.
- A shortcut can also be opened from Files.APP. The Files shortcut inside
  Files returns to the drive list; Editor and Settings launch through the
  existing program mechanisms. Ordinary files open in Editor, folders in Files.
- Files.APP and EDITOR.APP use their native GUI in supported graphical modes
  (640x480 or larger), whether launched from a desktop shortcut, a desktop
  file, or Files.APP. In text mode they use CONIO/TUI; the 320x200 mode uses
  the projected text fallback. Settings currently has no native GUI.
- Graphical icons are automatically arranged and keyboard-paged. The taskbar
  lists open windows only (including minimized windows), not shortcuts; it
  has a separate Desktop control. Opening or moving a retained window
  preserves the rendered desktop pixels underneath. Mouse drag-and-drop, icon positioning,
  context menus, Recycle Bin, Windows LNK interoperability and generic
  third-party executable loading are not part of this change.

The image-layout marker is `OS-MODULES-v33-layout3`. New images are prepared
without changing old disks; no automatic user-data migration is performed.
