# Applications popup and vertical scrolling API

## Application launcher
The taskbar Start action first asks the task runtime to close an existing
Applications process. It posts a sticky window-close event (also to any
owned modal dialog) instead of starting another desktop broker. Repeated
clicks during a pending launch are consumed. The launcher is a border-only
popup anchored above the taskbar; standard application windows keep their
decorations. Escape or a click outside the tile view also dismisses it.

## Graphic input and shared scrollbar
`core/devices.h` adds `K_SCROLL_UP` and `K_SCROLL_DOWN` after the existing
keys. PS/2 initialization attempts standard IntelliMouse negotiation;
ordinary three-byte mice retain their original packet format. One event
is emitted per detent. Both the document event API and Ring 3 window
`WinKey` events use these keys. Input is delivered to the focused window
under the pointer, without activating another window.

Include `apps/scroll_api.hpp` to reuse `os::app::ScrollBar`. Keep one
instance per scrollable control. Pass a track rectangle, total logical
rows, visible rows, and mutable viewport offset to `input()`. It handles
wheel steps, track clicks and dragging the thumb. If it consumes input,
redraw with the new offset; `draw()` uses the same bounds. No window surface
allocation or ABI layout change is required. Applications, Files and
the editable graphical Editor use this control. Other GUI clients can
opt in rather than translating their entire window or its chrome.

## Portable registration
The external executable launch route validates and creates the process,
then registers its canonical path in `C:\OS\Configs\apps.cfg` under the
filesystem guard. Existing entries are not duplicated. System paths and
the recycle bin are excluded. An unsuccessful registry write is logged
but does not prevent an otherwise successful program launch. Registration
does not overwrite existing file associations; use Manage apps for defaults.

## Regression checks
The host launcher-grid test covers scroll limits, wheel steps, track
clicks, dragging, and overflow-safe scaling. Graphics tests cover
three-byte and negotiated wheel packets. The launcher-grid QEMU scenario
covers ten Start open-close cycles, wheel input, and automatic registration
of a copied portable application.
