# File Search API (stage 14)

Search.app is an independent graphical Ring 3 program installed in `C:\OS\Apps`.
From the Desktop use S or the empty-space context menu; from Files use Search S
or S to search the current folder (or all drives at the drive list). The scope
can be edited: a blank scope walks all mounted volumes. Tab switches filters;
Enter or F5 starts a scan. Search matches names by substring or by `*`/`?`
wildcard. Extensions are separated by semicolons; optional minimum/maximum
sizes use decimal bytes; dates are inclusive modification dates (YYYY-MM-DD).
Empty filters are unrestricted. Size/extension filters match files only.
Results appear progressively. Select a result and press Enter or double-click
to open its location in Files. F2 returns to filters; Esc cancels an active
scan and preserves partial results. Close frees all search resources.

The standard graphical Open/Save dialog hosted by Dialog.app has Search F3.
Choose a result to return to the normal file chooser at its containing folder
with the name selected, or to navigate into a matched folder. The normal
filter, path and overwrite rules still apply. Cancel search returns to the
previous chooser. Legacy fallback dialogs retain their original behavior.

## Program API

Include `apps/file_search_api.hpp`. Create `os::search::Ring3 backend` and
`os::search::FileSearch cursor(backend)`. Use `Filter` and a parsed `Path`
(default empty Path for all drives). Call `cursor.start(path, filter)`;
while `cursor.active()`, call `cursor.step(result)`. `Step::Match` provides
a canonical path, byte size, flags and packed FAT modification time. Consume
results immediately or store them in application-managed memory. `Step::Progress`
means further work remains; `Step::Finished` means no more results. Inspect
`error`, `canceled`, `visited`, `matches` and `skipped` for completion status.
Call `cancel()` to stop immediately between filesystem requests. The cursor
does not own retained results. Destructor releases all scan storage.

Each step makes at most one bounded directory page read or metadata read,
with filesystem revision checks. The cursor uses one reusable page (with a
single-entry fallback) and one heap frame per directory depth. The UI handles
window messages between steps and yields the CPU. No background indexing
service or on-disk index is created. A change on a searched volume invalidates
the scan rather than silently returning an inconsistent listing; retry as
needed. Unreadable entries are counted and skipped. A single synchronous I/O
request cannot be interrupted mid-call. The UI limits retained results to a
1 MiB allocation budget and indicates when refining the query is required;
the streaming API itself has no fixed result count. Case folding supports
ASCII and Cyrillic UTF-8, not full Unicode normalization. Keyboard input uses
the existing OS keyboard layout. Dates reflect stored FAT/exFAT metadata.

`DocSearch` (0x0a13, Documents) starts Search.app from a focused managed Files
window. `SearchReveal` (0x0905, Windows) permits a focused Search.app to open
a validated result in a separate Files window. These are additive calls;
the actual traversal is reusable user-mode code using FileList, FileDetails,
FileWatch, and heap APIs. The legacy GUI file-dialog interface is extended
with an opt-in mode flag; existing modules need not use it.

## Verification (2026-12-29)

Build `build/clipboard-stage14/system-85971ee3213b`: 32/32 host tests passed.
The QEMU 64 MiB, 800x600 test with populated FAT32 and exFAT volumes found
HELLO.TXT while examining 67 entries across all volumes versus 61 in C:\ only.
Desktop and Files launch, opening location, Open/Save dialog selection, clean
shutdown, and task/window/address-space reclamation passed. The full scenario
created and released 20 tasks, with peak managed RAM of 5840 KiB for the entire
scenario (not just the search process). The previous File Properties, context
menu copy/move, Drag & Drop, and modal file-dialog/reboot scenarios also passed.
Host test logs: `build/clipboard-stage14/host3.log`; QEMU logs and screenshots:
`build/clipboard-stage14/accept-final` and `build/clipboard-stage14/accept-regression`.
This is scenario-based acceptance, not a large-directory throughput benchmark
or exhaustive stress test; transient test disk copies were removed afterwards.
