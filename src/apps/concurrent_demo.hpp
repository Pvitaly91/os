#pragma once
#include "apps/system_library.hpp"

namespace os::concurrent_demo {
using namespace user;
constexpr uint32_t Start=6,Started=7,Done=8,Echo=9,EchoReply=10,Finish=11,Reopen=12,Reopened=13;
constexpr unsigned Iterations=512,Requests=32,SharedBytes=5*sizeof(uint32_t);
struct Args {uint32_t shared,mutex,event,sem,cycle;};
// Two processes run this against the same physical shared page. Every
// increment is protected by the public mutex; no private kernel hooks.
inline bool exercise(const Args& a,const SharedView& v,bool client,uint32_t other){
    auto* counter=reinterpret_cast<volatile uint32_t*>(v.address);
    const auto self=current();
    system::Api api{};if(openSystem(api)!=Ok)return false;
    if(!client&&api.sharedGrant(a.shared,self,0)!=Denied)return false;
    const auto localMutex=api.syncCreate(Mutex,0,1),localSem=api.syncCreate(Semaphore,1,1),localEvent=api.syncCreate(ManualEvent,0,1);
    if(localMutex.status!=Ok||localSem.status!=Ok||localEvent.status!=Ok||
       api.syncWait(localMutex.value,0x80000000u)!=BadArgument||api.syncWait(0,0x80000000u)!=NoPeer)return false;
    const auto queued=[&](uint32_t h){SyncRecord s{};const auto start=ticks();
        while(api.syncInfo(h,&s)==Ok&&!s.waiters){if(uint32_t(ticks()-start)>300||!yield())return false;}
        return s.waiters!=0;};
    // Force genuine queued event/semaphore handoffs, not just ready waits.
    for(unsigned n=0;n<8;++n){
        if(client){if(api.syncWait(a.event,300)!=Ok||!queued(a.sem)||api.syncSignal(a.sem,1)!=Ok)return false;}
        else{if(!queued(a.event)||api.syncSignal(a.event,1)!=Ok||api.syncWait(a.sem,300)!=Ok)return false;}
    }
    // A reciprocal mutex wait with a bounded deadline must recover rather
    // than deadlock the scheduler. Each participant holds a separate mutex.
    const auto own=client?a.mutex:a.cycle,foreign=client?a.cycle:a.mutex;
    const unsigned here=client?3:4,there=client?4:3;
    if(api.syncWait(own,300)!=Ok||api.syncWait(own,0)!=Busy)return false;
    counter[here]=1;const auto cycleStart=ticks();
    while(!counter[there]){if(uint32_t(ticks()-cycleStart)>300||!yield())return false;}
    const auto cycleResult=api.syncWait(foreign,5);
    if(cycleResult!=Ok&&cycleResult!=Timeout)return false;
    if(cycleResult==Ok&&api.syncSignal(foreign,1)!=Ok)return false;
    if(api.syncSignal(own,1)!=Ok)return false;
    counter[here]=cycleResult==Timeout?2:3;
    while(counter[there]<2){if(uint32_t(ticks()-cycleStart)>300||!yield())return false;}
    if(counter[here]!=2&&counter[there]!=2)return false;
    for(unsigned i=0;i<Iterations;++i){
        SharedRecord shared{};SyncRecord sync{};MemoryDetails memory{};
        if(sharedInfo(a.shared,shared)!=Ok||shared.address!=v.address||shared.mapped!=SharedReadWrite||
           syncInfo(a.mutex,sync)!=Ok||sync.kind!=Mutex||!memoryDetails(memory)||!memory.managedPages||
           memory.freePages>memory.managedPages)return false;
        if(client){
            FileWatchResult watch{};
            if(fileWatch(0,FileWatchDrives,watch,0)!=Ok||(watch.changed&~FileWatchDrives))return false;
        }
        if(api.syncWait(localMutex.value,10)!=Ok||api.syncWait(localMutex.value,0)!=Busy||
           api.syncSignal(localMutex.value,1)!=Ok||api.syncWait(localSem.value,10)!=Ok||
           api.syncSignal(localSem.value,1)!=Ok||api.syncSignal(localEvent.value,1)!=Ok||
           api.syncWait(localEvent.value,10)!=Ok||api.syncReset(localEvent.value)!=Ok)return false;
        if(api.syncWait(a.mutex,300)!=Ok)return false;
        if(i%16==0&&!yield())return false;
        const auto value=*counter;*counter=value+1;
        if(syncSignal(a.mutex)!=Ok)return false;
        // Each process owns a different FIFO. Both exercise it through the
        // public ABI concurrently; the finish handshake prevents the peer's
        // completion message from entering this isolated workload early.
        const unsigned depth=i%16==0?IpcDepth:1;
        for(unsigned n=0;n<depth;++n){
            uint32_t token=0xface0000u+(i<<4)+n;
            if(api.ipcSend(self,Echo,token,&token,sizeof token)!=Ok)return false;
            token=0; // the kernel must have copied the payload
        }
        if(depth==IpcDepth&&api.ipcSend(self,Echo,0,nullptr,0)!=QueueFull)return false;
        for(unsigned n=0;n<depth;++n){
            IpcMessage m{};const uint32_t token=0xface0000u+(i<<4)+n;
            if(api.ipcReceive(&m,100)!=Ok||m.sender!=self||m.token!=token||
               m.type!=Echo||m.bytes!=sizeof token)return false;
            uint32_t received=0;for(unsigned b=0;b<4;++b)received|=uint32_t(m.data[b])<<(8*b);
            if(received!=token)return false;
        }
        if(i%64==0){
            IpcMessage m{};if(api.ipcReceive(&m,0)!=Empty||api.ipcReceive(&m,1)!=Timeout)return false;
        }
        if(client&&ipcFind("os.ipc.client")!=self)return false;
        // Exercise the public, unchanged SYSTEM.LIB API on both processes.
        // A remap retains contents; a recycled handle never grants access.
        if(i%16==0){
            const uint32_t bytes=i==0?1024*1024+4096:4096+(i%3)*4096;
            const auto scratch=api.sharedCreate(bytes);
            SharedView local{},ro{};
            if(scratch.status!=Ok||!scratch.value||
               api.sharedMap(scratch.value,SharedWrite,&local)!=BadArgument||
               api.sharedMap(scratch.value,SharedReadWrite,&local)!=Ok||local.bytes!=bytes)return false;
            auto* data=reinterpret_cast<volatile uint32_t*>(local.address);
            const uint32_t last=bytes/4-1;
            if(data[0]||data[last])return false;
            data[0]=0x12345678u+i;data[last]=self;
            if(i%64==0&&(api.sharedGrant(scratch.value,other,SharedRead)!=Ok||!yield()||
                api.sharedGrant(scratch.value,other,0)!=Ok))return false;
            if(api.sharedMap(scratch.value,SharedRead,&ro)!=Busy||
               api.sharedUnmap(scratch.value)!=Ok||
               api.sharedUnmap(scratch.value)!=BadArgument||
               api.sharedMap(scratch.value,SharedRead,&ro)!=Ok||ro.rights!=SharedRead)return false;
            data=reinterpret_cast<volatile uint32_t*>(ro.address);
            if(data[0]!=0x12345678u+i||data[last]!=self||
               api.sharedClose(scratch.value)!=Ok||
               api.sharedInfo(scratch.value,&shared)!=NoPeer)return false;
        }
    }
    // Each participant publishes its own readiness word only after all
    // private FIFO operations. No inter-process message can then be
    // consumed by the other participant's self-loop workload.
    counter[client?1:2]=1;
    const auto started=ticks();
    while(!counter[client?2:1]){
        if(uint32_t(ticks()-started)>300||!yield())return false;
    }
    if(api.syncClose(localMutex.value)!=Ok||api.syncClose(localSem.value)!=Ok||api.syncClose(localEvent.value)!=Ok)return false;
    log("SYNC CONCURRENT PASS\r\n");
    log("IPC CONCURRENT PASS\r\n");
    log("SHARED CONCURRENT PASS\r\n");
    return true;
}
}
