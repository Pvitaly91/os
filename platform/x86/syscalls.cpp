#include "core/hal.hpp"
#include "core/user_policy.hpp"
#include "core/uifx.h"
#include "core/smp_syscall.hpp"
#include "core/clipboard_protocol.hpp"
#include "core/fileops_protocol.hpp"
#include "core/preview.hpp"
#include "core/drag_drop.hpp"
#include "syscalls.hpp"
#include "window_runtime.hpp"
#include "document_runtime.hpp"
#include "task_runtime.hpp"
#include "smp_runtime.hpp"
#include "machine.h"
#include "physical.hpp"
#include "device_runtime.hpp"
#include "power_runtime.hpp"
#include "virtual.hpp"
#include "interrupts.hpp"
#include "ipc_runtime.hpp"
#include "shared_runtime.hpp"
#include "sync_runtime.hpp"
#include "application_runtime.hpp"
#include "library_runtime.hpp"
#include "core/user_calls.hpp"
#include "core/session.hpp"
#include "storage/block.h"
#include "apps/desktop.hpp"
#include "apps/desktop_items.hpp"
#include "core/associations.hpp"
#include "core/app_registry.hpp"
#include "modules.hpp"
#include <string.h>

namespace os::x86 {
namespace {
using namespace user;
static_assert(MaxPath==PathCapacity && MaxName==NameCapacity,"wire name capacities");
uint32_t code(Error e) { return static_cast<uint32_t>(e); }
bool span(uint32_t p,uint32_t n,bool write) { return !n || hal::userRange(p,n,write); }
template<class T> bool request(uint32_t p,T& data) {
    if (!span(p,sizeof(T),false)) return false;
    memcpy(&data,reinterpret_cast<const void*>(p),sizeof(T)); return true;
}
template<class T> bool output(uint32_t p) { return span(p,sizeof(T),true); }
template<class T> void put(uint32_t p,const T& data) { memcpy(reinterpret_cast<void*>(p),&data,sizeof(T)); }
bool string(uint32_t p,char* dest,unsigned limit) {
    for (unsigned i=0;i<limit;++i) {
        if (!span(p,1,false)) return false;
        const char ch=*reinterpret_cast<const char*>(p++);
        dest[i]=ch;
        if (!ch) return true;
    }
    return false;
}
uint32_t path(uint32_t p,Path& result) {
    char text[MaxPath];
    if (!string(p,text,sizeof(text))) return BadAddress;
    return code(Path::parse(text,result));
}
FileInfo info(const Entry& e) {
    FileInfo f{};
    f.size=e.size;
    f.flags=(e.directory?Directory:0)|(e.readOnly?ReadOnly:0)|(e.hidden?Hidden:0)|
            (e.system?System:0)|(e.archive?Archive:0);
    memcpy(f.name,e.name,strlen(e.name)+1);
    return f;
}
struct ListContext {
    uint32_t skip,address,capacity,count;
    bool more;
};
bool entry(void* context,const Entry& e) {
    auto& c=*static_cast<ListContext*>(context);
    if (c.skip) { --c.skip; return true; }
    if (c.count==c.capacity) { c.more=true; return false; }
    put(c.address+c.count*sizeof(FileInfo),info(e));
    ++c.count;
    return true;
}
// Only kernel bounce buffers and a copied Path cross the AP boundary.
// The BSP keeps the calling task's continuation and publishes GUI changes.
struct RemoteFile {
    Call call;const Path* path;void* buffer;size_t bytes,done;FileSize offset;
    Error result=Error::internal,primary=Error::ok;
};
void remoteFile(void* context){
    auto& q=*static_cast<RemoteFile*>(context);auto* disk=kernelFiles();
    if(!disk)return;
    if(q.call==Call::FileRead)q.result=disk->read(*q.path,q.buffer,q.bytes,q.done,q.offset,true);
    else if(q.call==Call::FileCreate)q.result=disk->create(*q.path,q.buffer,q.bytes);
    else q.result=disk->save(*q.path,q.buffer,q.bytes,&q.primary);
}
enum class SaveWorkPhase { Begin,Prepare,PublishAppend,Commit,Abort };
struct SaveWork {
    SaveWorkPhase phase;SaveTransaction* tx;const Path* path;const uint8_t* data;size_t bytes;
    const FileVersion* expected;
    Error result=Error::internal;
};
void saveWork(void* context){
    auto& q=*static_cast<SaveWork*>(context);auto* disk=kernelFiles();if(!disk)return;
    switch(q.phase){
    case SaveWorkPhase::Begin:q.result=disk->beginSave(*q.path,q.data,q.bytes,*q.tx,q.expected);break;
    case SaveWorkPhase::Prepare:q.result=disk->prepareSaveStep(*q.tx,q.data,q.bytes);break;
    case SaveWorkPhase::PublishAppend:q.result=disk->finishSaveStep(*q.tx);break;
    case SaveWorkPhase::Commit:q.result=disk->commitSave(*q.tx);break;
    case SaveWorkPhase::Abort:q.result=disk->abortSave(*q.tx);break;
    }
}
Error concurrentSave(const Path& p,const uint8_t* data,size_t bytes,Error& primary,const FileVersion* expected=nullptr,FileVersion* next=nullptr){
    SaveTransaction tx{};
    auto run=[&](SaveWorkPhase phase,const uint8_t* src,size_t n){
        SaveWork q{phase,&tx,&p,src,n,expected};
        if(!runStorageWork(p.drive(),saveWork,&q))saveWork(&q);
        return q.result;
    };
    auto retry=[&](SaveWorkPhase phase,const uint8_t* src,size_t n){
        // Bounded admission/claim retries; do not retry I/O, unknown commit
        // outcomes, or document-version conflicts. Abort is a drain operation,
        // not a best-effort retry: it must release our bank before returning.
        constexpr unsigned RetryBudget=128;
        for(unsigned attempt=0;;++attempt){
            if(phase!=SaveWorkPhase::Abort&&storageCancellationRequested())return Error::busy;
            const auto rc=run(phase,src,n);
            if(rc!=Error::busy)return rc;
            if(phase!=SaveWorkPhase::Abort&&attempt+1>=RetryBudget)return rc;
            if(!storageTransactionYield())return rc;
        }
    };
    auto e=retry(SaveWorkPhase::Begin,data,bytes);
    tx.owner=currentTask();
    for(size_t offset=0;e==Error::ok&&offset<bytes;){
        if(storageCancellationRequested()){e=Error::busy;break;}
        const size_t n=bytes-offset<CopyBuffer?bytes-offset:CopyBuffer;
        e=retry(SaveWorkPhase::Prepare,data+offset,n);
        if(e==Error::ok&&tx.prepared.transaction.token){
            // No physical gate, active FIL, or selected disk overlay survives
            // this point. Other tasks may prepare or read committed contents.
            storageTransactionYield();
            e=retry(SaveWorkPhase::PublishAppend,nullptr,0);
        }
        if(e==Error::ok)offset+=n;
    }
    if(e==Error::ok)e=retry(SaveWorkPhase::Commit,nullptr,0);
    if(tx.active){
        const auto abort=retry(SaveWorkPhase::Abort,nullptr,0);
        if(abort!=Error::ok){primary=e;e=Error::recovery;}
    }
    if(tx.primary!=Error::ok)primary=tx.primary;
    if(e==Error::ok&&next)*next=tx.next;
    // The record remains authoritative if a phase cannot reacquire a gate.
    // No reference to tx persists in the filesystem.
    return e;
}
struct CacheReadJob {BlockSnapshot* snapshot;void* buffer;};
void copyCache(void* context){auto& q=*static_cast<CacheReadJob*>(context);block_cache_copy(q.snapshot,q.buffer);}
bool remoteEligible(const Path& p,size_t bytes){
    return bytes>=4096&&smpCanSchedule()&&p.drive()>='C'&&p.drive()<='Z'&&block_remote_safe(p.drive()-'C');
}
// Independent syscall preparation, with the existing revision guard around
// commit + notification. FileOps already holds that guard and uses the
// synchronous mutation path instead of yielding while guarded.
Error concurrentMutation(const Mutation& mutation,bool& handled){
    handled=false;auto* disk=kernelFiles();if(!disk)return Error::ok;
    PreparedMutation tx{};const auto owner=currentTask();
    auto e=Error::busy;
    for(unsigned attempt=0;attempt<128;++attempt){
        if(storageCancellationRequested()){handled=true;return Error::busy;}
        bool supported=false;
        e=disk->prepareMutation(mutation,owner,tx,supported);
        if(!supported&&e==Error::ok)return Error::ok;
        handled=true;
        if(e!=Error::busy||tx.bank.transaction.token)break;
        if(!storageTransactionYield())break;
    }
    if(e==Error::ok&&tx.bank.transaction.token){
        storageTransactionYield();
        for(unsigned attempt=0;attempt<128;++attempt){
            if(storageCancellationRequested()){e=Error::busy;break;}
            if(acquireStorageGuard()){
                if(storageCancellationRequested()){
                    releaseStorageGuard();e=Error::busy;break;
                }
                e=disk->finishMutation(tx,owner,true);
                if(!tx.bank.transaction.token)publishConcurrentFileChange(*mutation.path,e);
                releaseStorageGuard();
                if(e!=Error::busy||!tx.bank.transaction.token)break;
            }else e=Error::busy;
            if(!storageTransactionYield())break;
        }
    }
    // The scheduler retains this stack until storageCall(false). An accepted
    // termination never abandons an unpublished private bank.
    while(tx.bank.transaction.token){
        const auto abort=disk->finishMutation(tx,owner,false);
        if(abort==Error::ok)break;
        if(abort!=Error::busy){e=Error::recovery;break;}
        if(!storageTransactionYield()){e=Error::recovery;break;}
    }
    return e;
}
uint32_t files(Call call,uint32_t arg,const app::Storage& fs,bool fileOps) {
    auto protectedWrite=[&](const Path& p){return app::systemPath(p) || (app::recyclePath(p) && !fileOps);};
    switch (call) {
    case Call::FileMask: return fs.mountedMask();
    case Call::FileRemovableMask: return removableDriveMask();
    case Call::FileSpace: {
        SpaceRequest r; if (!request(arg,r) || !output<DiskInfo>(r.out)) return BadAddress;
        if (r.drive<'A' || r.drive>'Z') return BadArgument;
        Space native{}; const auto e=fs.space(char(r.drive),native);
        if (e==Error::ok) {
            DiskInfo result{}; result.capacity=native.capacity; result.free=native.free;
            for (unsigned i=0;i<sizeof(result.type)-1 && native.type && native.type[i];++i) result.type[i]=native.type[i];
            put(r.out,result);
        }
        return code(e);
    }
    case Call::FileStat: {
        StatRequest r; if (!request(arg,r) || !output<FileInfo>(r.out)) return BadAddress;
        Path p; if (auto e=path(r.path,p)) return e;
        Entry e{}; const auto rc=fs.stat(p,e);
        if (rc==Error::ok) put(r.out,info(e));
        return code(rc);
    }
    case Call::FileList: {
        ListRequest r; if (!request(arg,r)) return BadAddress;
        if (!r.capacity || r.capacity>MaxEntries || r.first>UINT32_MAX-MaxEntries) return BadArgument;
        if (!span(r.entries,r.capacity*sizeof(FileInfo),true) || !output<ListResult>(r.result)) return BadAddress;
        Path p; if (auto e=path(r.path,p)) return e;
        ListContext c{r.first,r.entries,r.capacity,0,false};
        const auto rc=fs.list(p,entry,&c);
        put(r.result,ListResult{c.count,c.more?r.first+c.count:Invalid});
        return code(rc);
    }
    case Call::FileDetails: {
        StatRequest r;if(!request(arg,r)||!output<FileDetails>(r.out))return BadAddress;
        Path p;if(auto e=path(r.path,p))return e;
        Entry e{};const auto rc=fs.stat(p,e);
        if(rc==Error::ok)put(r.out,FileDetails{info(e),e.created,e.modified,e.accessed,uint32_t(e.accessTime)});
        return code(rc);
    }
    case Call::FileRead: {
        ReadRequest r; if (!request(arg,r)) return BadAddress;
        if (r.bytes>MaxTransfer) return BadArgument;
        if (!span(r.buffer,r.bytes,true) || !output<uint32_t>(r.count)) return BadAddress;
        Path p; if (auto e=path(r.path,p)) return e;
        size_t done=0;
        const FileSize offset=(uint64_t(r.offsetHigh)<<32)|r.offsetLow;
        if(r.bytes>=4096 && p.drive()>='C' && p.drive()<='Z' && block_remote_safe(p.drive()-'C') && (smpCanSchedule()||block_cache_enabled()))if(auto* buffer=allocate(r.bytes,memory::Owner::Kernel)){
            BlockSnapshot snapshot{};
            auto* disk=kernelFiles();
            if(disk&&disk->cachedRead(p,offset,r.bytes,snapshot)){
                CacheReadJob q{&snapshot,buffer};
                if(!runCacheWork(copyCache,&q))copyCache(&q);
                const auto n=snapshot.bytes;block_cache_unpin(&snapshot);
                const bool valid=span(r.buffer,n,true)&&output<uint32_t>(r.count);
                if(valid){memcpy(reinterpret_cast<void*>(r.buffer),buffer,n);put(r.count,n);}
                release(buffer,memory::Owner::Kernel);return valid?Ok:BadAddress;
            }
            RemoteFile q{call,&p,buffer,r.bytes,0,offset};
            if(runStorageWork(p.drive(),remoteFile,&q)){
                const bool valid=q.done<=r.bytes&&span(r.buffer,uint32_t(q.done),true)&&output<uint32_t>(r.count);
                if(valid){memcpy(reinterpret_cast<void*>(r.buffer),buffer,q.done);put(r.count,uint32_t(q.done));}
                release(buffer,memory::Owner::Kernel);
                return valid?code(q.result):BadAddress;
            }
            if(disk){
                auto e=disk->read(p,buffer,r.bytes,done,offset,true);
                const bool valid=done<=r.bytes&&span(r.buffer,uint32_t(done),true)&&output<uint32_t>(r.count);
                if(valid){memcpy(reinterpret_cast<void*>(r.buffer),buffer,done);put(r.count,uint32_t(done));}
                release(buffer,memory::Owner::Kernel);return valid?code(e):BadAddress;
            }
            release(buffer,memory::Owner::Kernel);
        }
        auto e=fs.read(p,reinterpret_cast<void*>(r.buffer),r.bytes,done,offset);
        put(r.count,uint32_t(done)); return code(e);
    }
    case Call::FileVersion: {
        StatRequest r;if(!request(arg,r)||!output<FileVersion>(r.out))return BadAddress;
        Path p;if(auto e=path(r.path,p))return e;
        FileVersion v{};auto e=documentVersion(p,v);if(e==Error::ok)put(r.out,v);return code(e);
    }
    case Call::FileReadVersion: {
        ReadVersionRequest r;if(!request(arg,r))return BadAddress;
        if(r.bytes>vm::HeapEnd-vm::HeapBase)return BadArgument;
        if(!span(r.buffer,r.bytes,true)||!output<uint32_t>(r.count)||!output<FileVersion>(r.version))return BadAddress;
        Path p;if(auto e=path(r.path,p))return e;
        size_t n=0;FileVersion v{};auto e=documentReadVersion(p,reinterpret_cast<void*>(r.buffer),r.bytes,n,v);
        put(r.count,uint32_t(n));if(e==Error::ok)put(r.version,v);return code(e);
    }
    case Call::FileWatch: {
        FileWatchRequest r;if(!request(arg,r)||!output<FileWatchResult>(r.out))return BadAddress;
        const bool forever=r.timeout==FileWatchForever;
        if(!r.mask || (r.mask&~FileWatchDrives) || (!forever && r.timeout>0x7fffffffu))return BadArgument;
        const uint32_t deadline=hal::ticks()+r.timeout;
        for(;;){
            const FileWatchResult result{fileRevision(),fileChangesSince(r.since,r.mask)};
            if(result.changed || !r.timeout){put(r.out,result);return Ok;}
            if(!forever && uint32_t(hal::ticks()-deadline)<0x80000000u){put(r.out,result);return Timeout;}
            if(!waitFileChange(r.since,r.mask,deadline,forever))return Interrupted;
        }
    }
    case Call::FileSame: {
        SameFileRequest r;if(!request(arg,r)||!output<uint32_t>(r.out))return BadAddress;
        Path a,b;if(auto e=path(r.first,a))return e;if(auto e=path(r.second,b))return e;
        bool same=false;auto e=documentSameFile(a,b,same);if(e==Error::ok)put(r.out,uint32_t(same));return code(e);
    }
    case Call::FileSaveVersion: {
        SaveVersionRequest r;if(!request(arg,r))return BadAddress;
        if(r.bytes>vm::HeapEnd-vm::HeapBase)return BadArgument;
        FileVersion expected{},next{};
        if(!span(r.buffer,r.bytes,false)||!output<FileVersion>(r.next)||
           (r.expected && !request(r.expected,expected))||(r.primary && !output<uint32_t>(r.primary)))return BadAddress;
        Path p;if(auto e=path(r.path,p))return e;
        if(protectedWrite(p))return code(Error::denied);
        Error primary=Error::ok;
        if(r.expected&&remoteEligible(p,r.bytes))if(auto* buffer=allocate(r.bytes,memory::Owner::Kernel)){
            memcpy(buffer,reinterpret_cast<const void*>(r.buffer),r.bytes);
            const auto result=concurrentSave(p,static_cast<const uint8_t*>(buffer),r.bytes,primary,&expected,&next);
            release(buffer,memory::Owner::Kernel);
            const auto e=publishConcurrentFileChange(p,result);
            if(!output<FileVersion>(r.next)||(r.primary&&!output<uint32_t>(r.primary)))return BadAddress;
            if(e==Error::ok)put(r.next,next);if(r.primary)put(r.primary,code(primary));return code(e);
        }
        auto e=documentSaveVersion(p,reinterpret_cast<const void*>(r.buffer),r.bytes,r.expected?&expected:nullptr,next,&primary);
        if(e==Error::ok)put(r.next,next);if(r.primary)put(r.primary,code(primary));return code(e);
    }
    case Call::FileCreate: case Call::FileSave: {
        WriteRequest r; if (!request(arg,r)) return BadAddress;
        if (r.bytes>MaxTransfer) return BadArgument;
        if (!span(r.buffer,r.bytes,false)) return BadAddress;
        Path p; if (auto e=path(r.path,p)) return e;
        if (protectedWrite(p)) return code(Error::denied);
        auto* data=reinterpret_cast<const void*>(r.buffer);
                if(r.primary && !output<uint32_t>(r.primary))return BadAddress;
        Error primary=Error::ok;
        if(call==Call::FileCreate&&!fileOps&&r.bytes<=CopyBuffer){
            bool handled=false;
            const auto result=concurrentMutation({MutationKind::Create,&p,nullptr,data,r.bytes},handled);
            if(handled){if(r.primary)put(r.primary,code(result));return code(result);}
        }
        if(remoteEligible(p,r.bytes))if(auto* buffer=allocate(r.bytes,memory::Owner::Kernel)){
            memcpy(buffer,data,r.bytes);
            // Each durable phase has its own device reservation. The journal
            // protects only the target between phases, not an entire volume.
            if(call==Call::FileSave){
                const auto result=concurrentSave(p,static_cast<const uint8_t*>(buffer),r.bytes,primary);
                release(buffer,memory::Owner::Kernel);
                const auto rc=publishConcurrentFileChange(p,result);
                if(r.primary){if(!output<uint32_t>(r.primary))return BadAddress;put(r.primary,code(primary));}
                return code(rc);
            }
            RemoteFile q{call,&p,buffer,r.bytes,0,0};
            if(runStorageWork(p.drive(),remoteFile,&q)){
                release(buffer,memory::Owner::Kernel);
                const auto rc=publishConcurrentFileChange(p,q.result);
                if(r.primary){if(!output<uint32_t>(r.primary))return BadAddress;put(r.primary,code(q.primary));}
                return code(rc);
            }
            release(buffer,memory::Owner::Kernel);
        }
        auto rc=call==Call::FileCreate ? fs.create(p,data,r.bytes) : fs.save(p,data,r.bytes,&primary);
        if(r.primary)put(r.primary,code(primary));
        return code(rc);
    }
    case Call::FileCopy: {
        CopyRequest r; if (!request(arg,r)) return BadAddress;
        if (r.replace>1) return BadArgument;
        Path a,b; if (auto e=path(r.source,a)) return e;
        if (auto e=path(r.destination,b)) return e;
        if (protectedWrite(b)) return code(Error::denied);
                if(r.primary && !output<uint32_t>(r.primary))return BadAddress;
        Error primary=Error::ok;
        runtime.log("DISK COPY START\r\n");
        auto rc=fs.copy(a,b,r.replace?Replace::yes:Replace::no,&primary);
        runtime.log(rc==Error::ok?"DISK COPY END OK\r\n":"DISK COPY END ERROR\r\n");
        if(r.primary)put(r.primary,code(primary));
        return code(rc);
    }
    case Call::FileMutation: {
        FileMutationRequest r{};if(!fileOps)return Denied;
        if(!request(arg,r))return BadAddress;
        const auto mode=r.flags&uint32_t(MutationTrash|MutationRestore|MutationPurge);
        if(r.flags&~uint32_t(Directory|MutationTrash|MutationRestore|MutationPurge)||
           (mode&&(mode&(mode-1))))return BadArgument;
        Path a,b;if(auto e=path(r.source,a))return e;
        if(r.destination){if(auto e=path(r.destination,b))return e;}
        const auto intent=mode==MutationTrash?MutationIntent::Trash:mode==MutationRestore?MutationIntent::Restore:
                          mode==MutationPurge?MutationIntent::Purge:MutationIntent::Ordinary;
        return code(fileMutation(a,r.destination?&b:nullptr,(r.flags&Directory)!=0,uint64_t(r.sizeHigh)<<32|r.sizeLow,intent));
    }
    case Call::FileTransfer: {
        FileTransferRequest r{};TransferState state{};
        if(!request(arg,r) || !request(r.state,state) || !output<TransferState>(r.state))return BadAddress;
        if(r.phase<1 || r.phase>uint32_t(TransferPhase::RemoveEmptyDir) || r.move>1 || r.replace>1)return BadArgument;
        Path a,b;if(auto e=path(r.source,a))return e;if(auto e=path(r.destination,b))return e;
        const auto rc=fileTransfer(a,b,TransferPhase(r.phase),r.move!=0,r.replace!=0,state);
        put(r.state,state);return code(rc);
    }
    case Call::FileMkdir: case Call::FileRemove: {
        Path p; if (auto e=path(arg,p)) return e;
        if (protectedWrite(p) || p.root()) return code(Error::denied);
        if(!fileOps){
            bool handled=false;
            const auto e=concurrentMutation({call==Call::FileMkdir?MutationKind::MakeDirectory:MutationKind::Remove,&p},handled);
            if(handled)return code(e);
        }
        const auto rc=call==Call::FileMkdir ? fs.mkdir(p) : fs.remove(p);
        return code(rc);
    }
    default: return Invalid;
    }
}
uint32_t ui(Call call,uint32_t arg,const app::Services& api,const app::Session& session,bool shell) {
    // A projected console may never paint the shared desktop framebuffer.
    const auto mode=projectedConsole()?::VideoMode{}:session.mode;
    const auto* d=api.display;
    switch (call) {
    case Call::ConsoleField: {
        FieldRequest r; char text[MaxText];
        if (!request(arg,r)) return BadAddress;
        if (r.x<0 || r.x>=80 || r.y<0 || r.y>=25 || r.width<=0 || r.width>80-r.x || r.attr>255) return BadArgument;
        if (!string(r.text,text,sizeof(text))) return BadAddress;
        if(!projectedField(r.x,r.y,r.width,r.attr,text))api.conio->field(r.x,r.y,r.width,r.attr,text); return Ok;
    }
    case Call::VideoMode:
        if (!output<::VideoMode>(arg)) return BadAddress;
        put(arg,mode); return Ok;
    case Call::VideoFill: {
        FillRequest r; if (!request(arg,r)) return BadAddress;
        if (!mode.width || !d->fill) return Unavailable;
        if (r.x<0 || r.y<0 || r.w<=0 || r.h<=0 || unsigned(r.x)>=mode.width ||
            unsigned(r.y)>=mode.height || unsigned(r.w)>mode.width-unsigned(r.x) ||
            unsigned(r.h)>mode.height-unsigned(r.y) || r.rgb>0xffffff) return BadArgument;
        if(shell && (r.y+r.h>app::desktop::Layout(mode).barY || !systemLegacyDraw()))return Denied; d->fill(r.x,r.y,r.w,r.h,r.rgb); return Ok;
    }
    case Call::VideoText: {
        TextRequest r; char text[MaxText]; if (!request(arg,r)) return BadAddress;
        if (!mode.width || !d->text) return Unavailable;
        if (r.x<0 || r.y<0 || unsigned(r.x)>=mode.width || unsigned(r.y)>=mode.height || r.rgb>0xffffff) return BadArgument;
        if (!string(r.text,text,sizeof(text))) return BadAddress;
        if(shell && (r.y+10>app::desktop::Layout(mode).barY || !systemLegacyDraw()))return Denied; d->text(r.x,r.y,r.rgb,text); return Ok;
    }
    case Call::Present:
        if (d->present) d->present(); return Ok;
    case Call::InputEvent: {
        if (arg && !output<Pointer>(arg)) return BadAddress;
        Pointer pointer{};
        const int key=projectedEvent(arg?&pointer:nullptr);
        if (arg) put(arg,pointer);
        return uint32_t(key);
    }
    default: return Invalid;
    }
}
uint32_t device(Call call,uint32_t arg,const app::Services& api) {
    switch (call) {
    case Call::Tone:
        if (!api.tone) return Unavailable;
        if (arg && (arg<20 || arg>20000)) return BadArgument;
        api.tone(arg); return Ok;
    case Call::Link: return api.link ? uint32_t(api.link()!=0) : Unavailable;
    case Call::IrqStats: {
        if (!api.interruptStats) return Unavailable;
        if (!output<InterruptStats>(arg)) return BadAddress;
        InterruptStats s{}; api.interruptStats(&s); put(arg,s); return Ok;
    }
    default: return Invalid;
    }
}
uint32_t management(Call call,uint32_t arg,module::Id program) {
    if(call==Call::TaskMetadata){
        TaskMetadataRequest r{};if(!request(arg,r)||!output<ApplicationMetadataResult>(r.out))return BadAddress;
        ApplicationMetadataResult meta{};if(!taskMetadata(r.pid,meta))return NoPeer;
        put(r.out,meta);return Ok;
    }
    if(call==Call::TaskTerminate)return program==module::Id::TaskManager?runtime.api.terminate(arg):Denied;
    if(call==Call::TaskMonitor)return program!=module::Id::TaskManager?Denied:arg>1?BadArgument:runtime.api.monitor(arg!=0)?Ok:Unavailable;
    if (call==Call::TaskStart) {
        const auto id=static_cast<module::Id>(arg);
        if (!module::independentProgram(id)) return BadArgument;
        return runtime.api.startBackground(id)?Ok:Busy;
    }
    TaskListRequest r; if (!request(arg,r)) return BadAddress;
    if (!r.capacity || r.capacity>app::MaxTasks) return BadArgument;
    if (!span(r.records,r.capacity*sizeof(TaskRecord),true) || !output<uint32_t>(r.count)) return BadAddress;
    app::TaskInfo rows[app::MaxTasks]{};
    if(r.totals && (program!=module::Id::TaskManager || !output<TaskSummary>(r.totals)))return program!=module::Id::TaskManager?Denied:BadAddress;
    app::TaskTotals totals{};
    const auto n=r.totals?runtime.api.snapshot(rows,r.capacity,totals):runtime.api.list(rows,r.capacity);
    const auto count=n<r.capacity?n:r.capacity;
    for (unsigned i=0;i<count;++i) {
        const auto& t=rows[i];
        put(r.records+i*sizeof(TaskRecord),TaskRecord{t.id,t.parent,uint32_t(t.program),uint32_t(t.state),
            t.privilege,t.background,t.stackBytes,t.dispatches,t.preemptions,
            program==module::Id::TaskManager?t.addressSpace:0,t.cpuTicks,t.ramKiB,t.flags});
    }
    put(r.count,count);if(r.totals)put(r.totals,TaskSummary{totals.ticks,totals.busyTicks,totals.totalKiB,totals.freeKiB});return Ok;
}
uint32_t systemUI(Call call,uint32_t arg,const UserContext& ctx) {
    auto& s=*ctx.session;const auto& a=*ctx.services;const auto& d=*a.display;
    const bool home=ctx.program==module::Id::Home,shell=ctx.program==module::Id::Desktop;
    const unsigned count=d.count<SystemModeCount?d.count:SystemModeCount;
    switch(call) {
    case Call::SystemState: {
        if(!output<SystemSnapshot>(arg))return BadAddress;
        SystemSnapshot r{};
        r.prefs={s.homeCursor,uint32_t(s.launchModule),s.prefs.accent,s.prefs.pointerSpeed,s.prefs.videoMode,s.prefs.startupGraphics};
        r.prefsSaveFailed=preferencesSaveFailed();
        r.caller=uint32_t(s.caller);r.mouse=a.mouse;r.tone=a.tone!=nullptr;r.link=a.link!=nullptr;r.count=count;r.graphics=app::nativeWindow(a,s,ctx.program);
        r.mode={s.mode.width,s.mode.height,s.mode.format};
        for(unsigned i=0;i<count;++i)r.modes[i]={d.modes[i].width,d.modes[i].height,d.modes[i].format};
        if(s.notice)for(unsigned i=0;i+1<sizeof r.notice && s.notice[i];++i)r.notice[i]=s.notice[i];
        put(arg,r);return Ok;
    }
    case Call::UiSelect:
        if(ctx.program!=module::Id::OtherConfig)return Denied;
        if(arg>1)return BadArgument;
        return selectUiProfile(arg)?Ok:Unavailable;
    case Call::ThemeSelect: {
        if(ctx.program!=module::Id::OtherConfig)return Denied;
        if(arg&~ThemeMask)return BadArgument;
        auto prefs=s.prefs;
        const bool startup=(arg&ThemeStartup)!=0;
        const auto value=arg&ThemeAurora;
        if((startup?prefs.startupTheme:prefs.theme)!=value){
            if(startup)prefs.startupTheme=value;
            else prefs.theme=value;
            updatePreferences(prefs);
            if(!startup)refreshTheme();
        }
        return (startup?!persistPreferences(prefs):preferencesSaveFailed())?Unavailable:Ok;
    }
    case Call::SystemUpdate: {
        SystemPreferences r;if(!request(arg,r))return BadAddress;
        if(r.accent>2 || r.pointerSpeed<1 || r.pointerSpeed>2 || r.startupGraphics>1 || r.videoMode>=(count?count:1))return BadArgument;
        if((!home && r.homeCursor!=s.homeCursor) ||
            ((!home && !shell) && r.launchModule!=uint32_t(s.launchModule)) ||
            (r.launchModule!=uint32_t(s.launchModule) && r.launchModule!=uint32_t(module::Id::Syscall) && !(shell && (r.launchModule==uint32_t(module::Id::TransferManager) || r.launchModule==uint32_t(module::Id::RecycleBin) || r.launchModule==uint32_t(module::Id::Search) || r.launchModule==uint32_t(module::Id::AppManager)))) ||
            ((home || shell) && (r.accent!=s.prefs.accent || r.pointerSpeed!=s.prefs.pointerSpeed || r.startupGraphics!=s.prefs.startupGraphics)) ||
            (home && r.videoMode!=s.prefs.videoMode))return Denied;
        if(module::settingsClient(ctx.program)) {
            // A provider owns only its fields; never commit stale values from another window.
            auto p=s.prefs;
            using module::Id;
            if(ctx.program==Id::DisplayConfig)p.videoMode=r.videoMode;
            else if(ctx.program==Id::MouseConfig)p.pointerSpeed=r.pointerSpeed;
            else if(ctx.program==Id::OtherConfig){p.accent=r.accent;p.startupGraphics=r.startupGraphics;}
            else return Denied;
            updatePreferences(p);
            return persistPreferences(p)?Ok:Unavailable;
        }
        s.homeCursor=r.homeCursor;s.launchModule=module::Id(r.launchModule);
        s.prefs.accent=r.accent;s.prefs.pointerSpeed=r.pointerSpeed;
        s.prefs.videoMode=r.videoMode;s.prefs.startupGraphics=r.startupGraphics;
        if(!home && !shell)updatePreferences(s.prefs);
        return !home && !persistPreferences(s.prefs)?Unavailable:Ok;
    }
    case Call::SystemGlyph:
        return shell?Denied:arg<=0xffff?a.conio->glyph(uint8_t(arg>>8),uint8_t(arg)):BadArgument;
    case Call::SystemOpen: {
        if(!home && !shell)return Denied;
        Path p;if(auto e=path(arg,p))return e;
        app::Action action=app::Action::Rejected;
        const auto rc=openDesktopItem(a.fs,s,p,home,action);
        return rc==Error::ok?app::desktop::OpenResult+uint32_t(action):code(rc);
    }
    case Call::SystemProperties: {
        if(!shell || s.mode.width<640 || s.mode.height<480)return Denied;
        Path p,parent;if(auto e=path(arg,p))return e;
        if(p.child("..",parent)!=Error::ok || !app::desktop::same(parent.text(),app::desktop::Folder))return Denied;
        s.browser.selected=p;s.browser.directory=parent;s.launchModule=module::Id::Dialog;return Ok;
    }
    case Call::SystemPanel: {
        if(!shell || !s.mode.width || !a.panel)return Denied;
        SystemPanelRequest r;if(!request(arg,r))return BadAddress;
        if(!((r.x==-1 && r.y==-1) ||
           (r.x>=0 && r.y>=0 && unsigned(r.x)<s.mode.width && unsigned(r.y)<s.mode.height)))return BadArgument;
        if(r.x==-1)desktopSelection(r.selected);
        app::Bar bar{s.mode,0,s.prefs.accent,r.x,r.y};return uint32_t(a.panel(&a,bar));
    }
    default:return Invalid;
    }
}
bool recycleRequest(uint32_t buffer,uint32_t bytes){
    fileops::Request r{};return bytes==sizeof r && request(buffer,r) && fileops::valid(r) &&
        (r.command==fileops::RestoreItem || r.command==fileops::PurgeItem || r.command==fileops::Query);
}
bool transferMonitorRequest(uint32_t buffer,uint32_t bytes){
    fileops::Request r{};
    if(bytes!=sizeof r || !request(buffer,r) || !fileops::valid(r))return false;
    return r.command!=fileops::Submit && r.command!=fileops::Paste &&
        r.command!=fileops::PasteKeepBoth && r.command!=fileops::PasteInteractive && r.command!=fileops::RecycleGroup && r.command!=fileops::DeleteGroup && r.command!=fileops::RenameItem && r.command!=fileops::RestoreItem && r.command!=fileops::PurgeItem;
}
uint32_t messaging(Call call,uint32_t arg,module::Id program) {
    const auto previewClient=[&](){return program==module::Id::Manager && userTarget(currentTask(),ReadFiles);};
    switch (call) {
    case Call::PreviewConnect: return arg?BadArgument:previewClient()?connectService(module::Id::Preview):Denied;
    case Call::ClipboardConnect: return arg?BadArgument:connectService(module::Id::Clipboard);
    case Call::FileOpsConnect: return arg?BadArgument:(!userTarget(currentTask(),WriteFiles) && program!=module::Id::TransferManager && program!=module::Id::RecycleBin)?Denied:connectService(module::Id::FileOps);
    case Call::IpcOpen: case Call::IpcFind: {
        if (!arg) return call==Call::IpcOpen ? ipcOpen(nullptr) : BadAddress;
        char name[IpcNameBytes];
        if (!string(arg,name,sizeof(name))) return BadAddress;
        if(call==Call::IpcOpen && !strcmp(name,clipboard::Endpoint) && !module::clipboardProgram(program))return Denied;
        if(call==Call::IpcOpen && !strcmp(name,fileops::Endpoint) && !module::fileOpsProgram(program))return Denied;
        if(call==Call::IpcOpen && !strcmp(name,preview::Endpoint) && program!=module::Id::Preview)return Denied;
        if(call==Call::IpcOpen && !strcmp(name,fileops::TransferUiEndpoint) && program!=module::Id::TransferManager)return Denied;
        if(call==Call::IpcOpen && !strcmp(name,"os.recycleui") && program!=module::Id::RecycleBin)return Denied;
        return call==Call::IpcOpen ? ipcOpen(name) : ipcFind(name);
    }
    case Call::IpcSend: case Call::IpcReply: {
        IpcSendRequest r;
        if (!request(arg,r)) return BadAddress;
        if(r.type==preview::RequestType && !previewClient())return Denied;
        if(r.type==fileops::RequestType && !userTarget(currentTask(),WriteFiles) && (program!=module::Id::TransferManager || !transferMonitorRequest(r.buffer,r.bytes)) && (program!=module::Id::RecycleBin || !recycleRequest(r.buffer,r.bytes)))return Denied;
        if (r.bytes>IpcPayload) return BadArgument;
        if (!span(r.buffer,r.bytes,false)) return BadAddress;
        uint8_t data[IpcPayload]{};
        if (r.bytes) memcpy(data,reinterpret_cast<const void*>(r.buffer),r.bytes);
        return call==Call::IpcReply?ipcReply(r,data):ipcSend(r,data);
    }
    case Call::IpcCall: {
        IpcCallRequest r{};
        if(!request(arg,r) || !output<IpcMessage>(r.out))return BadAddress;
        if(r.type==preview::RequestType && !previewClient())return Denied;
        if(r.type==fileops::RequestType && !userTarget(currentTask(),WriteFiles) && (program!=module::Id::TransferManager || !transferMonitorRequest(r.buffer,r.bytes)) && (program!=module::Id::RecycleBin || !recycleRequest(r.buffer,r.bytes)))return Denied;
        if(r.bytes>IpcPayload)return BadArgument;
        if(!span(r.buffer,r.bytes,false))return BadAddress;
        uint8_t data[IpcPayload]{};
        if(r.bytes)memcpy(data,reinterpret_cast<const void*>(r.buffer),r.bytes);
        IpcMessage reply{};
        const auto rc=ipcCall(r,data,reply);
        if(rc==Ok)put(r.out,reply);
        return rc;
    }
    case Call::IpcReceive: {
        IpcReceiveRequest r;
        if (!request(arg,r) || !output<IpcMessage>(r.out)) return BadAddress;
        IpcMessage message{};
        const auto result=ipcReceive(message,r.timeout);
        // CR3 is restored when the sleeping task resumes. Never retain a
        // pointer into a different task or consume a message for bad output.
        if (result==Ok) put(r.out,message);
        return result;
    }
    case Call::IpcClose: return ipcClose();
    default: return Invalid;
    }
}
uint32_t sharing(Call call,uint32_t arg) {
    switch (call) {
    case Call::SharedCreate: return sharedCreate(arg);
    case Call::SharedGrant: {
        SharedGrantRequest r;
        if (!request(arg,r)) return BadAddress;
        return sharedGrant(r);
    }
    case Call::SharedMap: {
        SharedMapRequest r;
        if (!request(arg,r) || !output<SharedView>(r.out)) return BadAddress;
        SharedView view{};
        const auto rc=sharedMap(r.handle,r.rights,view);
        if (rc==Ok) put(r.out,view);
        return rc;
    }
    case Call::SharedUnmap: return sharedUnmap(arg);
    case Call::SharedClose: return sharedClose(arg);
    case Call::SharedInfo: {
        SharedInfoRequest r;
        if (!request(arg,r) || !output<SharedRecord>(r.out)) return BadAddress;
        SharedRecord record{};
        const auto rc=sharedInfo(r.handle,record);
        if (rc==Ok) put(r.out,record);
        return rc;
    }
    default: return Invalid;
    }
}
uint32_t synchronizing(Call call,uint32_t arg) {
    switch (call) {
    case Call::SyncCreate: {
        SyncCreateRequest r; return request(arg,r)?syncCreate(r):BadAddress;
    }
    case Call::SyncGrant: {
        SyncGrantRequest r; return request(arg,r)?syncGrant(r):BadAddress;
    }
    case Call::SyncWait: {
        SyncWaitRequest r; return request(arg,r)?syncWait(r):BadAddress;
    }
    case Call::SyncSignal: {
        SyncSignalRequest r; return request(arg,r)?syncSignal(r):BadAddress;
    }
    case Call::SyncReset: return syncReset(arg);
    case Call::SyncClose: return syncClose(arg);
    case Call::SyncInfo: {
        SyncInfoRequest r;
        if (!request(arg,r) || !output<SyncRecord>(r.out)) return BadAddress;
        SyncRecord record{};
        const auto rc=syncInfo(r.handle,record);
        if (rc==Ok) put(r.out,record);
        return rc;
    }
    default: return Invalid;
    }
}
uint32_t windowCalls(Call call,uint32_t arg,const UserContext& ctx) {
    switch(call) {
    case Call::SearchReveal: {
        if(ctx.program!=module::Id::Search)return Denied;
        Path p;if(auto e=path(arg,p))return e;
        Entry f{};storageCall(true);const auto rc=ctx.services->fs.stat(p,f);storageCall(false);
        if(rc!=Error::ok)return code(rc);
        return revealSearchResult(p,f.directory);
    }
    case Call::WindowCreate: {
        WindowCreateRequest r; char title[WindowTitleBytes]; WindowInfo info{};
        if(!request(arg,r) || !output<WindowInfo>(r.out) || !string(r.title,title,sizeof(title)))return BadAddress;
        const auto rc=createWindow(*ctx.services,*ctx.session,title,r.width,r.height,info);
        windowLaunchFailure(rc);
        if(rc==Ok)put(r.out,info);
        return rc;
    }
    case Call::WindowPresent: {
        WindowPresentRequest r;
        return request(arg,r)?presentWindow(*ctx.services,r):BadAddress;
    }
    case Call::WindowEvent: {
        WindowEventRequest r; WindowEvent e{};
        if(!request(arg,r) || !output<WindowEvent>(r.out))return BadAddress;
        const auto rc=readWindow(r.handle,r.timeout,e);
        if(rc==Ok)put(r.out,e);
        return rc;
    }
    case Call::WindowInfo: {
        WindowInfoRequest r; WindowInfo info{};
        if(!request(arg,r) || !output<WindowInfo>(r.out))return BadAddress;
        const auto rc=queryWindow(r.handle,info);
        if(rc==Ok)put(r.out,info);
        return rc;
    }
    case Call::WindowClose:return closeWindow(*ctx.services,arg);
    default:return Invalid;
    }
}
uint32_t applicationCalls(Call call,uint32_t arg) {
    switch (call) {
    case Call::AppLaunch: {
        AppLaunchRequest r;
        if (!request(arg,r)) return BadAddress;
        if (r.bytes>AppMaxArguments) return BadArgument;
        if (!span(r.arguments,r.bytes,false)) return BadAddress;
        storageCall(true);uint32_t rc=Busy;
        if(acquireStorageGuard()){
            // Wait for the storage reservation before touching the application registry.
            // Publishing the new task remains one non-suspending BSP transaction.
            storageLoaderCritical(true);
            rc=span(r.arguments,r.bytes,false)?launchApplication(static_cast<module::Id>(r.program),r.flags,reinterpret_cast<const void*>(r.arguments),r.bytes):BadAddress;
            storageLoaderCritical(false);releaseStorageGuard();
        }
        storageCall(false);return rc;
    }
    case Call::AppInfo: {
        AppInfoRequest r; if (!request(arg,r) || !output<AppRecord>(r.out)) return BadAddress;
        AppRecord record{}; const auto rc=applicationInfo(r.pid,record);
        if (rc==Ok) put(r.out,record); return rc;
    }
    case Call::AppArguments: {
        AppArgumentsRequest r; if (!request(arg,r)) return BadAddress;
        if (r.capacity>AppMaxArguments) return BadArgument;
        if (!span(r.buffer,r.capacity,true)) return BadAddress;
        return applicationArguments(reinterpret_cast<void*>(r.buffer),r.capacity);
    }
    case Call::AppWait: {
        AppWaitRequest r; if (!request(arg,r) || !output<AppRecord>(r.out)) return BadAddress;
        AppRecord record{}; const auto rc=applicationWait(r,record);
        if (rc==Ok) put(r.out,record); return rc;
    }
    case Call::AppDetach: return applicationDetach(arg);
    default: return Invalid;
    }
}
}
namespace {
uint32_t modalCalls(Call call,uint32_t arg,const UserContext& ctx){
    using namespace user;
    if(call==Call::ModalRun){
        if(!(ctx.caps&Surfaces) || ctx.program==module::Id::Dialog)return Denied;
        ModalRunRequest r{};if(!request(arg,r)||!span(r.request,sizeof(ModalRequest),false)||!output<ModalResponse>(r.out))return BadAddress;
        const auto& q=*reinterpret_cast<const ModalRequest*>(r.request);
        if(q.kind<ModalOpen || q.kind>ModalProperties || q.path[MaxPath-1] || q.name[MaxPath-1] ||
           q.filter[sizeof q.filter-1] || q.extensions[sizeof q.extensions-1] ||
           (q.kind==ModalOpenWith && ctx.program!=module::Id::Manager) ||
           (q.kind==ModalChooseApplication && ctx.program!=module::Id::AssociationConfig))return BadArgument;
        if(q.kind!=ModalChooseApplication && !(ctx.caps&ReadFiles))return Denied;
        ModalResponse reply{};const auto rc=runModal(q,reply);if(rc==Ok)put(r.out,reply);return rc;
    }
    if(ctx.program!=module::Id::Dialog)return Denied;
    if(call==Call::ModalRead){
        if(!output<ModalRequest>(arg))return BadAddress;
        ModalRequest q{};const auto rc=readModal(q);if(rc==Ok)put(arg,q);return rc;
    }
    ModalResponse r{};if(!request(arg,r))return BadAddress;
    if(r.status< -1 || r.status>3 || r.path[MaxPath-1] || r.option>1)return BadArgument;
    if(r.status==1){Path p;if(Path::parse(r.path,p)!=Error::ok || p.root())return BadArgument;}
    return replyModal(r);
}
uint32_t associateSelected(uint32_t arg,const UserContext& ctx){
    using namespace app::associations;
    if(ctx.program!=module::Id::Manager)return Denied;
    AssociationSetRequest r{};char name[MaxName],program[TargetSize],key[KeySize];
    if(!request(arg,r) || !string(r.name,name,sizeof name)||!string(r.program,program,sizeof program))return BadAddress;
    if(!keyFor(name,key) || !validTarget(program))return BadArgument;
    Path p;Entry entry{};if(Path::parse(program,p)!=Error::ok || ctx.services->fs.stat(p,entry)!=Error::ok || entry.directory)return NoPeer;
    const auto& old=associationSnapshot();Catalog catalog;if(!catalog.parse(old.text))return Unavailable;
    unsigned i=0;for(;i<catalog.count;++i){char k[KeySize],v[TargetSize];catalog.get(old.text,i,k,v);if(app::file_open::same(k,key))break;}
    AssociationSnapshot next{};next.revision=old.revision;
    if(!change(old.text,i,key,program,false,next.text))return BadArgument;
    return saveAssociations(next);
}
// Registry entries do not confer execution authority. Check the real OSM1
// image at registration and again in the normal application loader at launch.
uint32_t registryImage(const app::Storage& fs,const Path& p,module::PortableMetadata& meta){
    Entry e{};const auto rc=fs.stat(p,e);if(rc!=Error::ok)return NoPeer;
    if(e.directory||e.size<=4096||e.size>module::external.capacity())return InvalidImage;
    auto* data=static_cast<uint8_t*>(allocateBuffer(uint32_t(e.size),memory::Owner::Kernel));if(!data)return OutOfMemory;
    size_t got=0;const auto read=fs.read(p,data,size_t(e.size),got,0);
    const bool good=read==Error::ok&&got==e.size&&module::valid(module::external,data,got);
    if(good)module::portableMetadata(data,got,meta);releaseBuffer(data,memory::Owner::Kernel);
    return good?Ok:InvalidImage;
}
void registryDetails(const app::Storage& fs,const Path& p,AppDetails& result){
    module::PortableMetadata meta{};Entry e{};result.art=-1;
    result.available=fs.stat(p,e)==Error::ok&&!e.directory;
    if(result.available)app::readApplicationMetadata(fs,p,meta);
    if(app::registry::builtin(p)){
        memcpy(meta.version,"1.0",4);memcpy(meta.author,"OS",3);
        if(app::file_open::installed(p)==module::Id::Editor){const char types[]="txt;text;log;md;ini;cfg;conf;csv;tsv;json;xml;html;htm;css;js;c;cpp;h;hpp;asm;s;py;yaml;yml";memcpy(meta.extensions,types,sizeof types);}
    }
    if(!meta.name[0]){const auto* name=p.name();unsigned n=0;while(name[n]&&n+1<sizeof meta.name){meta.name[n]=name[n];++n;}meta.name[n]=0;}
    memcpy(result.name,meta.name,sizeof result.name);result.art=meta.art;memcpy(result.version,meta.version,sizeof result.version);
    memcpy(result.author,meta.author,sizeof result.author);memcpy(result.extensions,meta.extensions,sizeof result.extensions);
}
uint32_t registryDefaults(const Path& p,const char* types,bool replace){
    using namespace app::associations;
    if(!*types)return Ok;if(!validTarget(p.text()))return BadArgument;
    auto* buffers=static_cast<AssociationSnapshot*>(allocateBuffer(2*sizeof(AssociationSnapshot),memory::Owner::Kernel));if(!buffers)return OutOfMemory;
    auto& next=buffers[0];auto& temp=buffers[1];next=associationSnapshot();memset(&temp,0,sizeof temp);bool changed=false;
    const bool ok=app::registry::extensions(types,[&](const char* key){
        Catalog index;if(!index.parse(next.text))return false;unsigned i=0;
        for(;i<index.count;++i){char k[KeySize],target[TargetSize];index.get(next.text,i,k,target);if(app::file_open::same(k,key))break;}
        if(i<index.count&&!replace)return true;
        if(!change(next.text,i,key,p.text(),false,temp.text))return false;
        memcpy(next.text,temp.text,sizeof next.text);changed=true;return true;
    });
    const auto rc=!ok?BadArgument:changed?saveAssociations(next):Ok;releaseBuffer(buffers,memory::Owner::Kernel);return rc;
}
__declspec(noinline) uint32_t registryControlImpl(uint32_t arg,const UserContext& ctx){
    if(ctx.program!=module::Id::AppManager)return Denied;
    AppRegistryRequest q{};if(!request(arg,q))return BadAddress;Path p;if(auto rc=path(q.path,p))return rc;
    const bool builtin=app::registry::builtin(p),portable=app::registry::validPath(p);if(!builtin&&!portable)return Denied;
    const auto& old=appRegistrySnapshot();const bool registered=builtin||app::registry::contains(old.text,p);
    if(q.revision!=old.revision)return Busy;
    if(q.operation==AppLaunchRegistered)return registered?launchRegisteredApp(p):Denied;
    if(q.operation<AppRegister||q.operation>AppSetDefaults)return BadArgument;
    if(q.operation==AppRegister||q.operation==AppUnregister){
        if(!portable)return Denied;
        if(q.operation==AppUnregister&&!registered)return NoPeer;
        module::PortableMetadata meta{};if(q.operation==AppRegister){const auto rc=registryImage(ctx.services->fs,p,meta);if(rc!=Ok)return rc;if(!app::registry::extensions(meta.extensions,[](const char*){return true;}))return BadArgument;}
        auto* next=static_cast<AppRegistrySnapshot*>(allocateBuffer(sizeof(AppRegistrySnapshot),memory::Owner::Kernel));if(!next)return OutOfMemory;
        memset(next,0,sizeof *next);next->revision=old.revision;const bool valid=app::registry::update(old.text,p,q.operation==AppRegister,next->text);
        const auto rc=valid?saveAppRegistry(*next):OutOfMemory;releaseBuffer(next,memory::Owner::Kernel);if(rc!=Ok)return rc;
        return q.operation==AppRegister?registryDefaults(p,meta.extensions,false):Ok;
    }
    if(!registered)return Denied;
    AppDetails details{};registryDetails(ctx.services->fs,p,details);if(!details.available)return NoPeer;
    if(q.operation==AppSetDefaults){
        module::PortableMetadata checked{};if(portable){const auto rc=registryImage(ctx.services->fs,p,checked);if(rc!=Ok)return rc;}
        return registryDefaults(p,portable?checked.extensions:details.extensions,true);
    }
    if(q.operation==AppCreateShortcut){
        if(portable){module::PortableMetadata checked{};const auto rc=registryImage(ctx.services->fs,p,checked);if(rc!=Ok)return rc;}
        Path folder,link;Path::parse(app::desktop::Folder,folder);char name[NameCapacity]{};const auto* s=p.name();unsigned n=unsigned(strlen(s));if(n<5||n+1>=sizeof name)return BadArgument;
        memcpy(name,s,n-4);memcpy(name+n-4,".lnk",5);
        if(folder.child(name,link)!=Error::ok)return BadArgument;
        Entry e{};if(ctx.services->fs.stat(link,e)==Error::ok)return NameInUse;
        const auto rc=app::desktop::createShortcut(ctx.services->fs,p,link);return rc==Error::ok?Ok:code(rc);
    }
    return BadArgument;
}
}
uint32_t userCall(uint32_t number,uint32_t arg) {
    using namespace user;
    UserContext ctx{};
    if (!userContext(ctx)) return Invalid;
    const auto call=static_cast<Call>(number);
    const auto cap=requiredCapability(call);
    if (!cap) return Invalid;
    if (!(ctx.caps&cap)) return Denied;
    // A panel service may only identify itself, report diagnostics, exit,
    // and exchange its bounded RPC records. It cannot sleep inside a request,
    // allocate arbitrary memory, load libraries or open unrelated endpoints.
    if(cap==Basic && !serviceBasicAllowed(ctx.caps,call,(ctx.caps&PanelService) && panelDrawActive()))return Denied;
    uint32_t scalar=0;
    if(smp::localScalar(call,{currentTask(),ctx.caps,hal::ticks(),smpBspId()},scalar))return scalar;
    switch (call) {
    case Call::DragControl: {
        if(!(ctx.caps&(Documents|Windows|SystemUI)) || !ctx.session || !ctx.session->mode.width)return Denied;
        drag::Request r{};if(!request(arg,r))return BadAddress;
        if(r.op<drag::Register || r.op>drag::Cancel)return BadArgument;
        if(r.op==drag::Begin && (!r.bytes || r.bytes>clipboard::MaxBytes || !span(r.data,r.bytes,false)))return BadAddress;
        if((r.op==drag::Query || r.op==drag::Take) && !output<drag::Info>(r.out))return BadAddress;
        if(r.op==drag::Take && (!r.bytes || r.bytes>clipboard::MaxBytes || !span(r.data,r.bytes,true)))return BadAddress;
        const bool desktop=ctx.program==module::Id::Desktop ||
            (ctx.program==module::Id::Manager && ctx.session->desktop.command==K_DROP);
        return drag::control(currentTask(),r,desktop);
    }
    case Call::Exit: userExit(arg);
    case Call::ModalRun:case Call::ModalRead:case Call::ModalReply:return modalCalls(call,arg,ctx);
    case Call::AssociationSet:return associateSelected(arg,ctx);
    case Call::AppRegistryRead:
        if(!output<AppRegistrySnapshot>(arg))return BadAddress;put(arg,appRegistrySnapshot());return Ok;
    case Call::AppRegistryDetails: {
        ApplicationMetadataRequest r{};if(!request(arg,r)||!output<AppDetails>(r.out))return BadAddress;Path p;if(auto rc=path(r.path,p))return rc;
        if(!app::registry::builtin(p)&&!app::registry::validPath(p))return Denied;
        AppDetails details{};storageCall(true);registryDetails(ctx.services->fs,p,details);storageCall(false);put(r.out,details);return Ok;
    }
    case Call::AppRegistryControl: {
        AppRegistryRequest q{};if(!request(arg,q))return BadAddress;
        if(q.operation==AppLaunchRegistered)return registryControlImpl(arg,ctx);
        storageCall(true);uint32_t rc=Busy;
        if(acquireStorageGuard()){rc=registryControlImpl(arg,ctx);releaseStorageGuard();}storageCall(false);return rc;
    }
            case Call::AssociationResolve: {
        AssociationLookup query{};char name[MaxName];Path target;
        if(!request(arg,query)||!string(query.name,name,sizeof name)||!output<AssociationTarget>(query.out))return BadAddress;
        if(!resolveAssociation(name,target))return NoPeer;
        AssociationTarget result{};memcpy(result.path,target.text(),strlen(target.text())+1);put(query.out,result);return Ok;
    }
    case Call::ApplicationMetadata: {
        ApplicationMetadataRequest r{};if(!request(arg,r)||!output<ApplicationMetadataResult>(r.out))return BadAddress;
        Path p;if(auto e=path(r.path,p))return e;
        module::PortableMetadata meta{};
        storageCall(true);
        const bool found=app::readApplicationMetadata(ctx.services->fs,p,meta);
        storageCall(false);
        if(!found)return NoPeer;
        ApplicationMetadataResult result{};memcpy(result.name,meta.name,sizeof result.name);result.art=meta.art;
        put(r.out,result);return Ok;
    }
    case Call::AssociationRead:
        if(!output<AssociationSnapshot>(arg))return BadAddress;
        put(arg,associationSnapshot());return Ok;
    case Call::AssociationWrite: {
        if(ctx.program!=module::Id::AssociationConfig)return Denied;
        AssociationSnapshot snapshot{};if(!request(arg,snapshot))return BadAddress;
        return saveAssociations(snapshot);
    }
    case Call::SettingsCatalog:
        if(!output<SettingsCatalog>(arg))return BadAddress;
        memcpy(reinterpret_cast<void*>(arg),settingsCatalog(),SettingsCatalogCapacity);return Ok;
    case Call::SettingsLaunch: {
        Path p;if(auto e=path(arg,p))return e;
        // The broker, not the aggregator, resolves and authorizes the provider.
        return launchSettingsProvider(app::file_open::installed(p));
    }
    case Call::SettingsEmbed: {
        SettingsEmbedRequest r{};if(!request(arg,r))return BadAddress;
        Path p;if(auto e=path(r.path,p))return e;
        return embedSettingsProvider(app::file_open::installed(p),r.index);
    }
    case Call::SettingsHosted:return settingsHosted();
    case Call::SettingsSelect:return selectSettingsPage(arg);
    case Call::SmpInfo: {if(!output<smp::Info>(arg))return BadAddress;auto r=smpInfo();put(arg,r);return Ok;}
    case Call::SmpCpuStats: {if(!output<smp::CpuStats>(arg))return BadAddress;smp::CpuStats r{};smpCpuStats(r);put(arg,r);return Ok;}
    case Call::SmpCompute: {
        smp::Compute r{};if(!request(arg,r)||!output<smp::Compute>(arg))return BadAddress;
        uint32_t result=smpCompute(currentTask(),r);if(result==Ok){put(arg,r);logNumber("SMP JOB pid=",currentTask());logNumber(" cpu=",r.cpu);serial("\r\n");}return result;
    }
    case Call::Current: return currentTask();
    case Call::Allocate: return reinterpret_cast<uint32_t>(appMemory.allocate(arg));
    case Call::Release: return appMemory.release(reinterpret_cast<void*>(arg));
    case Call::Stats:
        if (!output<MemoryStats>(arg)) return 0;
        appMemory.stats(reinterpret_cast<MemoryStats*>(arg)); return 1;
    case Call::MemoryDetails: {
        if(!output<MemoryDetails>(arg))return BadAddress;
        MemoryDetails details{};memoryDetails(details);put(arg,details);return Ok;
    }
    case Call::Sleep: return userSleep(arg);
    case Call::Log: {
        char text[MaxLog]; if (!string(arg,text,sizeof(text))) return 0;
        runtime.log(text); return 1;
    }
    case Call::Ticks: return hal::ticks();
    case Call::StopRequested: return userStopping();
    case Call::ThemeState: return arg?BadArgument:themeState();
    case Call::UiProfile: return arg?BadArgument:uiProfile();
    case Call::UiIconRead: {
        LibraryView v{};
        if(!uiEnabled(uiProfile()) || !uiClient(ctx.program,ctx.caps) ||
           libraryInfo(module::Id::UiFx,module::Abi,v)!=Ok)return Denied;
        UiIconRequest r{};
        if(!request(arg,r)||!output<uint32_t>(r.out))return BadAddress;
        if(r.id>=UIFX_RESOURCE_COUNT||r.capacity!=UIFX_SVG_LIMIT)return BadArgument;
        if(!span(r.buffer,r.capacity,true))return BadAddress;
        static constexpr const char* paths[]={
#define UI_ICON(id,name) "C:\\OS\\Icons\\" name,
#include "core/ui_icons.def"
#undef UI_ICON
        };
        Path p;Entry e{};char data[UIFX_SVG_LIMIT];size_t n=0;
        auto* disk=kernelFiles();
        if(!disk||Path::parse(paths[r.id],p)!=Error::ok)return Unavailable;
        storageCall(true);
        const auto rc=disk->stat(p,e);
        if(rc==Error::ok&&!e.directory&&e.size&&e.size<=r.capacity){
            if(disk->read(p,data,size_t(e.size),n)!=Error::ok||n!=e.size)n=0;
        }else if(rc==Error::ok&&!e.directory&&e.size>r.capacity)n=UIFX_SVG_LIMIT+1;
        storageCall(false);
        if(n&&n<=r.capacity){
            memcpy(reinterpret_cast<void*>(r.buffer),data,n);
#ifdef OS_UI_METRICS
            runtime.log("UI ICON disk SVG\n");
#endif
        }
        put(r.out,uint32_t(n));return Ok;
    }
    case Call::UiReject: {
        // Only a mapped, built-in rendering client can report an ABI failure.
        LibraryView v{};
        if(arg || ctx.program==module::Id::External || !uiClient(ctx.program,ctx.caps) ||
           libraryInfo(module::Id::UiFx,module::Abi,v)!=Ok)return Denied;
        uiFallback("interface");return Ok;
    }
    case Call::Version: return Abi;
    case Call::Capabilities: return ctx.caps;
    case Call::DriverCatalog:
        if(!output<os::driver::Catalog>(arg))return BadAddress;
        put(arg,driverCatalog());return Ok;
    case Call::DriverRecord: {
        os::driver::ReadRequest r{};
        if(!request(arg,r)||!output<os::driver::Record>(r.out))return BadAddress;
        os::driver::Record data{};
        if(!driverRecord(r.index,data))return BadArgument;
        put(r.out,data);return Ok;
    }
    case Call::DriverConfigure: {
        if(ctx.program!=module::Id::DeviceManager)return Denied;
        os::driver::SetRequest r{};if(!request(arg,r))return BadAddress;
        storageCall(true);uint32_t rc=Busy;
        if(acquireStorageGuard()){rc=configureDriver(r);releaseStorageGuard();}
        storageCall(false);return rc;
    }
    case Call::PowerStatus:
        if(!output<os::power::Status>(arg))return BadAddress;
        put(arg,hal::powerStatus());return Ok;
    case Call::PowerRequest:
        if(ctx.program!=module::Id::PowerConfig)return Denied;
        if(arg!=os::power::PowerOff&&arg!=os::power::Restart)return BadArgument;
        if(!canRequestPower())return Busy;
        if(!hal::requestPower(arg))return Unavailable;
        userExit(uint32_t(app::Action::Shutdown));
    case Call::DeviceCatalog:
        if(!output<os::device::Catalog>(arg))return BadAddress;
        put(arg,deviceCatalog());return Ok;
    case Call::PnpStatus: {
        if(!output<pnp::Status>(arg))return BadAddress;
        const auto status=pnpStatus();put(arg,status);observePnp(status.revision);return Ok;
    }
    case Call::ResourceCatalog:
        if(!output<resource::Catalog>(arg))return BadAddress;
        put(arg,resourceCatalog());return Ok;
    case Call::ResourceRecord: {
        resource::ReadRequest r{};
        if(!request(arg,r)||!output<resource::Record>(r.out))return BadAddress;
        resource::Record data{};
        if(!resourceRecord(r.index,data))return BadArgument;
        put(r.out,data);return Ok;
    }
    case Call::DeviceRecord: {
        os::device::ReadRequest r{};
        if(!request(arg,r)||!output<os::device::Record>(r.out))return BadAddress;
        os::device::Record data{};
        if(!deviceRecord(r.index,data))return BadArgument;
        put(r.out,data);return Ok;
    }
    case Call::PanelReceive: {
        if(!output<PanelRequest>(arg))return BadAddress;
        PanelRequest r{};const auto rc=panelReceive(r);if(rc==Ok)put(arg,r);return rc;
    }
    case Call::PanelReply: {
        PanelResponse r{};if(!request(arg,r))return BadAddress;
        return panelReply(r);
    }
    case Call::DisplayReceive: {
        if(!output<DisplayRequest>(arg))return BadAddress;
        DisplayRequest r{};const auto rc=displayReceive(r);if(rc==Ok)put(arg,r);return rc;
    }
    case Call::DisplayReply: {
        DisplayResponse r{};if(!request(arg,r))return BadAddress;
        return displayReply(r);
    }
    case Call::WmReceive: {
        if(!output<WmRequest>(arg))return BadAddress;
        WmRequest r{};const auto rc=wmReceive(r);if(rc==Ok)put(arg,r);return rc;
    }
    case Call::WmReply: {
        WmResponse r{};if(!request(arg,r))return BadAddress;return wmReply(r);
    }
    case Call::LibraryOpen: case Call::LibraryInfo: {
        LibraryRequest r;if(!request(arg,r) || !output<LibraryView>(r.out))return BadAddress;
        LibraryView view{};
        const auto id=static_cast<module::Id>(r.module); if((ctx.caps&PanelService) && id!=module::Id::Gdi && id!=module::Id::UiFx)return Denied;
        if(id==module::Id::UiFx && (!uiClient(ctx.program,ctx.caps) ||
           (call==Call::LibraryOpen && !uiEnabled(uiProfile()))))return Denied;
        if(id==module::Id::UiFx && call==Call::LibraryOpen && r.abi==module::Abi){
            // Match the retained document surface admission policy. Direct
            // rendering cannot consume a coverage mask without a canvas.
            MemoryStats stats{};appMemory.stats(&stats);
            if(stats.totalKiB<4096){uiFallback("memory");return OutOfMemory;}
        }
        if(id==module::Id::ClipboardLib && (ctx.caps&(Ipc|Shared))!=(Ipc|Shared))return Denied;
        const auto rc=call==Call::LibraryOpen?libraryOpen(id,r.abi,view):libraryInfo(id,r.abi,view);
        if(id==module::Id::UiFx && call==Call::LibraryOpen && r.abi==module::Abi && rc!=Ok && rc!=Interrupted)
            uiFallback(rc==NoPeer?"missing":rc==OutOfMemory?"memory":rc==InvalidImage?"ABI":
                       rc==BadArgument?"image":"unavailable");
        if(rc==Ok)put(r.out,view);
        return rc;
    }
    default: break;
    }
    if (cap==Ipc) return messaging(call,arg,ctx.program);
    if (cap==Shared) return sharing(call,arg);
    if (cap==Sync) return synchronizing(call,arg);
    if (cap==Applications || call==Call::AppInfo || call==Call::AppArguments) return applicationCalls(call,arg);
    if (!ctx.services || !ctx.session) return Unavailable;
    if(call==Call::FileWatch)return files(call,arg,ctx.services->fs,module::fileOpsProgram(ctx.program)); // no live storage transaction while waiting
    if (cap==ReadFiles || cap==WriteFiles) {
        if((call==Call::FileTransfer || call==Call::FileMutation || call==Call::FileGuarded) && !module::fileOpsProgram(ctx.program))return Denied;
        storageCall(true);
        uint32_t result;
        if(call==Call::FileGuarded){
            GuardedFileRequest r{};
            if(!request(arg,r) || !output<GuardedFileRequest>(arg))result=BadAddress;
            else if(!acquireStorageGuard())result=Busy;
            else {
                const auto op=Call(r.operation);
                r.before=fileRevision();
                if(r.before!=r.expected)result=code(Error::conflict);
                else if(op==Call::FileTransfer || op==Call::FileMutation || op==Call::FileMkdir || op==Call::FileRemove || op==Call::FileCreate)
                    result=files(op,r.argument,ctx.services->fs,true);
                else result=BadArgument;
                r.actual=fileRevision();put(arg,r);releaseStorageGuard();
            }
        } else result=files(call,arg,ctx.services->fs,module::fileOpsProgram(ctx.program));
        storageCall(false);
        return result;
    }
    if (cap==Surfaces) {
        if((ctx.caps&PanelService) && !panelDrawActive())return Denied;
        if(call==Call::SurfaceFont) {
            if(!span(arg,SurfaceFontBytes,true))return BadAddress;
            if(!ctx.services->display->fontRows)return Unavailable;
            ctx.services->display->fontRows(reinterpret_cast<uint8_t*>(arg));return Ok;
        }
        SurfaceAcquireRequest acquire{};SurfaceSubmitRequest submit{};SurfaceReleaseRequest release{};SurfaceView view{};
        uint32_t window=0,token=0;
        if(call==Call::SurfaceAcquire){if(!request(arg,acquire)||!output<SurfaceView>(acquire.out))return BadAddress;window=acquire.window;}
        else if(call==Call::SurfaceSubmit){if(!request(arg,submit))return BadAddress;window=submit.window;}
        else {if(!request(arg,release))return BadAddress;window=release.window;token=release.token;}
        const auto rc=(ctx.caps&Documents)?documentSurface(ctx,call,window,token,&submit,&view):
            module::windowProgram(ctx.program)?windowSurface(*ctx.services,call,window,token,&submit,&view):systemSurfaceCall(ctx,call,window,token,&submit,&view);
        if(rc==Ok && call==Call::SurfaceAcquire){if(!output<SurfaceView>(acquire.out))return BadAddress;put(acquire.out,view);}
        return rc;
    }
    if (cap==Windows) return windowCalls(call,arg,ctx);
    if (cap==Documents) return documentCall(call,arg,ctx);
    if (cap==SystemUI) return systemUI(call,arg,ctx);
    if (cap==UI) {
        // The graphical shell is the only system client that paints the full
        // display. Desktop/Settings have console access, including projection.
        if(ctx.caps&SystemUI) {
            const bool shell=ctx.program==module::Id::Desktop;

            if((shell && call==Call::ConsoleField) ||
               (!shell && (call==Call::VideoFill || call==Call::VideoText || call==Call::Present)) ||
                 (module::settingsClient(ctx.program) && app::nativeWindow(*ctx.services,*ctx.session,ctx.program) && (call==Call::ConsoleField || call==Call::InputEvent)))return Denied;
        }
        return ui(call,arg,*ctx.services,*ctx.session,ctx.program==module::Id::Desktop);
    }
    if (cap==Devices) return device(call,arg,*ctx.services);
    return management(call,arg,ctx.program);
}
}
