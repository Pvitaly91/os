#include "storage/block_io.h"
#include "ff.h"
#include "diskio.h"
#undef isnan
#undef isinf
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
namespace {
std::mutex queueLock;
uint32_t lock(){queueLock.lock();return 0;}
void unlock(uint32_t){queueLock.unlock();}
std::atomic<unsigned> dispatches{0};
int dispatch(unsigned,void(*run)(void*),void* context){
    ++dispatches;std::thread worker(run,context);worker.join();return 1;
}
void wait(int){std::this_thread::yield();}
struct Disk {
    uint8_t bytes[128*512]{};
    std::vector<char> order;
    unsigned flags=0;bool fail=false;
    std::mutex mutex;std::condition_variable cv;
    bool paused=false,started=false,resume=false;
    BlockDevice dev{this,512,128,init,status,read,write,flush};
    static int init(BlockDevice*){return 0;}
    static unsigned status(void* p){return static_cast<Disk*>(p)->flags;}
    static int read(void* p,Sector first,uint32_t n,uint8_t* out){
        auto& d=*static_cast<Disk*>(p);
        std::unique_lock<std::mutex> guard(d.mutex);d.order.push_back('R');
        if(d.paused){d.started=true;d.cv.notify_all();d.cv.wait(guard,[&]{return d.resume;});}
        if(d.fail)return -1;
        memcpy(out,d.bytes+first*512,n*512);return 0;
    }
    static int write(void* p,Sector first,uint32_t n,const uint8_t* in){
        auto& d=*static_cast<Disk*>(p);std::lock_guard<std::mutex> guard(d.mutex);d.order.push_back('W');
        if(d.fail)return -1;memcpy(d.bytes+first*512,in,n*512);return 0;
    }
    static int flush(void* p){
        auto& d=*static_cast<Disk*>(p);std::lock_guard<std::mutex> guard(d.mutex);d.order.push_back('F');
        return d.fail?-1:0;
    }
};
void reap(BlockIoRequest& r,int expected){int rc=99;CHECK(!block_io_reap(&r,&rc)&&rc==expected);CHECK(block_io_poll(&r)==BLOCK_IO_IDLE);}
}
int main(){
    const BlockIoHooks hooks{lock,unlock,dispatch,wait};block_io_init(&hooks);
    Disk a,b;BlockIoRequest w{},f{},r{},other{},cancel{};uint8_t in[512],out[512]{},out2[512]{};
    memset(in,0x5a,sizeof in);
    CHECK(!block_io_submit(&w,1,&a.dev,BLOCK_IO_WRITE,2,1,nullptr,in));
    CHECK(!block_io_submit(&f,1,&a.dev,BLOCK_IO_FLUSH,0,0,nullptr,nullptr));
    CHECK(!block_io_submit(&r,1,&a.dev,BLOCK_IO_READ,2,1,out,nullptr));
    CHECK(!block_io_submit(&cancel,1,&a.dev,BLOCK_IO_WRITE,3,1,nullptr,in));
    CHECK(a.order.empty()&&block_io_poll(&r)==BLOCK_IO_QUEUED);
    CHECK(block_io_submit(&w,1,&a.dev,BLOCK_IO_WRITE,2,1,nullptr,in));
    CHECK(!block_io_cancel(&cancel));reap(cancel,-1);
    CHECK(!block_io_submit(&cancel,1,&a.dev,BLOCK_IO_READ,3,1,out2,nullptr));
    for(unsigned i=0;i<4;++i)CHECK(block_io_service(1));
    CHECK((a.order==std::vector<char>{'W','F','R','R'}));
    CHECK(!memcmp(in,out,512)&&out2[0]==0);
    reap(w,0);reap(f,0);reap(r,0);reap(cancel,0);
    CHECK(!block_io_service(1));
    CHECK(block_io_submit(&w,32,&a.dev,BLOCK_IO_READ,0,1,out,nullptr));
    CHECK(block_io_submit(&w,1,&a.dev,BLOCK_IO_READ,127,2,out,nullptr));
    CHECK(block_io_submit(&w,1,&a.dev,BLOCK_IO_READ,0,1,nullptr,nullptr));

    // A stalled driver must not hold the queue lock or prevent another
    // controller domain completing. Same-domain work cannot leapfrog it.
    a.paused=true;
    CHECK(!block_io_submit(&r,1,&a.dev,BLOCK_IO_READ,2,1,out,nullptr));
    std::thread active([]{CHECK(block_io_service(1));});
    {
        std::unique_lock<std::mutex> guard(a.mutex);
        CHECK(a.cv.wait_for(guard,std::chrono::seconds(5),[&]{return a.started;}));
    }
    CHECK(block_io_poll(&r)==BLOCK_IO_ACTIVE&&block_io_cancel(&r));
    CHECK(!block_io_submit(&f,1,&a.dev,BLOCK_IO_FLUSH,0,0,nullptr,nullptr));
    CHECK(!block_io_service(1));
    CHECK(!block_io_submit(&other,2,&b.dev,BLOCK_IO_WRITE,4,1,nullptr,in));
    CHECK(block_io_service(2));reap(other,0);
    CHECK(block_io_poll(&f)==BLOCK_IO_QUEUED);
    {std::lock_guard<std::mutex> guard(a.mutex);a.resume=true;a.cv.notify_all();}
    active.join();reap(r,0);CHECK(block_io_service(1));reap(f,0);a.paused=false;

    // Intrusive queue: no 16/24-request cap and no per-request heap overhead.
    BlockIoRequest many[128]{};
    for(auto& q:many)CHECK(!block_io_submit(&q,2,&b.dev,BLOCK_IO_FLUSH,0,0,nullptr,nullptr));
    for(unsigned i=1;i<128;i+=2){CHECK(!block_io_cancel(&many[i]));reap(many[i],-1);}
    for(unsigned i=0;i<128;i+=2){CHECK(block_io_service(2));reap(many[i],0);}
    // A remote-safe request must never offload an unrelated device sharing
    // its physical domain. Earlier queued work runs first on the owner.
    const auto priorDispatch=dispatches.load();
    CHECK(!block_io_submit(&r,2,&a.dev,BLOCK_IO_READ,2,1,out,nullptr));
    CHECK(!block_io_execute(2,1,&b.dev,BLOCK_IO_FLUSH,0,0,nullptr,nullptr));
    CHECK(dispatches.load()==priorDispatch+1);reap(r,0);
    b.fail=true;CHECK(block_io_execute(2,0,&b.dev,BLOCK_IO_FLUSH,0,0,nullptr,nullptr));b.fail=false;
    b.flags=BLOCK_OFFLINE;CHECK(block_io_execute(2,0,&b.dev,BLOCK_IO_READ,0,1,out,nullptr));
    b.flags=BLOCK_READ_ONLY;CHECK(block_io_execute(2,0,&b.dev,BLOCK_IO_WRITE,0,1,nullptr,in));b.flags=0;

    // Mounted adapter uses the same queue for FatFs, WAL and flush.
    CHECK(!block_bind(0,&a.dev)&&!block_configure_domain(0,1,1)&&!disk_initialize(0));
    CHECK(!disk_write(0,in,6,1)&&!disk_ioctl(0,CTRL_SYNC,nullptr));
    CHECK(!disk_read(0,out,6,1)&&!memcmp(in,out,512));
    block_detach(0);CHECK(!block_bind(0,&b.dev)&&!disk_initialize(0));
    CHECK(!disk_read(0,out,6,1)&&out[0]==0);block_detach(0);
    BlockIoStats stats{};block_io_stats(&stats);
    CHECK(stats.peakQueued>=128&&stats.peakActive>=2&&stats.dispatched>=1&&dispatches>=1);
    CHECK(stats.failed==3&&!stats.active&&!stats.queued&&stats.submitted==stats.completed+stats.cancelled);
    std::puts("Async block I/O: FIFO, barriers, cancellation, parallel domains, errors, adapter PASS");
}
