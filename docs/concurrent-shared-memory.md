# Concurrent Shared Memory Manager (stage 2)

## Architecture and compatibility

SYSTEM.LIB v1, its function table, the system-call numbers/wire records, and
the shared window layout are unchanged. Existing executables do not need to
be rebuilt to use the new kernel. The library binary was identical to the
stage-1 reference (SHA-256 60F2D46F072064543C44CE929C55DB5434C9C3CBE1AE3D3EA90712D316C3C8BF).

- APs handle bounded shared create/map/unmap/close/info and grant revocation
  using the explicit task ID and the scheduler's exclusive CR3 lease.
- Rights checks, capability checks, private surface separation, monotonic
  handles and lifetime rules are unchanged. User output pointers are checked
  before publishing new mappings.
- Physical allocation and zeroing for AP create precede metadata locking.
  Mapping uses the existing exclusive-current-CR3 VMM transaction, with
  local TLB invalidation and resident-page tracking.
- The metadata registry is still protected by one short global lock. APs
  try-lock rather than wait for BSP, which can quiesce an AP while holding
  the registry lock on the broker path. APs never quiesce another CPU.
- The AP latency budget is 256 pages (1 MiB), not a public size limit.
  Larger blocks, fragmented kernel-alias buffers, positive grants (target
  validation), private compositor surfaces, task teardown and lock
  contention retain the existing BSP path. The public slot/size bounds
  stay unchanged.
- Close retires an object. Its memory is returned only once all mappings
  are gone. This includes when the owner exits unexpectedly.
- SMP SHARED records report per-AP successful creates, maps, unmaps,
  closes, revocations and broker deferrals. No counters alter the ABI.

## Validation

Clean host build: 43/43 CTest checks passed. The test workloads use both
SYSCALL.APP and IPC.APP through SYSTEM.LIB; each round exercises 512
mutex-protected increments per process, shared allocation/zeroing/remapping,
invalid rights, stale handles, and both small and >1 MiB buffers.
The smp-shared stock group uses 1, 2, 4 and 8 CPUs with 64 MiB.
It checks actual AP mutations, broker fallback and clean global teardown
(SHM EXIT objects=0 mappings=0 pages=0; MEM EXIT blocks=0).
The shell is not involved in these workload measurements.

Reproduce from PowerShell 7:
```powershell
Set-Location 'D:\DEV\CPP\OS'
$env:OS_QEMU_STOCK_GROUP='smp-shared'
$env:OS_SMP_SUBSYSTEM_ROUNDS='3'
.\tools\vm.ps1 -NoBuild -Test -BuildRoot .\build\concurrent-shared
```

Remaining limits: no claims of lock-free mapping, parallel fragmented
backing allocation, dynamic slot expansion, physical-hardware validation,
or multi-hour stress. Further changes require a carefully ordered
per-object lifetime/locking design and concurrent kernel-alias VMM.
## Acceptance record (2026-12-30)

Final candidate: build/concurrent-shared/system-8d012397f9e8.
Kernel SHA-256 F88C959C3CB04BD4C690D253C8437B88051D435E8A2D8F3140E33E8FE8EAB61B.
The full host build ran on system-da55c9bbc750 (43/43); subsequent guest
builds changed only guest diagnostic applications and reused those host tools.
The final guest kernel and SYSTEM.LIB hashes are unchanged from the first
stage-2 candidate.

Final smp-shared group, 3 rounds each, 64 MiB:

| CPUs | AP create | AP map | AP unmap | AP close | AP revoke | AP deferred |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0 | 0 | 0 | 0 | 0 | 0 |
| 2 | 186 | 372 | 186 | 189 | 3 | 27 |
| 4 | 186 | 372 | 186 | 189 | 3 | 27 |
| 8 | 186 | 371 | 186 | 189 | 3 | 28 |

All four cleanly shut down with zero live shared objects, mappings, and
allocator blocks. An additional 4-CPU / 64 MiB text + graphics lifetime test
passed read-only hardware fault, owner exit, ACL and deferred collection;
the read-only fault itself was serviced by BSP in the isolated run.
The earlier IPC/shared/sync group also passed at 3 MiB on the identical
kernel (system-78421a5ec409).

The high-RAM graphics lifetime test initially failed on both stage 1 and
stage 2 because the old diagnostic assumed every shared slot was free.
The final diagnostic exhausts remaining capacity, respecting existing
compositor objects, and the scenario now passes. No capacity limit or
graphics service behavior was changed to make this test pass.

Evidence: build/concurrent-shared/final-acceptance.log,
final-lifetime.log, final-ipc.log and baseline-lifetime.log.
The final candidate also passed smp-vmm (1, 2, 4, 8 CPUs, 64 MiB), with
3073 successful AP allocations on each SMP profile, 6 AP stale faults
each, and zero allocator leaks. See final-vmm.log.
The final exact candidate also passed the IPC/shared/sync group at 3 MiB (final-ipc-exact.log).
