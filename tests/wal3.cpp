#include "storage/block.h"
#include "storage/metadata_lock.h"
#include <atomic>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "ff.h"
#include "diskio.h"

#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
namespace {
constexpr unsigned L=1400,S=L+BLOCK_WAL3_TAIL;
uint8_t working[S*512],durable[S*512],baseline[S*512],a[512],b[512],readback[512];
unsigned calls,failAt,flags;
int init(BlockDevice*){return 0;}
unsigned status(void*){return flags;}
int rd(void*,Sector s,uint32_t n,uint8_t* p){if(s>=S||n>S-s)return -1;memcpy(p,working+s*512,n*512);return 0;}
int wr(void*,Sector s,uint32_t n,const uint8_t* p){if(s>=S||n>S-s)return -1;if(++calls==failAt){memcpy(working+s*512,p,256);return -1;}memcpy(working+s*512,p,n*512);return 0;}
int sync(void*){if(++calls==failAt)return -1;memcpy(durable,working,sizeof working);return 0;}
BlockDevice dev{nullptr,512,S,init,status,rd,wr,sync};
bool zero(const uint8_t* p){for(unsigned i=0;i<512;++i)if(p[i])return false;return true;}
void reboot(){block_detach(0);memcpy(working,durable,sizeof working);calls=failAt=0;CHECK(!block_bind(0,&dev));}
void reset(){memcpy(durable,baseline,sizeof durable);reboot();CHECK(!disk_initialize(0));}
void pair(BlockTransaction& x,BlockTransaction& y){
    CHECK(!block_tx_begin(0,&x)&&!block_tx_begin(0,&y));
    CHECK(!block_tx_stage(&x,10,1,a)&&!block_tx_stage(&x,11,1,a));
    CHECK(!block_tx_stage(&y,20,1,b)&&!block_tx_stage(&y,21,1,b));
}
std::mutex domain,table;
uint32_t enter(){table.lock();return 0;}
void leave(uint32_t){table.unlock();}
}
int main(){
    metadata_lock_init(enter,leave);
    working[510]=0x55;working[511]=0xaa;working[12]=2;working[32]=(uint8_t)L;working[33]=(uint8_t)(L>>8);memcpy(working+82,"FAT32   ",8);
    CHECK(!block_wal3_provision(&dev));memcpy(baseline,durable,sizeof baseline);memset(a,0x53,512);memset(b,0xa7,512);
    reset();LBA_t capacity=0;CHECK(!disk_ioctl(0,GET_SECTOR_COUNT,&capacity)&&capacity==L);
    BlockTransaction x{},y{},z{};pair(x,y);CHECK(!block_tx_begin(0,&z));
    CHECK(!block_tx_read(&x,10,1,readback)&&!memcmp(readback,a,512));
    CHECK(!disk_read(0,readback,10,1)&&zero(readback));
    CHECK(block_tx_read(&z,10,1,readback)==BLOCK_TX_CONFLICT);
    CHECK(block_tx_end(&z,1)==BLOCK_TX_ERROR&&!z.token);
    CHECK(!block_tx_reserve(&x,100,10)&&!block_tx_reserve(&y,110,10));
    CHECK(!block_tx_begin(0,&z)&&block_tx_reserve(&z,109,2)==BLOCK_TX_CONFLICT&&!block_tx_end(&z,0));
    CHECK(block_metadata_begin(0)==-1&&disk_write(0,b,12,1)==RES_ERROR&&disk_write_data(0,b,12,1)==RES_ERROR);
    CHECK(!block_tx_end(&x,1)&&!block_tx_end(&y,1));
    BlockTransactionStats stats{};block_tx_stats(&stats);CHECK(stats.pending==2&&!stats.active&&stats.peak>=3);
    CHECK(zero(working+10*512)&&zero(working+20*512));
    CHECK(!disk_read(0,readback,20,1)&&!memcmp(readback,b,512));
    reboot();CHECK(!disk_initialize(0));CHECK(!memcmp(working+10*512,a,512)&&!memcmp(working+20*512,b,512));
    CHECK(!block_metadata_pending(0));

    // Shared read claims, upgrade conflict and abort release.
    reset();CHECK(!block_tx_begin(0,&x)&&!block_tx_begin(0,&y));
    CHECK(!block_tx_read(&x,50,1,readback)&&!block_tx_read(&y,50,1,readback));
    CHECK(block_tx_stage(&x,50,1,a)==BLOCK_TX_CONFLICT&&!block_tx_end(&x,0));
    CHECK(!block_tx_stage(&y,50,1,b)&&!block_tx_end(&y,1));CHECK(!block_metadata_flush(0));
    CHECK(!memcmp(working+50*512,b,512));
    BlockTransaction all[BLOCK_WAL3_BANKS]{};for(auto& t:all)CHECK(!block_tx_begin(0,&t));
    CHECK(block_tx_begin(0,&z)==BLOCK_TX_FULL);BlockTransaction stale=all[0];
    for(auto& t:all)CHECK(!block_tx_end(&t,0));CHECK(!block_tx_begin(0,&z));
    CHECK(block_tx_stage(&stale,60,1,a)==BLOCK_TX_ERROR);CHECK(!block_tx_end(&z,0));
    // On detach an old handle cannot operate on a newly bound volume.
    CHECK(!block_tx_begin(0,&x));stale=x;reboot();CHECK(!disk_initialize(0));x={};
    CHECK(!block_tx_begin(0,&x)&&block_tx_stage(&stale,60,1,a)==BLOCK_TX_ERROR&&!block_tx_end(&x,0));
    // Capacity failure after staging a prefix must never publish that prefix.
    reset();static uint8_t large[(BLOCK_WAL2_MAX+1)*512];memset(large,0x39,sizeof large);
    CHECK(!block_tx_begin(0,&x));CHECK(block_tx_stage(&x,100,BLOCK_WAL2_MAX+1,large)==BLOCK_TX_FULL);
    CHECK(block_tx_end(&x,1)==BLOCK_TX_ERROR&&!x.token);CHECK(!block_metadata_pending(0));
    for(unsigned i=100;i<100+BLOCK_WAL2_MAX+1;++i)CHECK(zero(working+i*512));

    // A failed publication quarantines the block adapter but must not
    // invalidate a different owner's live bank through lazy reinitialization.
    reset();pair(x,y);calls=0;failAt=1;
    CHECK(block_tx_end(&x,1)==BLOCK_TX_RECOVERY&&!x.token);
    failAt=0;CHECK(block_tx_preparing(0));
    CHECK(disk_initialize(0)&STA_NOINIT);
    block_tx_stats(&stats);CHECK(stats.active==1&&y.token);
    CHECK(!block_tx_end(&y,0)&&!block_tx_preparing(0));
    CHECK(!disk_initialize(0)&&zero(working+10*512)&&zero(working+20*512));

    // Inject torn write / sync failures at every publication and replay
    // boundary with A already durable and B still privately staged.
    for(unsigned fault=1;fault<=13;++fault){
        reset();pair(x,y);CHECK(!block_tx_end(&x,1));calls=0;failAt=fault;
        int result=block_tx_end(&y,1);if(!result)block_metadata_flush(0);
        // Simulate a torn home sector reaching stable media before the sync.
        if(fault==4||fault==5)memcpy(durable+(fault==4?10:11)*512,working+(fault==4?10:11)*512,256);
        if(fault==9||fault==10)memcpy(durable+(fault==9?20:21)*512,working+(fault==9?20:21)*512,256);
        reboot();CHECK(!disk_initialize(0));
        CHECK(!memcmp(working+10*512,a,512)&&!memcmp(working+11*512,a,512));
        CHECK(fault<=3?(zero(working+20*512)&&zero(working+21*512)):(!memcmp(working+20*512,b,512)&&!memcmp(working+21*512,b,512)));
        for(unsigned i=0;i<BLOCK_WAL3_BANKS;++i)CHECK(zero(working+(L+i*BLOCK_WAL3_BANK)*512));
    }
    // A later corrupt record must prevent ALL replay, including valid A.
    reset();pair(x,y);CHECK(!block_tx_end(&x,1)&&!block_tx_end(&y,1));
    const unsigned corrupt=(L+BLOCK_WAL3_BANK+1+BLOCK_WAL2_MAP)*512;
    durable[corrupt]^=1;reboot();CHECK(disk_initialize(0)&STA_NOINIT);CHECK(zero(working+10*512));
    durable[corrupt]^=1;reboot();flags=BLOCK_READ_ONLY;CHECK(disk_initialize(0)&STA_NOINIT);flags=0;reboot();CHECK(!disk_initialize(0));

    // Real independent workers release the physical gate between calls.
    // Both scopes remain active concurrently, but physical I/O is serialized.
    reset();std::atomic<unsigned> prepared{0};
    auto worker=[&](unsigned n){BlockTransaction tx{};{
        std::lock_guard<std::mutex> g(domain);CHECK(!block_tx_begin(0,&tx));CHECK(!block_tx_reserve(&tx,200+n*10,10));
        CHECK(!block_tx_stage(&tx,100+n,1,n?b:a));}++prepared;
        while(prepared.load()!=2)std::this_thread::yield();
        {std::lock_guard<std::mutex> g(domain);CHECK(!block_tx_end(&tx,1));}};
    std::thread one(worker,0),two(worker,1);one.join();two.join();block_tx_stats(&stats);CHECK(stats.pending==2&&!stats.active);
    CHECK(!block_metadata_flush(0));CHECK(!memcmp(working+100*512,a,512)&&!memcmp(working+101*512,b,512));
    block_detach(0);block_tx_stats(&stats);MetadataLockStats locks{};metadata_lock_stats(&locks);
    CHECK(!stats.active&&!stats.pending&&!locks.active&&!locks.invalid&&stats.conflicts>=3&&stats.full>=2);
    std::printf("PASS WAL3: isolated banks, claims, 13 fault boundaries, two worker transactions, peak=%u\n",stats.peak);
}
