# System directory layout — v33 layout 2

> Layout 3 retains these `C:\OS` categories, but replaces the APPS launcher
> with a writable `C:\DESKTOP` folder and program shortcuts. See
> [Desktop folder and shortcuts](desktop-folder.md) for the current launcher.

The kernel module registry (`src/core/modules.def`) defines each module's stable
ID, execution role, load address and installation folder. The installer, loader,
host validation and text launcher use that same registry. Layout 2 changes file
placement, not the module ABI (33) or syscall ABI (17).

```
C:\OS\
  KERNEL.BIN
  VERSION.TXT
  APPS\
    FILES.APP
    EDITOR.APP
    SETTINGS.APP
    Settings\
      dispcfg.app
      mouse.app
      keyboard.app
      sysinfo.app
      other.app
      taskmgr.app
  Configs\
    settings.cfg
    display.cfg
    mouse.cfg
    keyboard.cfg
    sysinfo.cfg
    other.cfg
    taskmgr.cfg
  SYSTEM\
    SHELL.APP
    TASKBAR.APP
    DESKTOP.APP
    DISPLAY.APP
    WINMGR.APP
  TOOLS\
    WORKER.APP
    CPU.APP
    PROBE.APP
    WINDOW.APP
    FILEINFO.APP
    SYSCALL.APP
    IPC.APP
  DRIVERS\
    VGA.DRV
    PS2.DRV
    SPEAKER.DRV
    RTL8139.DRV
  LIBS\
    CONIO.LIB
    TUI.LIB
    GDI.LIB
    GUI.LIB
```

DESKTOP.APP starts in the APPS catalog and lists only registered launchable
applications actually present there. F4 toggles the separate TOOLS catalog;
Esc returns to APPS. F9 enters the graphical shell. The normal graphical shell
continues to offer Files, Editor and Settings. WINDOW.APP is a diagnostic
window launched using F1 in graphical Files. SYSCALL.APP is available in TOOLS
and by F4 from the graphical shell. SYSTEM components are started by the
system, not from the catalog. A misplaced or unregistered .APP is not listed.

The file manager still shows all five directories and their entries. These
categories are for installation and launch discovery, not a new access-control
mechanism or a general third-party executable loader.

Layout 2 selects builds with marker `OS-MODULES-v33-layout2`. Building produces a
fresh pair of disk images, without modifying previous disk images. An old
layout's C.img is not an interchangeable system disk for this build; no automatic
in-place migration is performed.
