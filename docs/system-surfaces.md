# System surfaces (v33)

Module ABI 33, syscall ABI 17, GDI.LIB ABI 2.
The existing SurfaceAcquire/Submit/Release/Font syscalls are extended with
two reserved selectors: SurfaceDesktop (0xffff0001), SurfacePanel (0xffff0002).
FILES/EDITOR/WINDOW use their existing selectors and private surface objects.

## Ownership and geometry

* SHELL.APP (module Id::Desktop) owns the desktop client rectangle (0,0,width,barY).
  It renders wallpaper, icons and selection state through GDI.LIB to Shared Memory;
  first commit is full, subsequent selection changes can be partial. Flush happens
  before the panel RPC (so the two areas never overwrite one another). Kernel
  validates selector, token, current process, dimensions and local damage, then
  calls the driver's direct-to-framebuffer path. The shell surface is reclaimed
  on normal/fault exit when an application opens or graphics closes.
* TASKBAR.APP owns the compact strip (0,barY,width,height-barY). Draw requests
  specify shell, projected console, or native managed-window layout. Native
  windows provide only stable slot IDs, active slot and bounded titles. The
  service draws the same dark taskbar style as in Shell and projected mode; Window Manager still
  handles focus, minimize/restore and hit testing of native windows. For
  Shell/projected console, the hit-testing RPC remains, but the idle taskbar
  never launches shortcuts. The Desktop control and occupied window slots
  share rendering and hit-test geometry with Window Manager.
* Taskbar can acquire/submit/release and load only GDI.LIB while handling an
  active draw request, never during idle/hit-testing. SurfaceSubmit stages
  the strip; PanelReply must validate the RPC token, surface token, and
  any projected-frame commands as one response before publication.
  Invalid replies cannot flush a staged surface; release after staging is
  rejected. All backing is private Shared Memory and checked by current owner.
* Direct screen presentation reads a supervisor identity-mapped source from
  the allocation, not a user pointer; it masks XRGB high bits and clips by
  trusted bounds. No additional upload/cache copy or raw VRAM mapping.
  The strip can be reused between requests of the same size and is replaced
  when changing modes. Panel failure, exit or shutdown reclaims it.

## Fallbacks and scope

XRGB8888 plus enough managed RAM (same reserve policy as document surfaces)
is required for allocation; at 2–3 MiB, or indexed 320x200 mode, use the
old drawing path. Shell legacy VideoFill/VideoText is constrained to the
desktop area and denied while a desktop lease exists. Normal Taskbar IPC
fallback validates bounded command lists. Managed-window bar fallback uses
the already present kernel renderer. The projected console **frame** (not
the taskbar strip) still uses validated commands, and text console remains
unchanged. The native window decorations and retained background still use
the established Window Manager/Display Server path. On the first native
window after Shell, the supervisor captures the completed desktop rectangle
from the screen (cursor hidden) into the existing background plane. It
excludes the taskbar, retains the capture across native window handoffs,
and invalidates it at the next Shell session or mode change. Exposed
regions restore both wallpaper and icons rather than wallpaper alone.
In direct low-memory mode the initial window leaves the desktop intact;
when background replay is needed, the common desktop scene renderer
re-enumerates the first page of the desktop folder. No new manager or
additional background process.

Desktop storage is released at shell handoff; the reused panel strip adds
width × bar height × 4 rounded to pages of graphics memory while active.
No new shared framebuffer or zero-copy atomic page flip; earlier document
surface single-buffer semantics remain.

## Tests

Host: direct screen upload bounds, stride, mask, offscreen/surrounding
pixels unchanged; protocol surface-only replies, mixed path rejection,
managed/fallback and hit-test checks.
Guest: reject wrong selector, partial first commit, legacy draw while a
desktop lease exists, invalid staged reply and premature release. Verify
desktop commits, shell/projected/managed taskbar commits, clean fallback
on 2–3 MiB, fault/exit reclamation, no extra services and all prior tests.
