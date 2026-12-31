#include "storage/block.h"
#include "ff.h"
#include "diskio.h"
#include <cstring>
#include <cstdio>
namespace {
constexpr unsigned S=128,L=S-BLOCK_WAL_TAIL;
uint8_t working[S*512],durable[S*512],baseline[S*512],data[9*512];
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
void restart(){block_detach(0);memcpy(working,durable,sizeof working);calls=failAt=0;block_bind(0,&dev);}
bool zero(const uint8_t* p,unsigned n){for(unsigned i=0;i<n;++i)if(p[i])return false;return true;}
}
int main(){
    working[510]=0x55;working[511]=0xaa;working[12]=2;working[32]=L;memcpy(working+82,"FAT32   ",8);
    if(block_wal_provision(&dev))return 1;
    memcpy(baseline,durable,sizeof baseline);memset(data,0x6a,sizeof data);
    // 4 ordered writes and 4 syncs. Crash before every I/O, plus success.
    for(unsigned fault=1;fault<=9;++fault){
        memcpy(durable,baseline,sizeof durable);restart();
        if(disk_initialize(0))return 2;
        LBA_t capacity=0;if(disk_ioctl(0,GET_SECTOR_COUNT,&capacity)||capacity!=L)return 3;
        if(disk_write(0,data,L,1)!=RES_PARERR)return 4;
        calls=0;failAt=fault;
        const auto r=disk_write(0,data,12,8);
        if(fault<=8?(r!=RES_ERROR||!(disk_status(0)&STA_NOINIT)):r!=RES_OK)return 5;
        // Model a target sector that reached persistent media only partially.
        if(fault==5)memcpy(durable+12*512,working+12*512,256);
        restart();if(disk_initialize(0))return 6;
        // The record becomes durable after step 4. No target writes before it.
        if(fault<=4?!zero(working+12*512,4096):memcmp(working+12*512,data,4096)!=0)return 7;
        if(!zero(working+L*512,512))return 8;
    }
    // Multi-chunk calls and ordinary data writes: only metadata route logs.
    restart();if(disk_initialize(0)||disk_write(0,data,22,9))return 9;
    if(memcmp(durable+22*512,data,sizeof data))return 10;
    calls=0;if(disk_write_data(0,data,40,1)||calls!=1||!zero(durable+40*512,512))return 11;
    if(disk_ioctl(0,CTRL_SYNC,nullptr)||memcmp(durable+40*512,data,512))return 12;
    // A corrupted committed payload must never be replayed.
    calls=0;failAt=5;if(disk_write(0,data,51,1)!=RES_ERROR)return 13;
    durable[(L+1)*512]^=1;restart();
    if(!(disk_initialize(0)&STA_NOINIT)||!zero(working+51*512,512))return 14;
    // Read-only mount cannot clear a pending record.
    durable[(L+1)*512]^=1;restart();flags=BLOCK_READ_ONLY;
    if(!(disk_initialize(0)&STA_NOINIT))return 15;
    flags=0;restart();if(disk_initialize(0)||memcmp(working+51*512,data,512))return 16;
    // Unmarked legacy media retains the complete capacity and basic I/O.
    block_detach(0);memset(working,0,sizeof working);
    if(block_bind(0,&dev)||disk_initialize(0))return 17;
    LBA_t capacity=0;if(disk_ioctl(0,GET_SECTOR_COUNT,&capacity)||capacity!=S)return 18;
    block_detach(0);
    std::puts("PASS sector WAL: 8 fault boundaries, replay, corrupt record, read-only and legacy");
}
