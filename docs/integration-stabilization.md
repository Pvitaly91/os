# System integration and API stabilization (v33 integration r1)

This is a compatibility-preserving integration release, not a new module or
syscall ABI. Module/driver ABI **33**, syscall ABI **17**, CONIO/TUI **1.0**,
User GDI **2.0**, User GUI **1.0** (kernel GDI/GUI backends **2.0**).
Keep the current ABI for bug fixes that do not change the external contract.

## Frozen contract

* `src/core/syscalls.def` is the single registry of explicit numeric calls and
  minimum capabilities. `Call` and `requiredCapability` are generated from it;
  unassigned numbers return Invalid. Existing numbers, capabilities and result
  semantics are unchanged. New calls must use an unassigned number; changing
  an existing wire layout/meaning requires a reviewed ABI bump.
* `src/core/user_policy.hpp` is the common program/foreground and service
  capability policy. The scheduler is authoritative for foreground and active
  request state; Ring 3 cannot declare its own capabilities. The privileged
  service basic-call allowlist permits only identity, diagnostics, version and
  exit, plus GDI library lookup/load during active Taskbar draw (library
  identity is still checked by the broker).
* Compile-time checks cover wire record sizes; the host test checks offsets,
  exact ABI-17 registry fingerprint (92 entries), all holes, unknown IDs, and
  process/service capabilities on both x64 and Win32. Function-pointer library
  tables stay architecture-local; they are not wire messages.
* Module files and the isolated test-service files are SHA-256 manifest entries.
  Normal C.img contains only the real registry modules. The GuestOnly builder
  requires a current integration-r1 host build, not older host tools.

## Runtime stabilization

The initial service startup deadline is set once, on its first dispatch,
not refreshed on every preemption. The existing active-RPC and stop deadlines
remain 100 PIT ticks (100 Hz). Taskbar, Display Server and Window Manager are
singletons; nested panel calls during another service RPC are rejected.
A fault/timeout reaps the service, releases its synchronous caller and discards
its unconfirmed response. A failed panel RPC logs `PANEL RPC FALLBACK`.

Normal composition remains the v32/v33 direct Shared Memory path. On display
or window-policy service failure the existing verified kernel fallback handles
requests for the remainder of the graphical session. When Shell cannot draw
its taskbar, it exits graphics cleanly and returns to the text desktop; no
extra always-running fallback service. Native managed-window panel fallback
and keyboard access remain. No automatic per-request restart loop.

## Integration tests

`tests/service_fixture.cpp` builds three deliberately failing PE32 modules
with the same valid identities/ABI, outside `guest/`. `mkimages service-failure`
can replace the matching component only on an exclusive copy of the test
seed; the independent verifier compares the replacement hash and all untouched
system components against their expected files. The normal system C.img/ISO
never contains the fixtures.

* `panel-fault`: acquire a private panel surface, paint and stage it, then
  execute UD2 before PanelReply. The broker must not publish it, the caller
  must resume, taskbar backing must be reclaimed, graphics must exit, and
  FILES/EDITOR must work in text mode before clean shutdown.
* `display-timeout`: receive an active composition RPC then spin in Ring 3.
  Timeout terminates the service, releases the caller and uses kernel
  composition. Graphical Files and independent Editor remain usable.
* `wm-fault`: send an invalid reply, verify rejection, then execute UD2.
  Kernel window-policy fallback must preserve Files/Editor and shutdown.
* Run the original 30 QEMU scenarios as well (2/3/8/64/128 MiB, Pentium II
  emulation, full graphics modes, file operations, clean shutdown, missing
  components, isolation, IPC, scheduler and resource lifetime checks).

Build and run (PowerShell):

```powershell
Set-Location D:\DEV\CPP\OS
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File tools/build.ps1 -Test32
.\run.cmd -Test -NoBuild -TestRoot "$env:TEMP"
.\run.cmd -NoBuild
```

## Scope boundary

This is the end of the architecture integration phase, **not** a claim of
production readiness. Retained chrome, projected console frame commands,
indexed/low-RAM paths and text mode are intentional. There is no new manager,
new process, additional always-on memory reservation or framebuffer copy.
Service startup deadline logic is corrected; the failure fixtures specifically
exercise active RPC failure. Physical hardware, SMP, long-duration soak,
performance/FPS and complete application-level bug coverage are separate
validation tasks. Bug-fix work should preserve this frozen contract and extend
the regression suite for each reproduced issue.
