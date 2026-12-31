#include "storage/block.h"
#include "storage/metadata_lock.h"
#include "ff.h"
#include "diskio.h"
#include <cstdio>
#include <cstring>

namespace {
constexpr unsigned L=1200,S=L+BLOCK_WAL2_TAIL;
uint8_t working[S*512],durable[S*512],baseline[S*512],data[(BLOCK_WAL2_MAX+1)*512];
unsigned calls,failAt,flags;
int init(BlockDevice*){return 0;}
unsigned status(void*){return flags;}
int rd(void*,Sector s,uint32_t n,uint8_t* p){if(s>=S||n>S-s)return -1;memcpy(p,working+s*512,n*512);return 0;}
int wr(void*,Sector s,uint32_t n,const uint8_t* p){
    if(s>=S||n>S-s)return -1;
    if(++calls==failAt){memcpy(working+s*512,p,256);return -1;}
    memcpy(working+s*512,p,n*512);return 0;
}
int sync(void*){if(++calls==failAt)return -1;memcpy(durable,working,sizeof working);return 0;}
BlockDevice dev{nullptr,512,S,init,status,rd,wr,sync};
void reboot(){block_detach(0);memcpy(working,durable,sizeof working);calls=failAt=0;block_bind(0,&dev);}
void reset(){memcpy(durable,baseline,sizeof durable);reboot();}
bool zero(const uint8_t* p,unsigned n){for(unsigned i=0;i<n;++i)if(p[i])return false;return true;}
bool newPair(){return !memcmp(working+10*512,data,512)&&!memcmp(working+110*512,data+512,512);}
bool oldPair(){return zero(working+10*512,512)&&zero(working+110*512,512);}
int batch(){
    if(block_metadata_begin(0)!=1)return -1;
    if(disk_write(0,data,10,1)||disk_write(0,data+512,110,1))return -1;
    return block_metadata_end(0,1);
}
}
int main(){
    working[510]=0x55;working[511]=0xaa;working[12]=2;
    working[32]=(uint8_t)L;working[33]=(uint8_t)(L>>8);memcpy(working+82,"FAT32   ",8);
    if(block_wal2_provision(&dev))return 1;
    memcpy(baseline,durable,sizeof baseline);memset(data,0x53,sizeof data);memset(data+512,0xa7,512);
    // Seven publication I/Os: payload/map pairs, staging sync, header, sync.
    // Followed by two home writes, target sync, clear, sync.
    for(unsigned fault=1;fault<=13;++fault){
        reset();if(disk_initialize(0))return 2;
        LBA_t capacity=0;if(disk_ioctl(0,GET_SECTOR_COUNT,&capacity)||capacity!=L)return 3;
        calls=0;failAt=fault;
        const auto result=batch();
        if(!result)block_metadata_flush(0);
        // Simulate torn home writes reaching persistent media ahead of sync.
        if(fault==8||fault==9)memcpy(durable+(fault==8?10:110)*512,working+(fault==8?10:110)*512,256);
        reboot();if(disk_initialize(0))return 4;
        if(fault<=7?!oldPair():!newPair()){std::printf("fault %u\n",fault);return 5;}
        if(!zero(working+L*512,512))return 6;
    }
    reset();if(disk_initialize(0)||block_metadata_begin(0)!=1)return 7;
    MetadataLease other{},conflict{};
    if(metadata_lock_try(0,0,META_JOURNAL,&conflict)!=0||
       metadata_lock_try(0,0,META_DIRECTORY,&other)!=1||metadata_lock_release(&other)||
       block_metadata_flush(0)!=-1)return 17;
    uint8_t buf[512];
    // Repeated sector modifications collapse to the latest value; staged sync
    // does not publish. Abort leaves both home sectors unchanged.
    if(disk_write(0,data+512,10,1)||disk_write(0,data,10,1)||
       disk_ioctl(0,CTRL_SYNC,nullptr)||disk_read(0,buf,10,1)||memcmp(buf,data,512)||
       !oldPair()||!zero(durable+L*512,512)||block_metadata_end(0,0))return 8;
    if(metadata_lock_try(0,0,META_JOURNAL,&other)!=1||block_metadata_begin(0)!=-1||
       metadata_lock_release(&other))return 18;
    if(!oldPair()||batch()||!block_metadata_pending(0)||!oldPair()||
       disk_read(0,buf,110,1)||memcmp(buf,data+512,512))return 9;
    reboot();if(disk_initialize(0)||!newPair()||block_metadata_pending(0))return 10;
    // Corrupt a later payload: validation must precede *all* target writes.
    reset();if(disk_initialize(0)||batch())return 11;
    durable[(L+1+BLOCK_WAL2_MAP+1)*512]^=1;
    reboot();if(!(disk_initialize(0)&STA_NOINIT)||!oldPair())return 12;
    durable[(L+1+BLOCK_WAL2_MAP+1)*512]^=1;
    reboot();flags=BLOCK_READ_ONLY;if(!(disk_initialize(0)&STA_NOINIT))return 13;
    flags=0;reboot();if(disk_initialize(0)||!newPair())return 14;
    reset();if(disk_initialize(0)||block_metadata_begin(0)!=1)return 15;
    // Overflow is an explicit rejection, never a partially published batch.
    if(disk_write(0,data,1,BLOCK_WAL2_MAX+1)!=RES_ERROR||block_metadata_end(0,0)||
       !zero(working+512,(BLOCK_WAL2_MAX+1)*512)||!zero(durable+L*512,512))return 16;
    block_detach(0);MetadataLockStats stats{};metadata_lock_stats(&stats);
    if(stats.active||stats.invalid||stats.conflicts<3)return 19;
    std::puts("PASS WAL2 non-adjacent atomicity, fault boundaries, overlay, abort, corruption, overflow, journal leases");
}
