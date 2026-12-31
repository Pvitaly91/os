# Concurrent File Transaction Scheduler

Implemented on the existing `last-work` working tree after the graphical
redesign integration. No changes to the SYSTEM.LIB syscall ABI, TransferState
wire layout, WAL3 disk format, FAT32/exFAT layout, or the release system C:.

## Scheduler and ownership

* `SaveTransaction` retains only a kernel-owned `PreparedAppend` token and
  byte count. `prepareSaveStep` and `finishSaveStep` separately acquire and
  release the physical-domain gate. No registered private FatFs context, FIL,
  selected overlay or device reservation survives the scheduling boundary.
* The BSP syscall continuation yields after a successful preparation, allowing
  another task to read committed sectors or prepare its own independent bank.
  APs still execute eligible physical phases under the existing domain gate.
  A busy claim/admission is retried with a scheduler yield (up to 128 attempts);
  no progress is advanced before a successful commit. Actual version conflicts,
  disk errors and ambiguous publication are not retried. If no private bank
  survives a capacity/context limitation, the original safe writer may be used.
* Implicit mutations reject Busy before creating a journal if explicit banks are
  live. Final document publication and scratch cleanup wait for other banks to
  drain. Cancel drops the caller's own bank first, then rolls back the document
  journal; the task's supervisor continuation remains live until cleanup.
  Recovery-required volumes do not resume writing. `disk_initialize` now also
  refuses lazy reinitialization when ready is false but another explicit bank
  remains, preventing a fault from silently discarding another owner's token.
* FILEOPS.APP uses the same private WAL3 append mechanism for scratch copies,
  with 8 KiB sub-quanta and a bounded, non-inlined stack workspace. It does not
  carry a bank token across the user ABI. Its revision guard remains held
  through each private copy quantum to preserve Undo/Redo semantics; Busy
  requests wait and retry after the syscall releases the gate. The previous
  64 KiB implicit quantum remains for legacy or capacity fallback paths. These
  values are work sizes, not file size limits. The initial 16 KiB private
  workspace triggered the service kernel stack guard during QEMU contention;
  isolating the function and reducing its bounded workspace fixed the issue
  without increasing per-task stack allocation.

## Verification

Final build `build/transaction-scheduler/system-a9f8594fe027`.
Kernel SHA-256 `8F2C65A85298B1E7221736A2FECD43D988330CA21554E287C721DDC4056EAD51`.
All 55 host CTest cases passed, including the updated FAT32/exFAT transaction
and FileOps tests and the additional WAL3 fault/remount assertion. The tests
verify disjoint private banks and stale committed reads, busy admission, retry,
owner and token checks, abort without data loss, file content after reopening,
and safe drain of a separate owner after an ambiguous commit. Existing WAL
fault-injection and journal recovery coverage also passed.

QEMU `tests/wal-qemu.ps1 -TransactionScheduler` runs the cache fixture and a
same-volume stress workload: two independent copy jobs on D: via FileOps
while the SYSCall Ring 3 test changes an unrelated 64 KiB document six times;
all original and copied bytes and each new document version are checked.
`-RequireContention` additionally asserts a nonzero conflict count and at
least two simultaneous preparing banks in the AHCI SMP profiles. Peak includes
banks that were subsequently aborted on conflict, not two physical writers.

| Profile | CPU | RAM MiB | Explicit commits | Conflicts / aborted | Peak banks | Peak managed KiB |
|---|---:|---:|---:|---:|---:|---:|
| AHCI | 4 | 64 | 44 | 16 / 16 | 2 | 1512 |
| AHCI | 4 | 16 | 44 | 20 / 20 | 2 | 1192 |
| IDE | 1 | 16 | 16 | 0 / 0 | 1 | 872 |

All three had zero active/pending banks, zero active physical reservations,
zero managed blocks at shutdown, no failed write-back, and cleared on-disk WAL
headers. Final QEMU `defaults` graphics regression passed (automatic graphical
boot, settings, windows/surfaces, clean exit). Build verified EFI artifacts,
GPT and separate ESP; these QEMU tests used BIOS, not a physical UEFI boot.
First two provisional QEMU builds hit the stack guards; their logs are kept.
The two fixes (non-inlined private transfer step, 8 KiB work size) are included
in the final build. No physical-hardware or long-duration stress test performed.

## Remaining boundaries

* Real overlapping prepared transactions are enabled in the eligible phased
  Ring 3 save path (currently remote-eligible SMP saves, at least 4 KiB, with
  kernel bounce allocation). Small, existing single-core IDE document saves,
  new-file creation and memory fallback retain the safe implicit path. FileOps
  uses explicit WAL3 even on the tested single-core IDE system.
* Same-volume physical I/O remains serialized. Independent claims can prepare
  while another bank is live; conflicts at sector granularity are retried,
  not merged. WAL3 format still has four banks. No general parallel mutations,
  public transaction handle, or independent hardware submission queues yet.
* FileOps releases its guard between quanta, not between prepare and commit
  of a single quantum. Final rename/delete/create publication is still safely
  serialized. The journal cancellation path is tested on the host, not via
  forced guest task termination exactly at the preparation boundary.
* Next: transactional directory mutations and publication, independent I/O
  queues and actual task-termination/crash stress tests before enabling wider
  parallelism. Do not remove the physical-domain gate prematurely.

Artifacts: `host-final3.log`, `fault-check.log`, `ctest-final3.log`,
`guest-final3.log`, `final-ahci64/wal.log`, `final-ahci16/wal.log`,
`final-ide16/wal.log`, `final-gui.log` under `build/transaction-scheduler`.
No Git commit or push; older project builds and user disks unchanged.
