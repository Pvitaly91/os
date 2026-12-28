# Task table and taskbar application icons (syscall ABI 21)

- Settings uses one set of column rectangles for the task header and data,
  and a shared row height for rendering and page navigation.
- FILES, EDITOR and SETTINGS use their desktop application art. The six
  Settings providers also have original 44-unit art: monitor, mouse,
  keyboard, information, amber controls and task chart. All sizes are
  rasterized directly from the shared geometry. Other registered applications
  use a common generic application-window symbol.
- Files resolves the registered installation path (including Settings
  provider paths and shortcut targets) to the module's icon. The Settings
  sidebar resolves its configured Program path to that same visual identity,
  independently of the configured display name and order. An unknown path
  retains the generic icon; there is no separate executable icon-resource
  format yet. Hosted Settings keeps the Settings taskbar icon, while directly
  opened providers use their own icon.
- The Window Manager supplies stable owner PIDs. The privileged panel broker
  resolves them to module IDs from the task table; titles remain UTF-8 labels
  and never decide which icon is used.
- TASKBAR.APP draws the application icon on its Ring 3 shared panel surface.
  Narrow task buttons retain the icon and suppress the caption; focus,
  minimization and slot hit testing are unchanged.
- PanelRequest now carries 16 fixed 36-byte PanelEntry records (module ID
  and 32-byte title). Titles were already capped at 32 bytes in the window
  registry. System call numbers and capability masks are unchanged.
- The emergency, non-surface kernel taskbar keeps its text-only rendering
  to preserve the resident kernel's fixed 128 KiB memory budget. The
  graphical task manager itself always uses application icons.

Tests: native column geometry and icon bounds at minimum/wide widths;
QEMU pixel checks for three program types and 16 open windows, plus visual
checks of Settings Tasks and the generic WINDOW.APP icon.
The modular Settings scenario additionally checks all six sidebar and file
icons, and the directly opened Display taskbar icon. Host tests check
distinct raster signatures at 10, 16, 22, 28 and 44px.
