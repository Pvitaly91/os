# Clipboard library - stage 2

`C:\OS\Libs\clipbrd.lib` is the standard relocatable Ring 3 client library
for the session-wide Clipboard Manager (`C:\OS\System\clipbrd.app`). The
8.3 module filename is `CLIPBRD.LIB`; it is not a separately launched Copy,
Cut or Paste application. It is loaded on demand, with shared read-only
code and process-private writable state. Applications in text and graphical
mode use the same interface. No graphical shell dependency is required.

## Base API (library ABI 1 prefix, syscall ABI 26)

The current library exports ABI 2; see [final integration](clipboard-final.md) for its additional methods and history policy. The table below remains the compatible ABI 1 prefix.

Include `apps/user_libraries.hpp` and use `os::user::openClipboard` to
initialize `os::clipboard::Api`. The API table and snapshot structures are
defined in `src/core/clipboard_api.hpp`. The caller must have the IPC and
Shared capabilities; the library does not grant new privileges.

| Method | Purpose |
| --- | --- |
| `query(out)` | Get service PID, generation, format, intent, size and item count |
| `setText(text, bytes, expected, out)` | Copy nonempty UTF-8 text into the clipboard |
| `setPaths(paths, count, intent, expected, out)` | Store canonical absolute file/directory paths for Copy or Cut |
| `readText(expected, buffer, capacity, out)` | Read a specific text snapshot and append NUL |
| `readPaths(expected, buffer, capacity, out)` | Read a specific packed list of NUL-terminated paths |
| `clear(expected, out)` | Remove clipboard contents |
| `waitChange(expected, ticks, out)` | Wait for a different generation or a service restart |

All methods return standard `os::user` status codes or the clipboard-specific
`Stale` / `BufferTooSmall` values. The application owns its buffers; the
library never returns pointers to service memory. `query` and `waitChange`
require a non-null output snapshot. Other `out` parameters may be null.
For Set/Clear, null `expected` means unconditional replacement; otherwise
the complete snapshot identifies the expected service and generation.
Read always requires a snapshot of the requested format. `Snapshot` contains
the service PID and `Info`; a restarted service cannot alias an old generation.
For a valid service reply, `out` contains the current snapshot even if the
operation failed. For local/transport errors, do not assume `out` was updated.
An insufficient caller buffer is rejected without writing to it.

`setText` takes a byte count excluding the terminator; embedded NUL and invalid
UTF-8 are rejected by the service. `readText` requires `info.bytes + 1` bytes.
`setPaths` accepts an array of strings and canonicalizes each absolute path
via the common filesystem path API. Drive roots and invalid paths are rejected.
`readPaths` needs exactly `info.bytes` bytes or more; iterate `info.items`
NUL-terminated UTF-8 strings, with no extra sentinel. Copy/Cut file intent
does not itself perform a disk operation. MaxBytes (1 MiB) and MaxItems
(4096 paths) are the existing stage 1 resource limits, not file size limits.

Example (Ring 3 C++):

```cpp
#include "apps/user_libraries.hpp"

bool copyText(const char* text, uint32_t bytes) {
    os::clipboard::Api clipboard{};
    if (os::user::openClipboard(clipboard) != os::user::Ok) return false;
    return clipboard.setText(text, bytes, nullptr, nullptr) == os::user::Ok;
}

bool pasteText(char* output, uint32_t capacity) {
    os::clipboard::Api clipboard{};
    os::clipboard::Snapshot snapshot{};
    if (os::user::openClipboard(clipboard) != os::user::Ok ||
        clipboard.query(&snapshot) != os::user::Ok ||
        snapshot.info.format != os::clipboard::Utf8) return false;
    return clipboard.readText(&snapshot, output, capacity, nullptr) == os::user::Ok;
}
```

If `Stale`, query again and reconsider the operation rather than silently
overwriting the newer clipboard. If a Set/Clear transport times out, the
operation may already have been applied; query before retrying. Clipboard
contents stay in service-owned RAM after the source process exits, until a
new mutation, explicit clear, service termination or system reboot.

## IPC and notifications

The library uses the existing lazy ClipboardConnect syscall, and the new
general-purpose `IpcCall` (0x0505) and `IpcReply` (0x0506) system calls.
The kernel reserves a separate response slot for an outstanding call per
endpoint, with sender PID, type and token matching. Normal FIFO capacity
and ordering are preserved; unmatched and late replies cannot enter the
FIFO via IpcReply. It does not make the request queue unbounded: callers can
receive QueueFull, Busy, NoPeer, Timeout, or resource errors. No application
messages are drained by the library. It only closes a temporary anonymous
endpoint that it opened itself, and cleans up its temporary shared-memory
transfer objects on every return path.

`waitChange` performs a bounded synchronous subscription, not a polling loop.
The service sleeps on IPC or the nearest subscription deadline. A timeout
of zero performs an immediate query; valid nonzero values are 1..6000 ticks
(at the current 100 Hz system timer, up to 60 seconds). As with other
synchronous calls, GUI event loops should avoid long waits; use a separate
worker process or bounded wait integrated into their event processing.
An unchanged snapshot yields Timeout. If the service has restarted before
the call, a different PID is treated as a change. A service that disappears
while an RPC is pending may yield a transport error; reconnect/query to
resynchronize. The library itself does not dispatch GUI events.

## Testing

`SYSCALL.APP`, key B, exercises the public API in both text and graphical
mode. This diagnostic intentionally replaces and clears clipboard data.
The test covers repeated library open, private state, a full ordinary FIFO,
UTF-8 and canonical path data, small buffers, stale reads/clears, expiration,
late-response rejection, independent concurrent clients and a 128 KiB
transfer. Run the `clipboard-library` stock QEMU group to reproduce it.

The legacy stage 1 protocol and C/V diagnostics remain available for
regression tests. See [Clipboard Manager](clipboard-manager.md).

### Verification - 2026-12-28

- Clean final build: `build/clipboard-stage2/system-4a8967a76a5e`.
  CTest: 27/27 x64 and 27/27 Win32 passed (54 total). All 57 shipped
  artifact hashes match the manifest. `CLIPBRD.LIB` is 16 KiB (12 KiB
  read-only image and 4 KiB private writable pages per mapping).
- QEMU: 11 selected stock groups, 18 guest scenarios, passed with 2,
  3, 8 and 64 MiB RAM. Groups: clipboard-library, clipboard, ipc,
  syscalls, low-ram, applications, memory, desktop, ring3, scheduler,
  task-manager. The library scenario used an 8 MiB VM and verified two
  128 KiB transfers and two concurrent-client notifications, one in each
  display mode. Shutdown reported zero live tasks, IPC endpoints/queued
  messages, shared objects/mappings/pages, synchronization objects, library
  images/mappings, address spaces and managed memory blocks. Peak managed
  whole-system RAM in that scenario: 2396 KiB (not library-only usage).
- Previous Stage 7 and Stage 1 artifact manifests remain unchanged; the
  Stage 7 desktop group passed against the new test harness. Logs and
  separate QEMU disk fixtures are in `build/clipboard-stage2`.
- This is a selected regression run, not a full Stage 7 soak or an
  injected clipboard-service fault/restart stress test.

## Scope of this stage

This is the common application API and transport only. Editor/Files
selection and Ctrl+C/X/V, contextual menus, asynchronous file operation
jobs and a copy/move progress UI are subsequent stages, not implemented
as part of the library. There is no clipboard history or persistence.
