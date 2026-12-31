# Stage 19 — Concurrent File Mutation & Publication Manager

## Kernel design

* `Mutation` is a kernel-only, borrowed plan for create (including file
  bytes), mkdir, rename, and unlink. `PreparedMutation` carries only a WAL3
  token, trusted owner, logical drive and mount generation. Neither the
  caller's data/paths nor a live FatFs handle are retained across phases.
* `FatVolume::beginPrivate/endPrivate` are shared by append and compound
  mutation preparation. Each plan uses a temporary FatFs view with invalidated
  sector windows; every step observes preceding writes through WAL3. Restore
  the primary context and deselect the overlay before leaving the domain.
  On any failed step, discard the complete unpublished plan.
* `Files::prepareMutation/finishMutation` admit ordinary user create
  (up to CopyBuffer), directory creation and deletion as independent stages.
  Syscalls release the physical reservation between them and retry contention;
  commit and revision notification run under the existing outer revision
  guard. Cancellation is checked before and after acquiring that guard.
  The task runtime keeps its supervisor stack alive until storageCall(false).
  Unmount is rejected with live banks; never commit on a different mount.
* Single-operation FileOps rename/delete, recursive directory cleanup and
  Undo/Redo replay share the same batch engine, retaining the existing trusted
  service's expected type/size and global filesystem revision guard.
  A busy transfer quantum returns to the service loop instead of sleeping
  through up to 128 retries inside one operation. A one-tick backoff gives
  the current owner a publication turn, while IPC, other jobs and cancellation
  stay responsive. Persistent contention is bounded; pause resets its timer.
* Document save and FileOps final publication on WAL3 combine old-to-backup,
  scratch-to-target, unlink of backup and removal of the document record
  into one redo record. A durable document journal still protects incomplete
  staging. Larger exclusive creates on WAL3 use staged creation rather than
  publishing a partial file. Before the WAL3 header is durable the entire
  plan is invisible; after it is durable redo completes the entire plan.
* Recycle/restore/purge use optional intent flags on the existing service-only
  FileMutationRequest (same layout). WAL3 trash creates slot + ORIGIN.TXT +
  renames payload atomically; restore renames payload + removes metadata +
  removes slot; final purge removes payload and both related entries together.
  The store's initial creation remains a separate operation. Directory purge
  is still child-by-child; only its final root/metadata cleanup is atomic.
  FileOps reserves a free slot name without creating it first. Older callers
  with ordinary Directory-only flags remain valid.
  With an unrelated live document journal, validate the not-yet-created slot
  rather than requiring the payload and origin's parent to already exist.

## Integrity and scope

* Physical disk access is still serialized by the existing storage domain.
  Separate transactions can overlap between preparation and publication;
  sector conflicts are retried, not merged. WAL3 still has bounded banks
  and sector capacity; no transaction handle crosses the Ring 3 ABI.
* FileOps keeps its guard within a single syscall; its entire multi-file
  action, cross-volume move, undo history or recursive tree removal is not
  one atomic transaction. Cross-volume move removes the source only after
  destination publication. A crash may leave both copies, never intentionally
  erase the source first.
* Legacy FAT/exFAT volumes without WAL3 retain ordered metadata operations
  and durable document journals. If a private plan exceeds WAL3 capacity and
  no other bank survives, the existing safe implicit/journal path may be
  used. Do not assert atomicity across all steps of this fallback. In
  particular the legacy direct FileCopy no-overwrite path is unchanged.
* On an uncertain commit, return recovery/I/O rather than retry or silently
  roll back; replay the on-disk journal on mount. Hardware writeback and
  independent controller submission queues are separate later stages.

## Tests

The FAT32/exFAT WAL3 host test prepares independent renames while committed
paths remain visible, tests conflicting claims, owner mismatch, unmount
refusal, abort, failed second-step rollback, atomic rename/remove/create,
large creation, versioned replacement and trash/restore/purge, including
trash with a separate document save journal still active.

`mutation_publication_crash_recovery` runs abrupt process exits on disposable
images for both filesystem types: before commit, after staging sync, after
durable header, after replay sync and after header clear. Reopen must show the
complete old or new state; a subsequent file creation verifies continued
operation. The existing WAL1/2/3 and document/FileOps recovery tests remain.

Final host and guest build: `build/mutation-publication/system-51e6de97a878`.
All **56/56 CTest** cases passed; the kernel, Ring 3 system/user modules,
BIOS ISO, UEFI loader, FAT32 image, GPT and separate ESP verified.
Kernel SHA-256: `5FA74FCB6669A505DC0556352F311868A16DC0578879316355094679F171AF83`.

The `tests/wal-qemu.ps1 -MutationPublication` option runs real Ring 3
Recycle and Undo/Redo service fixtures in addition to the existing shared
cache and concurrent save/copy fixtures. It checks clean shutdown, zero
outstanding WAL banks, zero managed blocks and cleared WAL headers on
disposable copies. Final results:

| Profile | CPU | RAM MiB | Explicit commits | Conflicts / aborted | Peak banks | Peak managed KiB |
|---|---:|---:|---:|---:|---:|---:|
| AHCI | 4 | 64 | 106 | 18 / 18 | 2 | 1516 |
| AHCI | 4 | 16 | 106 | 18 / 18 | 2 | 1192 |
| IDE | 1 | 16 | 78 | 0 / 0 | 1 | 940 |

Both AHCI profiles passed the unchanged RequireContention assertion. All three
passed the cache, competing save/copy, Recycle and Undo/Redo fixture and clean
shutdown with zero active/pending banks and no failed write-back. Two earlier
candidate runs intermittently failed the copy/readback fixture, without a
kernel panic; two candidate runs with immediate service deferral completed all
functional checks but did not demonstrate overlapping banks. The final
one-tick backoff passed the strict tests. The exact source of the earlier
intermittent failure was not proved; logs retained. No long-duration
stress, exact forced guest task termination during private preparation, or
physical hardware verification has been performed.

Final graphical acceptance also passed both stock groups:

* `recycle-manager`: file/folder group recycle, restore, overwrite protection,
  rename, permanent recursive removal, FAT32/exFAT and GUI confirmation.
* `history-manager`: copy/move/rename/tree/group/history barriers and
  Undo/Redo from the Files, Desktop and File Transfer Manager interfaces.
  Both reported clean Ring 3 service, allocator, VMM, surface and IRQ
  lifecycle checks.

Logs: `verified-build.log`, `verified-ahci64/wal.log`,
`verified-ahci16/wal.log`, `verified-ide16/wal.log`,
`verified-recycle-manager.log`, `verified-history-manager.log` under
`build/mutation-publication`. Earlier successful disposable copies removed,
with logs retained; failed diagnostic images kept for investigation.

No Git commit/push; preceding release and user disk images retained.
