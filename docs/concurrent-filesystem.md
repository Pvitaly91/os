# Concurrent File System Manager — stage 1

## Architecture

- The BSP scheduler owns a transaction gate keyed by physical I/O domains.
  Reservations are acquired atomically as a set (including both endpoints
  of cross-volume operations), are recursively nestable only as a subset
  of the already held domains, and are released after commit. Conflicting
  callers sleep rather than hold a CPU spinlock over a disk wait.
- The same physical device/channel and all its partitions share a domain.
  IDE master/slave and NVMe queues conservatively share domain 0; independent
  AHCI ports receive distinct domains. Unknown/removable devices use the
  conservative domain. Mount/detach, boot and protected loader transactions
  preserve global exclusivity.
- FatFs LFN/exFAT name workspaces are private to each invocation rather
  than process-global. FAT metadata, directory operations, journal recovery
  and file mutations on the same volume remain serialized. The existing
  staged replacement and document-version guarantees are not weakened.
- Eligible FileRead, FileCreate and FileSave (4–64 KiB request, certified
  internal boot device, HPET, active SMP and an idle AP) use a private kernel
  bounce buffer and a temporary 64 KiB supervisor stack. The worker uses the
  kernel page directory; no user address or scheduler continuation crosses
  the AP boundary. Completion uses an IPI; the BSP validates output addresses
  and publishes file-change notifications before returning to the caller.
- No AP job / insufficient RAM / single CPU / old PIT-only clock falls back to
  the previous BSP path. The task cannot be reaped while its reservation is
  active. Device lifecycle operations wait for outstanding storage work.
  FileInfo receives a larger supervisor stack for the private FatFs buffers.
  AppLaunch waits for the loader reservation before registry publication,
  and revalidates launch arguments after waiting.

## Scope and remaining work

Independent-file and independent-directory locks **within the same volume**
are not implemented. The existing FatVolume has shared open input/output
handles and one replacement journal per volume. Splitting the locks further
requires independent open handles, safe metadata/cache synchronization and
a transaction journal that can handle multiple writers. USB removable storage,
versioned document operations, FileGuarded and complex FileOps transactions
remain on BSP; they use the same safety gate and physical queues. Only the
eligible read/create/save requests above currently run on AP. No claim is
made about throughput or physical hardware; no long-duration stress/fault
injection was performed for AP storage driver failures.

## Verification

Full host build: 44/44 tests passed, including storage_domains, filesystem
case preservation, document_versions, document_crash_recovery and file
operations persistence/recovery. See build/concurrent-fs/build.log.
Initial guest runtime failures from excess LFN stack usage and a Busy
launch during a storage transaction were resolved before final verification.

Final guest: build/concurrent-fs/system-5ca5addc462f (BIOS and UEFI media).
Kernel SHA-256: 1FDB3B1BF653B72187BCE4061B9A649B9280422ADD2405183DD3F5EC9665D135
SYSTEM.LIB SHA-256: 60F2D46F072064543C44CE929C55DB5434C9C3CBE1AE3D3EA90712D316C3C8BF
(byte-identical to Concurrent Synchronization Manager).

The smp-files group uses a Ring 3 SYSCALL test and two independent
FILEINFO.APP processes. It creates two 64 KiB files, checks all 64 KiB of
each file on every one of 32 reads per process, and executes 24 staged saves
on C: while readers run, then removes its fixtures. All four runs used 64 MiB.

| Storage | CPUs | Peak domain owners | AP jobs | Peak active AP jobs | Peak managed RAM (KiB) |
| --- | ---: | ---: | ---: | ---: | ---: |
| IDE | 1 | 1 | 0 | 0 | 912 |
| IDE | 4 | 1 | 90 | 1 | 1240 |
| AHCI | 1 | 2 | 0 | 0 | 968 |
| AHCI | 4 | 2 | 90 | 2 | 1360 |

All four passed exact bytes, task/address-space cleanup, normal shutdown,
zero active storage jobs/reservations and zero remaining allocator blocks.
The active AP peak counts the interval of the actual worker callback, not
only queued reservations; this establishes overlap, not a bandwidth gain.

Final regression groups: system-api, fileops, recursive-fileops, applications
(1 CPU / 3 MiB), nvme, usb-storage (XHCI only, copy, hot detach/re-attach,
independent exFAT image check) passed. Additional applications test with
4 CPU / 3 MiB failed APP CHECK on the intermediate candidate; repeating the
same test with the previous concurrent-sync system-60a9277d97d4 build
reproduced the failure. Root cause is not established; it remains an open
pre-existing low-memory SMP regression. Evidence is in final-*.log and
test-applications{,-baseline,-up}.log. Intermediate generated test images
were discarded to conserve disk space; serial/QMP logs and screenshots
were retained.

Run in PowerShell:

```powershell
Set-Location 'D:\DEV\CPP\OS'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -SystemBuild .\build\concurrent-fs\system-5ca5addc462f -RamMiB 64 -Cores 4 -Ahci
```

Regression:
```powershell
$env:OS_QEMU_STOCK_GROUP='smp-files'
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\vm.ps1 -NoBuild -Test -SystemBuild .\build\concurrent-fs\system-5ca5addc462f -RamMiB 64 -Ahci
Remove-Item Env:OS_QEMU_STOCK_GROUP
```
