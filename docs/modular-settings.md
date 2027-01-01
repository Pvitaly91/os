# Modular Settings (Ring 3)

`settings.app` is now the section launcher, not the process that implements
all settings pages. Each provider owns an independent process and address
space. When launched from Settings, the active provider renders into the
retained Settings window with the same sidebar, geometry, title and taskbar
entry. Selecting another section exits the old provider and starts the new
one in that window. A direct launch gets a separate window and taskbar entry.

```
C:\OS\Apps\
  settings.app
  Settings\
    dispcfg.app
    mouse.app
    keyboard.app
    sysinfo.app
    other.app
    taskmgr.app
C:\OS\Configs\
  settings.cfg
  display.cfg
  mouse.cfg
  keyboard.cfg
  sysinfo.cfg
  other.cfg
  taskmgr.cfg
```

Display controls the preferred video mode; Mouse controls pointer speed;
Keyboard displays the current layout and interrupt statistics; System info
shows memory and system statistics; Other controls accent, theme and startup mode
and provides device diagnostics; Task manager owns the live task list and
termination controls. The text desktop uses the same catalogue and providers
with text interfaces instead of windows.

## Desktop themes

Open **Settings → Other** and click a theme name. The number keys also
work in text mode.

| Control | Key | Effect |
| --- | --- | --- |
| Current theme | 6 | Switch between Dusk and Aurora in this session, including open windows. |
| Startup theme | 7 | Save a theme for the next boot while keeping the current appearance. |
| Startup mode | 5 | Choose Graphical desktop for a graphical boot, or Text desktop for the console. |

The original Dusk theme is the default. Aurora draws a twilight lake,
light window surfaces, teal highlights and a dark taskbar. The screenshot
below shows Aurora running with Dusk saved for the next boot.

![Independent theme choices in Settings](images/aurora-other.png)

![Aurora desktop with Settings, Files and the launcher](images/aurora-desktop.png)

Only the startup theme is persisted. The optional `StartupTheme` entry
in `C:\OS\Configs\other.cfg` accepts `0` for Dusk or `1` for Aurora.
Older Version=1 files without this key load Dusk. The graphical appearance
is independent of the startup mode.

To repeat the three-boot QEMU check in a PowerShell session with a
prepared build, run the following from the repository root.

```powershell
$env:OS_QEMU_STOCK_GROUP = 'themes'
try {
    .\tools\vm.ps1 -NoBuild -Test -BuildRoot .\build\formats -Ahci -Cores 4 -RamMiB 64
} finally {
    Remove-Item Env:OS_QEMU_STOCK_GROUP
}
```

## Catalogue

The Version=2 `settings.cfg` contains only the section registry.
Append independently ordered sections, for example:

```ini
[Section.Tasks]
Name=Tasks
Program=C:\OS\Apps\Settings\taskmgr.app
Enabled=1
Order=60
```

`Section.Tasks` is a stable key; `Name` is the displayed name. `Enabled=0`
hides the entry, and `Order` controls sorting (equal values retain file
order). Parsing supports up to 16 sections and at most 3071 bytes of
catalogue text. An invalid catalogue is reported without launching any
partially parsed entries. Legacy preference-only files receive the default
catalogue. Source defaults are in `configs/settings.cfg` and the system
loads the installed catalogue once at boot; edits take effect on reboot.

The kernel still owns the trusted executable registry (`src/core/modules.def`).
The catalogue references executable paths, not fixed programme IDs inside
the launcher. Newly registered providers can be added without changing the
launcher source; the kernel/module registry and installation image must be
built for a new provider. A config entry alone does not grant an arbitrary
executable settings privileges. The system folder remains protected against
ordinary in-guest file edits; modify the source template for new builds.

## Invocation and authority

An application using the Ring 3 API can open a named, enabled section:

```cpp
#include "apps/settings_api.hpp"
auto result = os::app::settings::SettingsOpen("Tasks");
```

`SettingsCatalog` retrieves the cached catalogue and `SettingsLaunch`
passes the provider path to the validated kernel launcher. A focused native
GUI client can use this API to create a standalone window; in native
text mode the Settings and Files foreground launchers wait for the new
process to return. The provider files can also be opened directly from Files.
Within Settings, System info's F1 and Task manager button switch to the
embedded Tasks page instead. `SettingsEmbed`, `SettingsHosted` and
`SettingsSelect` implement the hosting protocol: the kernel verifies the
launcher and registered provider, preserves the window identity, delegates
render/input only while that child runs, and revokes access at exit. The
previous surface is retained across the process transition; the active
provider has its own shared-memory lease. No additional taskbar slot is used.

The preference broker accepts writes only to the provider's own fields:
Display -> video mode, Mouse -> pointer speed, Other -> accent, theme and startup.
Saving preferences writes only the changed provider file; it does not rewrite
the section catalogue or other configs. `display.cfg` stores Width, Height,
Format; `mouse.cfg` stores MouseSpeed; `other.cfg` stores Accent,
StartGraphics and StartupTheme. `keyboard.cfg` specifies Layout=US (only supported layout for
now); `sysinfo.cfg` specifies MemoryUnit=MiB (fixed for now); `taskmgr.cfg`
specifies the validated RefreshMs interval (250–5000 ms, multiples of 10).
All six files are loaded once during boot. The earlier Version=1 combined
format remains supported for legacy disks; there is no automatic migration
of old disk images. New builds use the split format.
The aggregator does not receive device/task-control rights;
Task Manager owns the process-monitor and termination permissions. The
existing kernel protects system processes from termination.

The non-Ring-3 host/legacy platform still has a combined Settings fallback;
the x86 guest always builds the separate providers. Display mode changes
retain the existing behaviour of applying after the managed windows close.

## Verification

Build using `tools/build.ps1`. Run the dedicated guest integration suite:

```powershell
$env:OS_QEMU_SETTINGS_MODULAR = '1'
.\run.cmd -Test -NoBuild -TestRoot "$env:TEMP"
Remove-Item Env:OS_QEMU_SETTINGS_MODULAR
```

The suite exercises native text and graphical launch, six separate provider
processes displayed in one graphical host window, sidebar navigation,
direct file launch into a separate window, System info -> Task manager,
preference isolation, catalogue persistence and clean resource teardown.
