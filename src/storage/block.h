#ifndef OS_BLOCK_H
#define OS_BLOCK_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t Sector;
enum { BLOCK_SIZE = 512, BLOCK_SLOTS = 24 };
enum { BLOCK_OFFLINE = 1, BLOCK_READ_ONLY = 2 };

/* Functions return 0 on success, except status which returns a bit mask.
   The device and its context must outlive the binding. */
typedef struct BlockDevice {
    void *context;
    uint16_t sector_size;
    Sector sectors;
    int (*initialize)(struct BlockDevice *device);
    unsigned (*status)(void *context);
    int (*read)(void *context, Sector first, uint32_t count, uint8_t *data);
    int (*write)(void *context, Sector first, uint32_t count, const uint8_t *data);
    int (*sync)(void *context);
} BlockDevice;

int block_bind(unsigned slot, BlockDevice *device);
/* Bind an initialized physical device's bounded logical LBA range. */
int block_bind_partition(unsigned slot,BlockDevice *parent,Sector first,Sector count,int read_only);
void block_detach(unsigned slot);
/* Exclusive formatter-only opt-in: 10 blank sectors outside the VBR geometry. */
enum { BLOCK_WAL_TAIL=10 };
int block_wal_provision(BlockDevice* device);
/* WAL2: one durable metadata transaction, including non-adjacent sectors.
   Formatter-only reservation. The disk-backed map has 32 entries per sector. */
enum { BLOCK_WAL2_MAX=1024, BLOCK_WAL2_MAP=BLOCK_WAL2_MAX/32,
       BLOCK_WAL2_TAIL=BLOCK_WAL2_MAX+BLOCK_WAL2_MAP+2 };
int block_wal2_provision(BlockDevice* device);
/* WAL3 uses separate disk-backed banks (format-defined capacity, not a
   scheduler limit). Explicit transaction handles are kernel-only. */
enum { BLOCK_WAL3_BANKS=4, BLOCK_WAL3_BANK=BLOCK_WAL2_MAX+BLOCK_WAL2_MAP+1,
       BLOCK_WAL3_TAIL=BLOCK_WAL3_BANKS*BLOCK_WAL3_BANK+1 };
int block_wal3_provision(BlockDevice* device);
typedef struct BlockTransaction {unsigned slot,bank;uint32_t token;} BlockTransaction;
enum { BLOCK_TX_OK=0, BLOCK_TX_CONFLICT=1, BLOCK_TX_FULL=2, BLOCK_TX_ERROR=-1, BLOCK_TX_RECOVERY=-2 };
/* Caller owns the physical domain for each call, but may release it between
   calls. Zero-initialize handles. Read reserves a shared sector, stage an
   exclusive sector. Reserve is an allocation claim, not a free-space test.
   Conflict/full poison the scope: abort and retry the whole transaction.
   Failed I/O also poisons the scope; RECOVERY requires a remount.
   Only commit publishes; abort and detach discard non-published state. */
int block_tx_begin(unsigned slot,BlockTransaction*);
int block_tx_read(const BlockTransaction*,Sector,uint32_t,uint8_t*);
int block_tx_stage(const BlockTransaction*,Sector,uint32_t,const uint8_t*);
int block_tx_reserve(const BlockTransaction*,uint32_t firstCluster,uint32_t count);
int block_tx_end(BlockTransaction*,int commit);
/* Select a private overlay for FatFs disk calls, ONLY while the caller
   owns the physical domain. Leave before yielding/releasing that domain.
   The first disk failure is returned by deselection. */
int block_tx_select(const BlockTransaction*);
int block_tx_unselect(const BlockTransaction*);
int block_tx_available(unsigned slot);
int block_tx_preparing(unsigned slot);
typedef struct BlockTransactionStats {uint32_t begun,committed,aborted,conflicts,full,active,pending,peak,explicitCommitted;} BlockTransactionStats;
void block_tx_stats(BlockTransactionStats*);
/* Caller owns the storage domain. 1=started, 0=legacy volume, -1=error.
   end(commit=1) publishes a durable redo record; flush applies it to media.
   No caller may release the domain with an uncommitted scope open. */
int block_metadata_begin(unsigned slot);
int block_metadata_end(unsigned slot,int commit);
int block_metadata_pending(unsigned slot);
int block_metadata_flush(unsigned slot);
/* Boot-time policy, not part of the BlockDevice ABI. Shared command queues
   and partitions must have the same domain; unknown devices use domain 0. */
int block_configure_domain(unsigned slot,unsigned domain,int remote);
uint32_t block_domains(uint32_t drive_mask);
int block_remote_safe(unsigned slot);
/* Shared clean block cache. WAL2 metadata is staged separately, never in
   these cache pages.
   Cache pages held by a snapshot are immutable even after invalidation. */
enum { BLOCK_CACHE_PAGE=4096, BLOCK_CACHE_SECTORS=8, BLOCK_CACHE_MAX_READ=129 };
typedef struct BlockCacheHooks {
    void* (*alloc)(void);
    void (*free)(void*);
    unsigned (*budget)(void);
    uint32_t (*lock)(void);
    void (*unlock)(uint32_t);
} BlockCacheHooks;
typedef struct BlockSnapshot {
    const uint8_t* sectors[BLOCK_CACHE_MAX_READ];
    uint16_t entries[BLOCK_CACHE_MAX_READ];
    uint16_t count,skip;
    uint32_t bytes;
} BlockSnapshot;
typedef struct BlockCacheStats {
    uint32_t pages,hits,misses,evictions,invalidations,pinned,snapshots,peak;
} BlockCacheStats;
// Private data-only write-back scope. Caller owns the physical domain until
// end; metadata writes, reads and sync are explicit ordering barriers.
void block_writeback_begin(unsigned slot);
int block_writeback_end(unsigned slot,int commit);
typedef struct BlockWritebackStats {uint32_t queued,flushes,failed,active;} BlockWritebackStats;
void block_writeback_stats(BlockWritebackStats*);
void block_cache_init(const BlockCacheHooks*);
void block_cache_warm(unsigned slot,int enable);
int block_cache_enabled(void);
unsigned block_cache_trim(unsigned target);
void block_cache_stats(BlockCacheStats*);
int block_cache_pin(unsigned slot,const Sector* sectors,unsigned count,unsigned skip,unsigned bytes,BlockSnapshot*);
void block_cache_copy(const BlockSnapshot*,void*);
void block_cache_unpin(BlockSnapshot*);
// Read already-bound inventory only. No media probe or I/O.
typedef struct { Sector sectors; uint32_t sector_size,ready,flags; } BlockInfo;
int block_info(unsigned slot, BlockInfo* out);

#ifdef __cplusplus
}
#endif
#endif
