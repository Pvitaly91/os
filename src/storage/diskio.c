#include "storage/block.h"
#include "storage/trace.h"
#include "ff.h"
#include "diskio.h"
#include <string.h>

_Static_assert(FF_VOLUMES == BLOCK_SLOTS && FF_MIN_SS == BLOCK_SIZE &&
               FF_MAX_SS == BLOCK_SIZE, "incompatible disk configuration");
_Static_assert(sizeof(LBA_t) == 8 && sizeof(UINT) == 4, "disk interface width");

static BlockDevice *slots[BLOCK_SLOTS];
static unsigned char ready[BLOCK_SLOTS];

int block_bind(unsigned slot, BlockDevice *dev) {
    if (slot >= BLOCK_SLOTS || slots[slot] || !dev ||
        dev->sector_size != BLOCK_SIZE || !dev->initialize || !dev->status ||
        !dev->read || !dev->sync) return -1;
    slots[slot] = dev;
    ready[slot] = 0;
    return 0;
}

void block_detach(unsigned slot) {
    if (slot < BLOCK_SLOTS) {
        slots[slot] = 0;
        ready[slot] = 0;
    }
}

DSTATUS disk_status(BYTE slot) {
    if (slot >= BLOCK_SLOTS || !slots[slot]) return STA_NOINIT | STA_NODISK;
    BlockDevice *dev = slots[slot];
    unsigned flags = dev->status(dev->context);
    if (flags & BLOCK_OFFLINE) {
        ready[slot] = 0;
        return STA_NOINIT | STA_NODISK;
    }
    return (DSTATUS)((ready[slot] ? 0 : STA_NOINIT) |
        ((!dev->write || (flags & BLOCK_READ_ONLY)) ? STA_PROTECT : 0));
}

DSTATUS disk_initialize(BYTE slot) {
    if (slot >= BLOCK_SLOTS || !slots[slot]) return STA_NOINIT | STA_NODISK;
    BlockDevice *dev = slots[slot];
    ready[slot] = dev->initialize(dev) == 0 && dev->sectors != 0 &&
                  dev->sector_size == BLOCK_SIZE;
    return disk_status(slot);
}

static DRESULT validate(BYTE slot, const void *data, LBA_t first, UINT count, int write) {
    if (slot >= BLOCK_SLOTS || !data || !count || count > SIZE_MAX / BLOCK_SIZE)
        return RES_PARERR;
    DSTATUS status = disk_status(slot);
    if (status & STA_NOINIT) return RES_NOTRDY;
    if (write && (status & STA_PROTECT)) return RES_WRPRT;
    Sector limit = slots[slot]->sectors;
    return first < limit && count <= limit - first ? RES_OK : RES_PARERR;
}

DRESULT disk_read(BYTE slot, BYTE *data, LBA_t first, UINT count) {
    DRESULT r = validate(slot, data, first, count, 0);
    if (r != RES_OK) return r;
    BlockDevice *dev = slots[slot];
    return dev->read(dev->context, first, count, data) ? RES_ERROR : RES_OK;
}

DRESULT disk_write(BYTE slot, const BYTE *data, LBA_t first, UINT count) {
    DRESULT r = validate(slot, data, first, count, 1);
    if (r != RES_OK) return r;
    BlockDevice *dev = slots[slot];
    r = dev->write(dev->context, first, count, data) ? RES_ERROR : RES_OK;
    trace_io("disk_write",slot,r,count,0);
    return r;
}

DRESULT disk_ioctl(BYTE slot, BYTE cmd, void *out) {
    if (slot >= BLOCK_SLOTS || (!out && cmd != CTRL_SYNC)) return RES_PARERR;
    if (disk_status(slot) & STA_NOINIT) return RES_NOTRDY;
    BlockDevice *dev = slots[slot];
    const DWORD erase = 1;
    switch (cmd) {
    case CTRL_SYNC: {
        DRESULT r = dev->sync(dev->context) ? RES_ERROR : RES_OK;
        trace_io("CTRL_SYNC",slot,r,0,0);
        return r;
    }
    case GET_SECTOR_SIZE: memcpy(out, &dev->sector_size, sizeof(WORD)); break;
    case GET_SECTOR_COUNT: memcpy(out, &dev->sectors, sizeof(LBA_t)); break;
    case GET_BLOCK_SIZE: memcpy(out, &erase, sizeof(erase)); break;
    default: return RES_PARERR;
    }
    return RES_OK;
}
