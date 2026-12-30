#include "storage/block.h"
#include "machine.h"
#include "io.h"
#include "storage/trace.h"
#include "ata_wait.h"

#include "core/hal_clock.h"

// QEMU pc: the two images are primary master/slave. The CD is on secondary.
enum { DATA=0x1f0, COUNT=0x1f2, LBA0=0x1f3, LBA1=0x1f4, LBA2=0x1f5,
       DRIVE=0x1f6, STATUS=0x1f7, CMD=0x1f7, ALT=0x3f6 };
typedef struct { unsigned unit; int online; } Ata;
static int channel_failed;
extern void storage_checkpoint(int waiting);
static uint8_t read_status(void) { return in8(STATUS); }

static void delay400(void) {
    for (int i=0; i<4; ++i) (void)in8(ALT);
}
static int wait_ready(int data, int check_error, const char* phase) {
    AtaWait w;
    int rc=ata_poll_scheduled(&w,data,check_error,read_status,hal_clock_now,storage_checkpoint);
    trace_wait(phase,w.status,(!(w.status&ATA_BUSY) && (w.status&ATA_ERR))?in8(0x1f1):0,
               w.polls,hal_clock_now()-w.start,rc);
    if (rc==ATA_TIMEOUT || rc==ATA_NO_CLOCK) {
        // The outstanding command may still be active on the shared bus.
        // Never switch drives or retry a write in this state.
        channel_failed=1;
        serial(rc==ATA_TIMEOUT?"IDE timeout\r\n":"IDE clock stopped\r\n");
    }
    return rc;
}
static int select_drive(const Ata* a, uint32_t lba) {
    if (channel_failed) return -1;
    out8(DRIVE,(uint8_t)(0xe0 | (a->unit<<4) | (lba>>24)));
    delay400();
    return wait_ready(0,0,"select");
}
static int identify(BlockDevice* dev) {
    Ata* a=dev->context;
    a->online=0;
    trace_command(a->unit,0xec,0,1,0);
    out8(ALT,2); // nIEN, polling only
    if (select_drive(a,0)) return -1;
    out8(COUNT,0); out8(LBA0,0); out8(LBA1,0); out8(LBA2,0);
    out8(CMD,0xec);
    delay400();
    if (wait_ready(1,1,"DRQ")) return -1;
    uint16_t words[256];
    for (int i=0; i<256; ++i) words[i]=in16(DATA);
    delay400();
    if (wait_ready(0,1,"end") || !(words[49] & (1<<9))) return -1;
    // LBA28 only. Never wrap a larger address onto low sectors.
    uint32_t sectors=words[60] | ((uint32_t)words[61]<<16);
    if (!sectors || sectors>0x10000000u) return -1;
    if ((words[106]&0xd000)==0x5000 && (words[117]!=256 || words[118])) return -1;
    dev->sectors=sectors;
    a->online=1;
    return 0;
}
static unsigned status(void* ctx) {
    return !channel_failed && ((Ata*)ctx)->online ? 0 : BLOCK_OFFLINE;
}
static int transfer(Ata* a, Sector start, uint32_t n, uint8_t* in, const uint8_t* out) {
    if (!a->online || start>=0x10000000u || n>0x10000000u-start) return -1;
    for (uint32_t lba=(uint32_t)start; n; ++lba, --n) {
        trace_command(a->unit,out?0x30:0x20,lba,n+lba-(unsigned)start,lba-(unsigned)start);
        if (select_drive(a,lba)) return -1;
        out8(COUNT,1);
        out8(LBA0,(uint8_t)lba);
        out8(LBA1,(uint8_t)(lba>>8));
        out8(LBA2,(uint8_t)(lba>>16));
        out8(CMD,out ? 0x30 : 0x20);
        delay400();
        if (wait_ready(1,1,"DRQ")) return -1;
        for (int j=0; j<256; ++j) {
            if (out) {
                out16(DATA,(uint16_t)(out[0] | (out[1]<<8)));
                out+=2;
            } else {
                uint16_t w=in16(DATA);
                *in++=(uint8_t)w;
                *in++=(uint8_t)(w>>8);
            }
        }
        delay400();
        trace_io("PIO",a->unit,0,512,512);
        if (wait_ready(0,1,"end")) return -1;
        // The previous command is fully acknowledged. The owning file
        // transaction retains exclusive access across a scheduler handoff.
        storage_checkpoint(0);
    }
    return 0;
}
static int read_sectors(void* ctx, Sector lba, uint32_t n, uint8_t* buf) {
    return transfer(ctx,lba,n,buf,0);
}
static int write_sectors(void* ctx, Sector lba, uint32_t n, const uint8_t* buf) {
    return transfer(ctx,lba,n,0,buf);
}
static int flush(void* ctx) {
    trace_command(((Ata*)ctx)->unit,0xe7,0,0,0);
    if (select_drive(ctx,0)) return -1;
    out8(CMD,0xe7);
    delay400();
    return wait_ready(0,1,"flush");
}
BlockDevice* ide_device(unsigned i) {
    static Ata disks[2]={{0,0},{1,0}};
    static BlockDevice dev[2];
    if(i>=2)return 0;
    if(!dev[i].context){
        dev[i].context=&disks[i];
        dev[i].sector_size=BLOCK_SIZE;
        dev[i].initialize=identify;
        dev[i].status=status;
        dev[i].read=read_sectors;
        dev[i].write=write_sectors;
        dev[i].sync=flush;
    }
    return &dev[i];
}
int ide_info(unsigned unit,BlockInfo* out){
    BlockDevice* d=ide_device(unit);
    if(!d||!out||!d->sectors)return 0;
    out->sectors=d->sectors;out->sector_size=d->sector_size;
    out->flags=d->status(d->context);out->ready=!(out->flags&BLOCK_OFFLINE);return 1;
}
