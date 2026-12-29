# Clipboard Manager — stage 1

## Scope

`C:\OS\System\clipbrd.app` is a protected, single-instance Ring 3 service.
It starts on the first ClipboardConnect call, waits on IPC when idle, and
does not depend on the graphical shell, Files, or Editor. Closing the
copying application, changing desktop mode, or closing a transfer handle
does not discard clipboard contents. A system reboot or service fault
does discard them. Nothing is persisted to disk.

The executable name uses the current 8.3 module registry convention.
Copy, Cut, and Paste are commands, not separate executables.

## Interface (syscall ABI 25, clipboard protocol 1)

The only new kernel operation is `ClipboardConnect` (0x1200, Ipc
capability). It returns the service PID or a standard syscall error.
Clients wait for the reserved, case-sensitive IPC name `os.clipboard`
to resolve to that PID. Only CLIPBRD.APP can register that name.
Files, Editor, desktop applications, portable GUI applications and the
existing IPC diagnostic can use IPC and Shared Memory. Privileged
display/window-manager services and unrelated minimal diagnostic apps
retain their existing capability restrictions.

| Operation | Purpose |
| --- | --- |
| Query | Return the current generation, format, intent, byte count and item count |
| Set | Copy and validate client-provided data into service-owned RAM |
| Get | Copy the specified generation into a client-owned output buffer |
| Clear | Discard stored data conditionally or unconditionally |

Request and reply layouts are in `src/core/clipboard_protocol.hpp`.
Each request has a caller-chosen IPC token; a client validates both
reply sender PID and token. Set requires SharedRead; Get requires
SharedReadWrite. The service checks that the shared object belongs to
the authenticated sender, checks its size, maps it only for the duration
of that request and releases the mapping before replying.

Formats:

- UTF-8 text: nonempty, no terminating NUL in the payload, no embedded
  NUL; item count zero, Copy intent (Cut text also stores its text).
- Paths: a list of canonical absolute, NUL-terminated UTF-8 paths,
  no extra terminator, explicit item count, Copy or Cut intent. This
  stage records only intent and paths; it never reads, moves or deletes
  user files.

Initially memory is allocated only for nonempty data. The service accepts
up to 1 MiB and up to 4096 paths per clipboard payload. These are resource limits,
not maximum source-file sizes: when copying files the clipboard holds
paths, not file contents. Replacement allocates and validates a new
snapshot first, so failure preserves the previous one. Generation zero
means unconditional Set/Clear; Get requires an exact nonzero generation.
An obsolete generation returns Stale. The service PID disambiguates
generations after a service restart.

All operations are serialized by the service's event loop. IPC requests
may be rejected when a mailbox is full. A full or vanished reply
mailbox cannot stop other clients; a client should use a bounded timeout
and query again if the result of a mutation is uncertain. Production
client-library handling of IPC multiplexing and notifications belongs
to stage 2.
Clients must keep input transfer bytes stable until the Set reply and
must not consume Get output before receiving a successful reply.

## Tests

- Host: `clipboard_transactions` tests UTF-8, file-list validation,
  independent snapshots, stale generations, failed allocation,
  conditional clear, ownership cleanup and singleton policy.
- Guest: the `clipboard` stock QEMU group starts the service in text mode,
  writes data then exits its writer (leaving the transfer for process
  cleanup), verifies the copy from graphics mode, and repeats in the
  opposite direction. It tests malformed data, missing shared grant,
  cut path metadata, stale Get/Clear, too-small output and 128 KiB data.
- Manual diagnostic: enter text desktop (Esc from graphics), F4 for
  tools, select SYSCALL.APP. C writes and exits; V in a new instance
  verifies and clears. F4 from GUI shell opens the same diagnostic.

## Next stages

Stage 2 is described in [Clipboard.lib](clipboard-library.md): reusable Ring 3
client API, format queries, change notifications and IPC routing.
GUI integration: common edit commands
and context menus, keyboard shortcuts, selection and text editing.
File Operations service: queued asynchronous Copy/Move, per-disk
scheduling, cancellation, progress, conflict handling and safe deletion
only after a verified destination commit. Existing Files/Editor
behavior is intentionally unchanged in stage 1.

## Verification — 2026-12-28

- Clean host build `build/clipboard-stage1/system-36703071e249`:
  27/27 x64 and 27/27 Win32 CTest cases passed.
- Final guest image `build/clipboard-stage1/system-7cade1f7d97e`:
  rebuilt with the 128 KiB diagnostic using the verified host tools.
  CLIPBRD.APP is 12 KiB; kernel.bin remains 188416 bytes.
- QEMU stock groups passed: clipboard, ipc, syscalls, low-ram,
  applications, memory, desktop (11 guest scenarios in total,
  machines with 2, 3, 8 and 64 MiB RAM).
- Clipboard scenario (8 MiB VM): service started once, three writers
  exited, two readers verified independent copies across text/GUI mode
  transitions, two 128 KiB transfers passed; clean shutdown with data
  retained. At shutdown: zero live tasks, IPC endpoints, SHM objects,
  mappings, VMM directories and allocated memory blocks. Whole-system
  peak managed RAM was 2392 KiB (not a clipboard-only measurement).
- Both the new artifact manifest and the immutable Stage 7 baseline
  manifest were verified against their files after the registry change.
  The old baseline also passed the desktop QEMU group using the
  updated launcher and image verifier.
  Logs are retained under `build/clipboard-stage1`.
- Full Stage 7 regression/soak rerun, simultaneous multi-client stress,
  clipboard service fault-injection and Copy/Cut/Paste UI integration
  are not claimed as completed in this stage.
