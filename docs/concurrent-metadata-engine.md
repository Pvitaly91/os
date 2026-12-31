# Concurrent Metadata Engine (phase 1)

## Implemented

- Opt-in sector redo WAL at the block adapter, below FatFs, with unchanged
  BlockDevice and Ring 3 file API. Formatter reserves ten sectors outside the
  declared filesystem volume. The last sector is the versioned geometry
  footer, the first is the commit record, eight are the payload. The header
  and payload have CRC32 checksums (corruption detection, not authentication).
- A metadata-route write is divided into runs of at most eight sectors.
  Durable ordering is payload, commit record, target, then cleared record.
  Every transition requires the device's sync. A failed WAL write invalidates
  the cache and marks the disk not initialized. Mount replays a valid pending
  record before FatFs reads the filesystem. Corrupt or read-only pending
  records fail closed. Legacy media without the opt-in footer remain usable.
- The private formatter command `mkimages pair-wal NEW_DIR` provisions both
  FAT32 and exFAT. New BIOS/UEFI release data disks D: provision the WAL;
  the boot FAT32 C: deliberately keeps the existing exact boot geometry.
  Existing volumes and user media are not reformatted or migrated. Exported
  external volumes without the footer continue using write-through.
- The new OJR1 reader preserves legacy recovery: existing versioned save and
  exclusive creation use unique OSJ records. Large versioned overwrites on
  an eligible AP use checked begin/step/commit phases, testing the expected
  document version under the same gate as the reservation. The caller's
  immutable kernel bounce buffer remains live until completion; the
  versioned create and low-memory fallback are synchronous with independent
  records. FileOps publishes the existing FO staging file using a unique OSJ
  record and matched OSJ backup. Recovery validates both name schemes, and
  quarantines a drive if publication reports recovery required.
- Quarantine flags are distinct per-volume memory locations rather than a
  shared bitmask RMW across unrelated storage domains. Ordinary legacy
  copy/save journals remain readable and supported. Older kernels must not
  mount a volume with pending records created by this version.

## Deliberately not changed

A FatFs volume still has a shared mutable metadata sector window, allocation
state, exFAT bitmap state, and working directory buffers. Its gate must
continue to cover metadata operations. Per-file logical journal locks are
not permission to execute arbitrary FatFs calls simultaneously against the
same volume. FAT/bitmap/directory locking requires replacement or substantive
refactoring of the metadata implementation. Independent physical domains
can still execute on different APs (shared IDE channel remains serialized);
no new NCQ/NVMe hardware queue or same-device physical concurrency is claimed.

WAL is redo for a bounded disk-write request, **not** an atomic FAT/exFAT
filesystem transaction across several disk writes. A power interruption
between separate FAT, directory and bitmap updates can still require
filesystem repair. Recovery depends on truthful sector writes, flush ordering
and a readable footer. Invalid recognized footer/header/payload fails closed;
torn footer magic may not be recognized. No authentication of foreign media,
power-loss simulation on physical drives, or cross-OS replay of a pending
private WAL is promised. Do not open a dirty WAL image in Windows until OS
has recovered it. User data not routed through metadata writes still uses
the original scoped write-back with explicit durability barriers. No dirty
cache is acknowledged across syscalls or flushed by a background daemon.

## Reproducible tests

- `sector_metadata_wal`: eight injected I/O boundary failures plus successful
  commit, durable partial target sector, idempotent replay, invalid payload,
  read-only recovery refusal, direct data path, multi-run and old media.
- `sector_wal_filesystem`: real FAT32/exFAT images, versioned saves and FileOps,
  separate fixtures and cold reopen.
- `concurrent_metadata_journal`: mixed independent live phased saves,
  versioned-save conflict, direct versioned save and FileOps publication.
- `document_crash_recovery` and `file_operations_crash_recovery`: previous
  boundary assertions remain; check for abandoned OSJ markers too.
- `tests/wal-qemu.ps1`: explicit new output directory, copies of a same-build
  text-mode test C and provisioned release D, QEMU AHCI 4 CPUs / 64 MiB,
  real disk/cache diagnostic on both volumes, clean shutdown and raw
  verification that the WAL payload was written and commit sector cleared.

The QEMU script must receive a disposable same-build text-mode seed C.
The native maker can create one with `mkimages system-test NEW_DIR GUEST_DIR`.
The script never writes to the input seed or release disks.

## Verified release

Final local release: `build/concurrent-engine/system-e57d7667cce8`.
BIOS and GPT/ESP UEFI images were generated and verified.
Kernel SHA-256:
`5FDE02D547BD4C0F8DB352E51525F03CC8FE5B1F595C6A9BEC585B57F5A4B7CE`.
SYSTEM.LIB SHA-256 unchanged:
`60F2D46F072064543C44CE929C55DB5434C9C3CBE1AE3D3EA90712D316C3C8BF`.

Final host build: 46/46 CTest cases passed with the two long boundary suite
wrappers excluded (`host-release.log`). The same 26 multi-journal and 40
document-crash scenarios were subsequently executed individually against
fresh formatted images with a small delay between cases: 66/66 passed.
Earlier wrapper runs stopped on image formatter failures, not filesystem
assertions; see `host-all.log`, `host-retry.log` and individual logs.
The initial WAL combined fixture also failed because the version suite
intentionally leaves a malformed legacy journal; corrected by using separate
private images. The final sector-WAL unit and filesystem tests both passed.
No assertion failures were seen in the final run.

Final QEMU checks: 10 cases passed.

| Test | Configuration | Result |
| --- | --- | --- |
| Shared cache | AHCI, 1/4 CPU 64 MiB and 1 CPU 8 MiB | 3 PASS |
| Independent disks | IDE, 1/4 CPU 16 MiB | 2 PASS, peak 1 physical worker |
| Independent disks | AHCI, 1/4 CPU 16 MiB | 2 PASS, peak 2 physical workers |
| WAL on actual D: exFAT | AHCI, 4 CPU 64 MiB | PASS, nonzero durable payload and cleared record |
| Large versioned Editor save | IDE, 4 CPU 64 MiB | PASS, exact bytes, 12 remote phases, 312 queued sectors, 43 drains |
| FileOps | IDE, 4 CPU 64 MiB | PASS, copy/move/pause/cancel/conflicts |

Both four-core independent disk tests recorded 210 remote phases; this
confirms the prior physical-domain policy, not an improvement in throughput.
The WAL run reported 256 queued scoped data sectors, 34 drains and zero
failed/active buffers. Shutdown checks found no surviving allocator blocks,
tasks or address spaces. Hardware testing, power-loss tests on real disks,
same-volume hardware write concurrency and latency/throughput comparison
were not performed.

Logs are under `build/concurrent-engine` (release-prefixed files).
For free space, disposable image copies from two previously passed
`smp-kernel/system-e8aee02753b5` acceptance runs, this stage's passed private
fixtures, and the superseded candidate release images were removed; their
logs and previous final release checkpoint were preserved. The current
release images are retained. No GitHub push.

Launch (BIOS/AHCI):

```powershell
Set-Location 'D:\DEV\CPP\OS'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -BuildRoot .\build\concurrent-engine -RamMiB 64 -Cores 4 -Ahci
```

Override with `-Uefi` for GPT/ESP boot.
