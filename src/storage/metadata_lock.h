#ifndef OS_METADATA_LOCK_H
#define OS_METADATA_LOCK_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Resource classes are local to a mounted logical volume. WORKSPACE is
   transitional: FatFs still shares its LFN buffers and mount state. */
enum {
    META_FAT=1u, META_BITMAP=2u, META_DIRECTORY=4u, META_INFO=8u,
    META_WORKSPACE=16u, META_JOURNAL=32u, META_ALL=63u
};
/* Intrusive caller-owned lease: no heap, no fixed transaction table.
   Zero initialize; don't copy or move while held. Release exact object. */
typedef struct MetadataLease {
    struct MetadataLease* next;
    uint32_t shared,exclusive;
    unsigned volume,held;
} MetadataLease;
typedef struct MetadataLockStats {
    uint32_t acquired,conflicts,active,peak,invalid;
    uint32_t classAcquired[6];
} MetadataLockStats;
/* Init at boot (or before starting host worker threads). A short IRQ-safe
   guard protects only table bookkeeping, never disk I/O or scheduler waits. */
void metadata_lock_init(uint32_t (*lock)(void),void (*unlock)(uint32_t));
/* 1=acquired, 0=conflict, -1=invalid. All-or-nothing; never waits on a lease. */
int metadata_lock_try(unsigned volume,uint32_t shared,uint32_t exclusive,MetadataLease* lease);
int metadata_lock_release(MetadataLease* lease);
void metadata_lock_stats(MetadataLockStats* out);
#ifdef __cplusplus
}
#endif
#endif
