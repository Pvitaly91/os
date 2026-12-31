#include "storage/block.h"
#include <cstdlib>
#include <cstring>
#include <mutex>
#include "ff.h"
#include "diskio.h"
#undef isnan
#undef isinf
namespace {
std::mutex lock;
unsigned budget=4,allocs=0,reads=0,writes=0;
bool fail=false;
uint8_t media[64*512];
void* alloc(){auto* p=std::malloc(4096);if(p)++allocs;return p;}
void release(void* p){--allocs;std::free(p);}
int init(BlockDevice*){return 0;}
unsigned status(void*){return 0;}
int rd(void*,Sector s,uint32_t n,uint8_t* b){++reads;memcpy(b,media+s*512,n*512);return 0;}
int wr(void*,Sector s,uint32_t n,const uint8_t* b){++writes;memcpy(media+s*512,b,n*512);return fail?-1:0;}
int sync(void*){return 0;}
}
int main(){
    BlockDevice d{nullptr,512,64,init,status,rd,wr,sync};
    BlockCacheHooks h{alloc,release,[](){return budget;},[]()->uint32_t{lock.lock();return 0;},[](uint32_t){lock.unlock();}};
    block_cache_init(&h);
    for(unsigned i=0;i<sizeof media;++i)media[i]=uint8_t(i*13+(i>>9));
    if(block_bind(0,&d)||block_bind_partition(1,&d,8,32,0)||disk_initialize(0)||disk_initialize(1))return 1;
    reads=0; // optional journal footer probes precede cache measurement
    block_cache_warm(0,1);block_cache_warm(1,1);
    uint8_t original[4096],copy[4096],data[512];
    if(disk_read(0,original,8,8)||disk_read(1,copy,0,8)||reads!=1||memcmp(original,copy,4096))return 2;
    Sector ls[8]={0,1,2,3,4,5,6,7};BlockSnapshot a{},b{};
    if(!block_cache_pin(1,ls,8,0,4096,&a)||!block_cache_pin(1,ls,8,17,4079,&b))return 3;
    memset(data,0xdd,512);
    if(disk_write(1,data,0,1)||writes!=1)return 4;
    block_cache_copy(&a,copy);if(memcmp(copy,original,4096))return 5;
    block_cache_copy(&b,copy);if(memcmp(copy,original+17,4079))return 6;
    BlockSnapshot miss{};if(block_cache_pin(1,ls,8,0,4096,&miss))return 7;
    if(disk_read(0,copy,8,8)||reads!=2||memcmp(copy,data,512))return 8;
    block_cache_unpin(&a);block_cache_unpin(&b);
    if(allocs!=1)return 9;
    fail=true;memset(data,0x81,512);
    if(disk_write(0,data,8,1)!=RES_ERROR||block_cache_pin(1,ls,8,0,4096,&miss))return 10;
    fail=false;if(disk_read(0,copy,8,8)||reads!=3||memcmp(copy,data,512))return 11;
    if(!block_cache_pin(1,ls,8,0,4096,&a))return 12;
    block_detach(1);block_cache_trim(0);if(allocs!=1)return 13;
    block_cache_copy(&a,copy);if(memcmp(copy,data,512))return 14;
    block_cache_unpin(&a);if(allocs)return 15;
    budget=1;if(disk_read(0,copy,16,8)||disk_read(0,copy,24,8)||allocs!=1)return 16;
    budget=0;if(disk_read(0,copy,32,8)||allocs)return 17;
    // Scoped write-back: data is queued, metadata is an ordered barrier,
    // and a failed drain cannot be reported as successful or leak a page.
    budget=4;block_cache_warm(0,0);if(block_configure_domain(0,0,1))return 18;
    const unsigned before=writes;
    block_writeback_begin(0);
    memset(data,0x37,512);
    if(disk_write_data(0,data,40,1)||disk_write_data(0,data,41,1)||writes!=before||allocs!=1)return 19;
    if(disk_write(0,data,42,1)||writes!=before+2||memcmp(media+40*512,data,512)||memcmp(media+41*512,data,512))return 20;
    if(disk_write_data(0,data,43,1)||block_writeback_end(0,1)||writes!=before+3||allocs)return 21;
    block_writeback_begin(0);if(disk_write_data(0,data,44,1))return 22;
    fail=true;if(!block_writeback_end(0,1)||allocs)return 23;fail=false;
    block_writeback_begin(0);if(disk_write_data(0,data,45,1)||block_writeback_end(0,0)||writes!=before+4||allocs)return 24;
    BlockWritebackStats wb{};block_writeback_stats(&wb);
    if(wb.queued!=5||wb.flushes!=2||wb.failed!=1||wb.active)return 25;
    block_detach(0);BlockCacheStats s{};block_cache_stats(&s);
    return s.pages||s.pinned||s.snapshots!=3||!s.hits||!s.evictions||!s.invalidations?26:0;
}
