#ifndef OS_BLOCK_IO_H
#define OS_BLOCK_IO_H
#include "storage/block.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Kernel-private requests. The caller holds the physical-domain reservation
   and keeps the descriptor, device and supervisor buffer alive until reap.
   Never submit from an interrupt or bypass the filesystem/WAL/cache layer.
   The raw backend must not recursively submit to its own domain. */
enum { BLOCK_IO_DOMAINS=32 };
typedef enum { BLOCK_IO_READ, BLOCK_IO_WRITE, BLOCK_IO_FLUSH } BlockIoOp;
typedef enum { BLOCK_IO_IDLE, BLOCK_IO_QUEUED, BLOCK_IO_ACTIVE,
               BLOCK_IO_DONE, BLOCK_IO_CANCELLED } BlockIoState;
typedef struct BlockIoRequest {
    struct BlockIoRequest* next;
    BlockDevice* device;
    Sector first;
    uint32_t count;
    uint8_t* input;
    const uint8_t* output;
    unsigned domain;
    BlockIoOp op;
    BlockIoState state;
    int result;
} BlockIoRequest;
typedef struct BlockIoStats {
    uint32_t submitted,completed,failed,cancelled,queued,active,peakQueued,peakActive;
    uint32_t reads,writes,flushes,dispatched,waits;
} BlockIoStats;
typedef struct BlockIoHooks {
    uint32_t (*lock)(void);
    void (*unlock)(uint32_t);
    /* Optional worker dispatch: returns 1 only after run has completed.
       The caller may sleep, but must retain its domain and kernel stack. */
    int (*dispatch)(unsigned domain,void (*run)(void*),void*);
    void (*wait)(int);
} BlockIoHooks;
void block_io_init(const BlockIoHooks*);
/* Zero-initialize descriptors. Submit does not invoke any driver callback.
   All operations in one domain are FIFO, including flush barriers. */
int block_io_submit(BlockIoRequest*,unsigned,BlockDevice*,BlockIoOp,Sector,uint32_t,uint8_t*,const uint8_t*);
BlockIoState block_io_poll(const BlockIoRequest*);
/* Execute at most one queued request; caller must own the domain. May block
   the servicing worker in a legacy driver. Different domains can run in parallel. */
int block_io_service(unsigned domain);
/* Only queued requests can be cancelled. Active requests must drain. */
int block_io_cancel(BlockIoRequest*);
int block_io_reap(BlockIoRequest*,int* result);
void block_io_stats(BlockIoStats*);
/* Compatibility adapter for the existing synchronous filesystem interface. */
int block_io_execute(unsigned,int,BlockDevice*,BlockIoOp,Sector,uint32_t,uint8_t*,const uint8_t*);
#ifdef __cplusplus
}
#endif
#endif
