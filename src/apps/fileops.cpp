#include "apps/user_api.hpp"
#include "apps/user_libraries.hpp"
#define OS_FILEOPS_GUARD
#include "apps/fileops_tree.hpp"
#include "apps/recycle_api.hpp"
#include "core/fileops_protocol.hpp"
#include "core/drag_drop.hpp"
#include "core/clipboard_store.hpp"
#include "apps/desktop_items.hpp"
#include <string.h>
inline void* operator new(size_t,void* p) noexcept{return p;}

namespace {
using namespace os;
using namespace os::user;
using namespace os::fileops;
struct Batch;
struct HistoryRecord;
struct Job {
    Status status{};
    Path source,destination;
    TransferState transfer{};
    tree::Plan* plan{};
    Job* next{};
    Batch* batch{};
    uint32_t ended{},sampleTick{},watch{},entryFlags{},historyEpoch{},historyIndex{},busySince{};
    Path recycleSlot;
    uint64_t sampleDone{},rate{};
};
struct Batch {
    Batch* next{};
    Status result{};
    clipboard::Snapshot snapshot{};
    unsigned pending{},planning{};
    bool rejected{},interactive{},mutation{};
    uint32_t policy{};
    uint32_t ended{};
    HistoryRecord* history{};
    bool redo{};
};
Job *head{},*tail{},*cursor{},*priority{};
Batch* batches{};
clipboard::Api clip{};
uint32_t lastId{};
constexpr unsigned ActiveFiles=8; // scratch files, not queued jobs
constexpr uint32_t HistoryTicks=6000;
// Independent of the transient transfer queue. Variable-length records keep
// the common case small even on low-memory machines. Session lifetime only.
constexpr uint32_t HistoryBudget=256*1024,HistoryActions=32;
struct HistoryEntry {uint32_t kind,source,destination;char slot[32];};
struct HistoryRecord {
    HistoryRecord* next;uint32_t bytes,count;
    HistoryEntry* entries(){return reinterpret_cast<HistoryEntry*>(this+1);}
    const char* path(uint32_t offset)const{return reinterpret_cast<const char*>(this)+offset;}
};
HistoryRecord *undoStack{},*redoStack{},*activeHistory{};
uint32_t historyBytes{},historyEpoch=1,historyRevision{};
bool historyBlocked{},historyInitialized{};
unsigned stackCount(HistoryRecord* r){unsigned n=0;for(;r;r=r->next)++n;return n;}
void freeHistory(HistoryRecord* r){historyBytes-=r->bytes;release(r);}
void clearHistory(HistoryRecord*& r){while(r){auto* p=r;r=r->next;freeHistory(p);}}
void historyBarrier(){
    clearHistory(undoStack);clearHistory(redoStack);if(!++historyEpoch)++historyEpoch;
    historyBlocked=true;log("FILEOPS HISTORY INVALIDATED\r\n");
}
uint32_t historyCheck(){
    FileWatchResult w{};const auto rc=fileWatch(0,FileWatchDrives,w,0);if(rc!=Ok)return rc;
    if(historyInitialized && w.revision!=historyRevision)historyBarrier();
    historyRevision=w.revision;historyInitialized=true;return Ok;
}
uint32_t guardedCall(Call op,uint32_t arg,bool cleanup=false){
    if(!historyInitialized){auto rc=historyCheck();if(rc!=Ok)return rc;}
    unsigned revisionRetries=0;
    for(unsigned waits=0;;){
        GuardedFileRequest r{uint32_t(op),arg,historyRevision,historyRevision,historyRevision};
        const auto rc=invoke(Call::FileGuarded,address(&r));
        if(r.before!=r.expected){historyBarrier();historyRevision=r.actual;
            if((activeHistory || op==Call::FileCreate || op==Call::FileMutation) && !cleanup)return uint32_t(Error::conflict);
            if(++revisionRetries>=2)return uint32_t(Error::conflict);
            continue;
        }
        historyRevision=r.actual;
        if(rc==uint32_t(Error::busy)||rc==Busy){
            if(op==Call::FileTransfer&&!cleanup)return uint32_t(Error::busy);
            // The guarded syscall has already released storage. No progress
            // or history revision is advanced for a rejected WAL claim.
            if(++waits<128&&sleep(1))continue;
        }
        return rc;
    }
}
uint32_t historyKind(const Job& j){
    const auto f=j.status.flags;
    if(f&(DeleteJob|PurgeJob|RestoreJob|Overwrite))return 0;
    if(f&TrashJob)return HistoryTrash;if(f&RenameJob)return HistoryRename;
    return f&Move?HistoryMove:HistoryCopy;
}
void evictOldest(){
    HistoryRecord** p=&undoStack;if(!*p)return;while((*p)->next)p=&(*p)->next;
    auto* last=*p;*p=nullptr;freeHistory(last);
}
// Record only fully committed, non-overwriting transactions. A partial or
// irreversible change is a history barrier, not an invitation to undo an
// older action against an unknown filesystem state.
void remember(Job* first,Batch* batch){
    unsigned count=0;uint32_t bytes=sizeof(HistoryRecord);bool effects=false,safe=true;
    for(auto* j=first;j;j=batch?j->next:nullptr){if(batch && j->batch!=batch)continue;
        effects|=(j->status.flags&Committed)!=0;
        if(j->status.state!=Complete || !historyKind(*j) || j->historyEpoch!=historyEpoch)safe=false;
        const auto n=uint32_t(sizeof(HistoryEntry)+strlen(j->source.text())+strlen(j->destination.text())+2);
        if(n>HistoryBudget || bytes>HistoryBudget-n)safe=false;else bytes+=n;
        ++count;
    }
    if(!effects){for(auto* j=first;j;j=batch?j->next:nullptr)if((!batch || j->batch==batch) &&
        (j->status.result==uint32_t(Error::recovery) || j->status.result==uint32_t(Error::io))){historyBarrier();break;}return;}
    if(!safe || !count){historyBarrier();return;}
    clearHistory(redoStack);
    while(undoStack && (historyBytes>HistoryBudget-bytes || stackCount(undoStack)>=HistoryActions))evictOldest();
    auto* record=static_cast<HistoryRecord*>(allocate(bytes));if(!record){historyBarrier();return;}
    record->next=undoStack;record->bytes=bytes;record->count=count;historyBytes+=bytes;
    unsigned i=0;uint32_t offset=sizeof(HistoryRecord)+count*sizeof(HistoryEntry);
    for(auto* j=first;j;j=batch?j->next:nullptr){if(batch && j->batch!=batch)continue;
        auto& e=record->entries()[i++];e={};e.kind=historyKind(*j);e.source=offset;
        auto n=unsigned(strlen(j->source.text()))+1;memcpy(reinterpret_cast<char*>(record)+offset,j->source.text(),n);offset+=n;
        e.destination=offset;n=unsigned(strlen(j->destination.text()))+1;memcpy(reinterpret_cast<char*>(record)+offset,j->destination.text(),n);offset+=n;
        if(j->recycleSlot.drive())memcpy(e.slot,j->recycleSlot.text(),strlen(j->recycleSlot.text())+1);
    }
    undoStack=record;historyBlocked=false;log("FILEOPS HISTORY RECORDED\r\n");
}
Job* find(uint32_t id){for(auto* j=head;j;j=j->next)if(j->status.id==id)return j;return nullptr;}
Batch* findBatch(uint32_t id){for(auto* b=batches;b;b=b->next)if(b->result.id==id)return b;return nullptr;}
void freePlan(Job& j){if(j.plan){j.plan->clear();release(j.plan);j.plan=nullptr;}}
void destroy(Job* j){freePlan(*j);release(j);}
void append(Job* j){j->next=nullptr;if(tail)tail->next=j;else head=j;tail=j;if(!cursor)cursor=j;}
void discard(Job* job){
    Job* previous=nullptr;for(auto* j=head;j;previous=j,j=j->next)if(j==job){
        if(previous)previous->next=j->next;else head=j->next;if(tail==j)tail=previous;
        if(cursor==j)cursor=j->next?j->next:head;if(priority==j)priority=nullptr;destroy(j);return;
    }
}
void discardBatch(Batch* batch){Batch** p=&batches;while(*p && *p!=batch)p=&(*p)->next;if(*p){*p=batch->next;release(batch);}}
void prune(){
    const auto now=ticks();
    for(auto* j=head;j;){auto* next=j->next;if(!j->batch && terminal(j->status.state) && now-j->ended>=HistoryTicks)discard(j);j=next;}
    for(auto* b=batches;b;){auto* next=b->next;if(!b->pending && now-b->ended>=HistoryTicks)discardBatch(b);b=next;}
}
bool currentPaths(Job& j,Path& a,Path& b){
    if(!j.plan){a=j.source;b=j.destination;return true;}
    return j.plan->work && tree::path(j.source,j.plan->work,a) && tree::path(j.destination,j.plan->work,b);
}
bool transferBusy(uint32_t rc){return rc==uint32_t(Error::busy)||rc==Busy;}
uint32_t transferResult(Job& j,uint32_t rc){
    if(!transferBusy(rc)){j.busySince=0;return rc;}
    const auto now=ticks();
    if(!j.busySince)j.busySince=now+1;
    // Bound persistent contention in wall-clock ticks, not a busy loop in
    // the IPC handler. Every retry gives other jobs and queries a turn.
    return uint32_t(now-(j.busySince-1))>=3000?Timeout:rc;
}
uint32_t transfer(Job& j,TransferPhase phase){
    Path a,b;if(!currentPaths(j,a,b))return BadArgument;
    const FileTransferRequest r{address(a.text()),address(b.text()),uint32_t(phase),
        (j.status.flags&Move)!=0,(j.status.flags&Overwrite)!=0,address(&j.transfer)};
    const auto rc=guardedCall(Call::FileTransfer,address(&r),phase==TransferPhase::Abort);
    if(!j.plan)j.status.total=j.transfer.total;
    j.status.done=(j.plan?j.plan->finished:0)+j.transfer.done;
    if(j.transfer.committed)j.status.flags|=Committed;
    return phase==TransferPhase::Abort?rc:transferResult(j,rc);
}
void finish(Job& j,uint32_t state,uint32_t result){
    if(terminal(j.status.state))return;
    if(j.transfer.temporary[0] && !j.transfer.committed && result!=uint32_t(Error::recovery)){
        const auto cleanup=transfer(j,TransferPhase::Abort);
        if(cleanup!=Ok){state=Failed;result=uint32_t(Error::recovery);}
    }
    if(j.batch){
        if(j.status.flags&Planning){--j.batch->planning;if(state!=Skipped)j.batch->rejected=true;}
        if(j.batch->history && state!=Complete)j.batch->rejected=true;
        --j.batch->pending;
        if(state!=Complete && j.batch->result.result==Ok)j.batch->result.result=result==Ok?Interrupted:result;
    }
    if(priority==&j)priority=nullptr;j.rate=0;
    j.status.flags&=~uint32_t(Planning);j.status.state=state;j.status.result=result;j.ended=ticks();
    if(!j.batch)remember(&j,nullptr);
    freePlan(j);
}
bool bounded(const char* p){for(unsigned i=0;i<MaxPath;++i)if(!p[i])return true;return false;}
uint32_t validateShared(uint32_t handle,uint32_t sender,uint32_t rights,SharedView& view,uint32_t bytes=sizeof(Paths)){
    SharedRecord rec{};auto rc=sharedInfo(handle,rec);
    if(rc!=Ok)return rc;
    if(rec.owner!=sender || (rec.granted&rights)!=rights)return Denied;
    if(rec.bytes!=bytes)return BadArgument;
    return sharedMap(handle,rights,view);
}
uint32_t readPaths(const Request& r,uint32_t sender,Paths& p){
    SharedView view{};auto rc=validateShared(r.shared,sender,SharedRead,view);if(rc!=Ok)return rc;
    memcpy(&p,reinterpret_cast<const void*>(view.address),sizeof p);
    return sharedUnmap(r.shared);
}
bool collides(const Job& a,const Job& b){
    if(tree::overlap(a.destination,b.destination) || tree::overlap(a.destination,b.source) || tree::overlap(b.destination,a.source))return true;
    return ((a.status.flags|b.status.flags)&Move) && tree::overlap(a.source,b.source);
}
bool occupied(const Path& target,const Job* exclude,Job* prepared){
    for(auto* j=head;j;j=j->next)if(j!=exclude && !terminal(j->status.state) && tree::overlap(j->destination,target))return true;
    for(auto* j=prepared;j;j=j->next)if(tree::overlap(j->destination,target))return true;
    return false;
}
uint32_t uniqueSibling(const Path& original,Path& dest,const Job* exclude,Job* prepared,bool directory){
    Path parent;if(original.child("..",parent)!=Error::ok)return BadArgument;
    const char* name=original.name();const char* ext=name+strlen(name);
    if(!directory)for(const char* p=name+1;*p;++p)if(*p=='.')ext=p;
    const unsigned base=unsigned(ext-name),suffix=unsigned(strlen(ext));
    for(unsigned n=2;n<1000000;++n){
        char label[MaxName],digits[10];unsigned k=0,v=n;do{digits[k++]=char('0'+v%10);v/=10;}while(v);
        if(base+suffix+k+9>=sizeof label)return uint32_t(Error::tooLong);
        memcpy(label,name,base);memcpy(label+base," (copy ",7);unsigned i=base+7;
        while(k)label[i++]=digits[--k];label[i++]=')';memcpy(label+i,ext,suffix+1);
        if(parent.child(label,dest)!=Error::ok)return uint32_t(Error::tooLong);
        FileInfo f{};const auto rc=tree::stat(dest,f);
        if(rc==tree::missing && !occupied(dest,exclude,prepared))return Ok;
        if(rc!=Ok && rc!=tree::missing)return rc;
    }
    return Busy;
}
uint32_t prepare(Job& j,const Path& src,const Path& dest,uint32_t flags,bool paste,bool keep,Job* prepared,bool interactive=false){
    FileInfo input{},output{};auto rc=tree::canonical(src,j.source,false,&input);
    if(rc!=Ok)return rc;
    rc=tree::canonical(dest,j.destination,true);if(rc!=Ok)return rc;
    if(j.source.root() || j.destination.root() || tree::scratch(j.source.name()) || tree::scratch(j.destination.name()) || app::systemPath(j.destination) || app::recyclePath(j.source) || app::recyclePath(j.destination))return Denied;
    const bool directory=(input.flags&Directory)!=0,move=(flags&Move)!=0;
    if(move && tree::protectedEntry(j.source,input))return Denied;
    Path parent;if(j.destination.child("..",parent)!=Error::ok)return BadArgument;
    if(directory && tree::contains(j.source,parent))return BadArgument;
    const auto exists=tree::stat(j.destination,output);
    if(exists!=Ok && exists!=tree::missing)return exists;
    if(keep && (exists==Ok || occupied(j.destination,nullptr,prepared))){
        // Keep-both is explicit, including a copy in the same parent.
        if(move && tree::contains(j.source,j.destination))return BadArgument;
        Path alternative;rc=uniqueSibling(j.destination,alternative,nullptr,prepared,directory);if(rc!=Ok)return rc;j.destination=alternative;
    }else {
        const bool same=tree::contains(j.source,j.destination) && tree::contains(j.destination,j.source);
        if((tree::contains(j.source,j.destination) || (directory && tree::contains(j.destination,j.source))) && !(interactive && same && !move))return BadArgument;
        if(paste && exists==Ok && !interactive)return uint32_t(Error::exists);
    }
    j.status.flags=(flags&~uint32_t(StartPaused))|(directory?uint32_t(DirectoryJob|Planning):0u);
    if(directory)j.status.flags&=~uint32_t(Overwrite);
    if(interactive && exists==Ok)j.status.flags|=ConflictHint;
    j.status.total=directory?0:input.size;
    for(auto* old=head;old;old=old->next)if((!terminal(old->status.state) || old->batch) && collides(j,*old))return Busy;
    for(auto* old=prepared;old;old=old->next)if(collides(j,*old))return BadArgument;
    return Ok;
}
Job* newJob(){auto* mem=allocate(sizeof(Job));if(!mem)return nullptr;auto* j=new(mem) Job{};j->historyEpoch=historyEpoch;return j;}
uint32_t submit(const Request& r,uint32_t sender,Status& out){
    if(lastId==0x7fffffffu)return Unavailable;
    Paths p{};auto rc=readPaths(r,sender,p);if(rc!=Ok)return rc;
    Path src,dest;
    if(!bounded(p.source) || !bounded(p.destination) || Path::parse(p.source,src)!=Error::ok || Path::parse(p.destination,dest)!=Error::ok)return BadArgument;
    auto* j=newJob();if(!j)return OutOfMemory;
    rc=prepare(*j,src,dest,r.flags,false,false,nullptr);
    if(rc!=Ok){destroy(j);return rc;}
    j->status.id=++lastId;j->status.state=(r.flags&StartPaused)?Paused:Queued;j->status.owner=sender;append(j);out=j->status;return Ok;
}
// Atomic enqueue. Directory plans run asynchronously and the whole batch
// waits for every plan to succeed before any file or directory is published.
uint32_t enqueuePaths(uint32_t sender,Status& out,const clipboard::Snapshot& snap,const Path& dir,char* data,uint32_t rc,uint32_t effect,bool keep,bool interactive){
    Job *first=nullptr,*last=nullptr;unsigned n=0,planning=0;uint32_t pos=0;
    bool hasConflict=false;
    while(rc==Ok && n<snap.info.items){
        uint32_t end=pos;while(end<snap.info.bytes && data[end])++end;
        Path src,actual,dest;FileInfo f{};
        if(end==snap.info.bytes || Path::parse(data+pos,src)!=Error::ok || src.root()){rc=BadArgument;break;}
        rc=tree::canonical(src,actual,false,&f);if(rc!=Ok)break;
        if(dir.child(actual.name(),dest)!=Error::ok){rc=BadArgument;break;}
        auto* j=newJob();if(!j){rc=OutOfMemory;break;}
        if(effect==drag::Link){
            if(app::desktop::shortcut(actual.name()) || app::recyclePath(actual)){destroy(j);rc=Denied;break;}
            char name[MaxName]{};const auto len=strlen(actual.name());
            if(len+4>=sizeof name){destroy(j);rc=BadArgument;break;}
            memcpy(name,actual.name(),len);memcpy(name+len,".lnk",5);
            if(dir.child(name,dest)!=Error::ok){destroy(j);rc=BadArgument;break;}
            Path unique=dest;FileInfo exists{};rc=tree::stat(dest,exists);
            if(rc==tree::missing && !occupied(dest,nullptr,first))rc=Ok;
            else if(rc==Ok || rc==tree::missing)rc=uniqueSibling(dest,unique,nullptr,first,false);
            if(rc==Ok){j->source=actual;j->destination=unique;j->status.flags=LinkJob;
                j->status.total=sizeof(app::desktop::LinkHeader)-1+strlen(actual.text())+1;
                for(auto* old=head;old;old=old->next)if((!terminal(old->status.state)||old->batch)&&collides(*j,*old)){rc=Busy;break;}}
        }else{
            const bool move=effect==drag::Move || (effect==drag::Default && !snap.service && actual.drive()==dir.drive());
            rc=prepare(*j,actual,dest,move?uint32_t(Move):0u,true,keep,first,interactive);
        }
        if(rc!=Ok){destroy(j);break;}
        if(j->status.flags&Planning)++planning;
        if(j->status.flags&ConflictHint)hasConflict=true;
        if(last)last->next=j;else first=j;last=j;++n;pos=end+1;
    }
    release(data);if(rc==Ok && !snap.service){const auto epoch=historyEpoch;rc=historyCheck();if(rc==Ok && historyEpoch!=epoch)rc=uint32_t(Error::conflict);}
    Batch* batch=nullptr;if(rc==Ok && n==snap.info.items && pos==snap.info.bytes){auto* mem=allocate(sizeof(Batch));if(mem)batch=new(mem) Batch{};else rc=OutOfMemory;}
    if(!batch){while(first){auto* next=first->next;destroy(first);first=next;}return rc==Ok?BadArgument:rc;}
    if(snap.service)batch->snapshot=snap;batch->pending=n;batch->planning=planning;batch->interactive=interactive;
    batch->result={lastId+1,Queued,0,Ok,sender,n,0,0};batch->next=batches;batches=batch;
    for(auto* j=first;j;){auto* next=j->next;j->batch=batch;j->status.id=++lastId;j->status.state=Queued;j->status.owner=sender;append(j);j=next;}
    out=batch->result;if(hasConflict)out.flags|=ConflictHint;log(snap.service?"FILEOPS PASTE QUEUED\r\n":"FILEOPS DROP QUEUED\r\n");return Ok;
}
uint32_t paste(const Request& r,uint32_t sender,Status& out){
    if(!clipboard::validApi(clip)){auto rc=openClipboard(clip);if(rc!=Ok)return rc;}
    clipboard::Snapshot snap{};auto rc=clip.query(&snap);if(rc!=Ok)return rc;
    if(snap.service!=r.flags || snap.info.generation!=r.id)return clipboard::Stale;
    if(snap.info.format!=clipboard::Paths || !snap.info.items || lastId>0x7fffffffu-snap.info.items)return BadArgument;
    for(auto* b=batches;b;b=b->next)if(b->pending && b->snapshot.info.intent==clipboard::Cut && b->snapshot.service==snap.service && b->snapshot.info.generation==snap.info.generation)return Busy;
    Paths paths{};rc=readPaths(r,sender,paths);if(rc!=Ok)return rc;
    Path raw,dir;FileInfo info{};
    if(paths.source[0] || !bounded(paths.destination) || Path::parse(paths.destination,raw)!=Error::ok)return BadArgument;
    rc=tree::canonical(raw,dir,false,&info);if(rc!=Ok)return rc;
    if(app::systemPath(dir) || app::recyclePath(dir))return Denied;if(!(info.flags&Directory))return BadArgument;
    auto* data=static_cast<char*>(allocate(snap.info.bytes));if(!data)return OutOfMemory;
    rc=clip.readPaths(&snap,data,snap.info.bytes,nullptr);
    return enqueuePaths(sender,out,snap,dir,data,rc,snap.info.intent==clipboard::Cut?drag::Move:drag::Copy,
        r.command==PasteKeepBoth,r.command==PasteInteractive);
}
uint32_t dropGroup(const Request& r,uint32_t sender,Status& out){
    if(lastId>0x7fffffffu-r.id)return Unavailable;
    SharedView v{};auto rc=validateShared(r.shared,sender,SharedRead,v,r.flags);if(rc!=Ok)return rc;
    DropGroupHeader h{};memcpy(&h,reinterpret_cast<const void*>(v.address),sizeof h);
    const uint32_t bytes=r.flags-sizeof h;
    auto* data=static_cast<char*>(allocate(bytes));if(!data){sharedUnmap(r.shared);return OutOfMemory;}
    memcpy(data,reinterpret_cast<const char*>(v.address)+sizeof h,bytes);sharedUnmap(r.shared);
    Path raw,dir;FileInfo f{};
    if(h.effect>drag::Link || !bounded(h.directory) || Path::parse(h.directory,raw)!=Error::ok ||
       h.revision!=historyRevision || !clipboard::validPaths(reinterpret_cast<const uint8_t*>(data),bytes,r.id)){release(data);return uint32_t(Error::conflict);}
    rc=tree::canonical(raw,dir,false,&f);
    if(rc!=Ok || !(f.flags&Directory) || app::systemPath(dir) || app::recyclePath(dir)){
        release(data);return rc==Ok?Denied:rc;
    }
    clipboard::Snapshot snap{};snap.info.items=r.id;snap.info.bytes=bytes;
    return enqueuePaths(sender,out,snap,dir,data,Ok,h.effect,false,true);
}
constexpr uint32_t MutationFlags=TrashJob|DeleteJob|RenameJob|RestoreJob|PurgeJob;
uint32_t prepareMutation(Job& j,const Path& raw,const Path* dest,uint32_t command,Job* prepared){
    FileInfo f{};Path source=raw,target{};
    const bool fromBin=command==RestoreItem || command==PurgeItem;
    if(fromBin){auto rc=recycle::entry(raw,source,target);if(rc!=Ok)return rc;j.recycleSlot=raw;}
    auto rc=tree::canonical(source,j.source,false,&f);if(rc!=Ok)return rc;
    if(j.source.root() || tree::protectedEntry(j.source,f) || tree::scratch(j.source.name()) ||
       (!fromBin && app::recyclePath(j.source)))return Denied;
    j.entryFlags=f.flags;j.status.total=f.size;j.destination=j.source;
    j.status.flags=command==RecycleGroup?TrashJob:command==DeleteGroup?DeleteJob:command==RenameItem?RenameJob:command==RestoreItem?RestoreJob:PurgeJob;
    if(f.flags&Directory)j.status.flags|=DirectoryJob|Planning;
    if(command==RenameItem || command==RestoreItem){
        if(command==RenameItem){if(!dest)return BadArgument;target=*dest;}
        if(target.drive()!=j.source.drive() || target.root())return BadArgument;
        Path parent,actual,oldParent;FileInfo e{};
        if(target.child("..",parent)!=Error::ok || j.source.child("..",oldParent)!=Error::ok)return BadArgument;
        rc=tree::canonical(parent,actual,false,&e);if(rc!=Ok)return rc;
        if(!(e.flags&Directory) || app::systemPath(actual) || app::recyclePath(actual))return Denied;
        if(command==RenameItem && !app::file_open::same(actual.text(),oldParent.text()))return BadArgument;
        if(actual.child(target.name(),j.destination)!=Error::ok || app::systemPath(j.destination) || app::recyclePath(j.destination))return Denied;
        rc=tree::stat(j.destination,e);if(rc!=tree::missing)return rc==Ok?uint32_t(Error::exists):rc;
        if(tree::overlap(j.source,j.destination))return BadArgument;
    }
    FileWatchResult w{};rc=tree::driveRevision(j.source.drive(),0,w);if(rc!=Ok)return rc;j.watch=w.revision;
    for(auto* old=head;old;old=old->next)if((!terminal(old->status.state) || old->batch) && collides(j,*old))return Busy;
    for(auto* old=prepared;old;old=old->next)if(collides(j,*old))return BadArgument;
    return Ok;
}
uint32_t mutationRequest(const Request& r,uint32_t sender,Status& out){
    if(r.command==RenameItem || r.command==RestoreItem || r.command==PurgeItem){
        Paths p{};auto rc=readPaths(r,sender,p);if(rc!=Ok)return rc;
        Path a,b;if(!bounded(p.source) || !bounded(p.destination) || Path::parse(p.source,a)!=Error::ok ||
            (r.command==RenameItem?Path::parse(p.destination,b)!=Error::ok:p.destination[0]!=0))return BadArgument;
        if(lastId==0x7fffffffu)return Unavailable;
        auto* j=newJob();if(!j)return OutOfMemory;
        rc=prepareMutation(*j,a,r.command==RenameItem?&b:nullptr,r.command,nullptr);if(rc!=Ok){destroy(j);return rc;}
        j->status.id=++lastId;j->status.state=Queued;j->status.owner=sender;append(j);out=j->status;return Ok;
    }
    if(lastId>0x7fffffffu-r.id)return Unavailable;
    SharedView v{};auto rc=validateShared(r.shared,sender,SharedRead,v,r.flags);if(rc!=Ok)return rc;
    // Snapshot the caller's buffer before doing any filesystem work.
    auto* packed=static_cast<char*>(allocate(r.flags));if(!packed){sharedUnmap(r.shared);return OutOfMemory;}
    memcpy(packed,reinterpret_cast<const void*>(v.address),r.flags);sharedUnmap(r.shared);
    Job *first=nullptr,*last=nullptr;unsigned n=0,pos=0,planning=0;
    while(rc==Ok && n<r.id){unsigned end=pos;while(end<r.flags && packed[end])++end;
        Path p;if(end==r.flags || end-pos>=MaxPath || Path::parse(packed+pos,p)!=Error::ok){rc=BadArgument;break;}
        auto* j=newJob();if(!j){rc=OutOfMemory;break;}
        rc=prepareMutation(*j,p,nullptr,r.command,first);if(rc!=Ok){destroy(j);break;}
        if(j->status.flags&Planning)++planning;
        if(last)last->next=j;else first=j;last=j;++n;pos=end+1;
    }
    release(packed);
    Batch* batch=nullptr;if(rc==Ok && n==r.id && pos==r.flags){auto* mem=allocate(sizeof(Batch));if(mem)batch=new(mem) Batch{};else rc=OutOfMemory;}
    if(!batch){while(first){auto* next=first->next;destroy(first);first=next;}return rc==Ok?BadArgument:rc;}
    batch->mutation=true;batch->pending=n;batch->planning=planning;
    batch->result={lastId+1,Queued,0,Ok,sender,n,0,0};batch->next=batches;batches=batch;
    for(auto* j=first;j;){auto* next=j->next;j->batch=batch;j->status.id=++lastId;j->status.state=Queued;j->status.owner=sender;append(j);j=next;}
    out=batch->result;log("FILEOPS DELETE QUEUED\r\n");return Ok;
}
uint32_t replayHistory(bool redo,uint32_t sender,Status& out){
    if(activeHistory)return Busy;
    // Do not insert inverse operations into an unfinished forward transaction.
    for(auto* j=head;j;j=j->next)if(!terminal(j->status.state))return Busy;
    auto rc=historyCheck();if(rc!=Ok)return rc;
    auto*& stack=redo?redoStack:undoStack;auto* record=stack;
    if(!record)return historyBlocked?uint32_t(Error::conflict):Empty;
    if(lastId>0x7fffffffu-record->count)return Unavailable;
    Job *first=nullptr,*last=nullptr;unsigned planning=0;
    for(unsigned k=0;k<record->count && rc==Ok;++k){
        const unsigned i=redo?k:record->count-1-k;auto& e=record->entries()[i];
        Path a,b,slot;if(Path::parse(record->path(e.source),a)!=Error::ok || Path::parse(record->path(e.destination),b)!=Error::ok){rc=Invalid;break;}
        auto* j=newJob();if(!j){rc=OutOfMemory;break;}
        if(e.kind==HistoryCopy || e.kind==HistoryTrash){
            const bool trash=e.kind==HistoryCopy?!redo:redo;
            if(trash)rc=prepareMutation(*j,e.kind==HistoryCopy?b:a,nullptr,RecycleGroup,first);
            else if(Path::parse(e.slot,slot)!=Error::ok)rc=Invalid;
            else rc=prepareMutation(*j,slot,nullptr,RestoreItem,first);
        }else if(e.kind==HistoryRename)rc=prepareMutation(*j,redo?a:b,redo?&b:&a,RenameItem,first);
        else if(e.kind==HistoryMove){
            rc=prepare(*j,redo?a:b,redo?b:a,Move,true,false,first);
            // prepare's noninteractive paste preflight refuses occupied names.
        }else rc=Invalid;
        if(rc!=Ok){destroy(j);break;}
        j->historyIndex=i;j->status.flags|=redo?RedoJob:UndoJob;
        if(j->status.flags&Planning)++planning;
        if(last)last->next=j;else first=j;last=j;
    }
    const auto epoch=historyEpoch;
    if(rc==Ok){rc=historyCheck();if(rc==Ok && historyEpoch!=epoch)rc=uint32_t(Error::conflict);}
    Batch* batch=nullptr;if(rc==Ok){auto* mem=allocate(sizeof(Batch));if(mem)batch=new(mem) Batch{};else rc=OutOfMemory;}
    if(!batch){while(first){auto* next=first->next;destroy(first);first=next;}return rc;}
    stack=record->next;record->next=nullptr;activeHistory=record;
    batch->history=record;batch->redo=redo;batch->mutation=true;batch->pending=record->count;batch->planning=planning;
    batch->result={lastId+1,Queued,redo?RedoJob:UndoJob,Ok,sender,record->count,0,0};batch->next=batches;batches=batch;
    for(auto* j=first;j;){auto* next=j->next;j->batch=batch;j->status.id=++lastId;j->status.state=Queued;j->status.owner=sender;append(j);j=next;}
    out=batch->result;log(redo?"FILEOPS REDO QUEUED\r\n":"FILEOPS UNDO QUEUED\r\n");return Ok;
}
void settleReplay(Batch& b){
    auto* record=b.history;bool effects=false,valid=true;
    for(auto* j=head;j;j=j->next)if(j->batch==&b){
        effects|=(j->status.flags&Committed)!=0;
        valid&=j->historyEpoch==historyEpoch;
        if(j->status.result==uint32_t(Error::io) || j->status.result==uint32_t(Error::recovery))valid=false;
        if(b.result.state==Complete && (j->status.flags&TrashJob)){
            auto& e=record->entries()[j->historyIndex];memcpy(e.slot,j->recycleSlot.text(),strlen(j->recycleSlot.text())+1);
        }
    }
    if(valid && b.result.state==Complete){auto*& dest=b.redo?undoStack:redoStack;record->next=dest;dest=record;historyBlocked=false;
        log(b.redo?"FILEOPS REDO COMPLETE\r\n":"FILEOPS UNDO COMPLETE\r\n");}
    else if(valid && !effects){auto*& original=b.redo?redoStack:undoStack;record->next=original;original=record;
        log("FILEOPS HISTORY RETRYABLE\r\n");}
    else {freeHistory(record);historyBarrier();log("FILEOPS HISTORY INCOMPLETE\r\n");}
    activeHistory=nullptr;b.history=nullptr;
}
Status aggregate(Batch& b){
    if(!b.pending && b.ended)return b.result;
    Status s=b.result;s.state=Running;s.flags=(b.history?(b.redo?RedoJob:UndoJob):0u)|(b.planning?uint32_t(Planning):0u);s.done=s.total=0;
    bool conflict=false,paused=false,complete=true;
    for(auto* j=head;j;j=j->next)if(j->batch==&b){
        s.done+=j->status.done;s.total+=j->status.total;
        if(j->status.state!=Complete)complete=false;
        if(j->status.state==Conflict)conflict=true;
        if(j->status.state==Paused)paused=true;
    }
    if(!b.pending)s.state=complete?Complete:Failed;
    else if(conflict)s.state=Conflict;else if(paused)s.state=Paused;
    return s;
}
void reconcile(){
    for(auto* b=batches;b;b=b->next)if(!b->ended){
        if(b->rejected){for(auto* j=head;j;j=j->next)if(j->batch==b && !terminal(j->status.state))finish(*j,Failed,b->result.result==Ok?Interrupted:b->result.result);}
        if(b->pending)continue;
        b->result=aggregate(*b);b->ended=ticks();if(!b->ended)b->ended=1;
        if(b->result.state==Complete && b->snapshot.service && b->snapshot.info.intent==clipboard::Cut){const auto rc=clip.clear(&b->snapshot,nullptr);
            log(rc==Ok?"FILEOPS CUT CONSUMED\r\n":"FILEOPS CUT CLIPBOARD CHANGED\r\n");}
        if(b->history)settleReplay(*b);else remember(head,b);
        for(auto* j=head;j;j=j->next)if(j->batch==b){j->batch=nullptr;j->ended=b->ended;}
        log(b->mutation?(b->result.state==Complete?"FILEOPS DELETE COMPLETE\r\n":"FILEOPS DELETE INCOMPLETE\r\n"):(b->result.state==Complete?"FILEOPS PASTE COMPLETE\r\n":"FILEOPS PASTE INCOMPLETE\r\n"));
    }
}
uint32_t describe(const Request& r,uint32_t sender,const Job& j){
    SharedView v{};auto rc=validateShared(r.shared,sender,SharedReadWrite,v);if(rc!=Ok)return rc;
    Paths p{};memcpy(p.source,j.source.text(),strlen(j.source.text())+1);memcpy(p.destination,j.destination.text(),strlen(j.destination.text())+1);
    memcpy(reinterpret_cast<void*>(v.address),&p,sizeof p);return sharedUnmap(r.shared);
}
// A decision is executed by the service, never by the presentation client.
uint32_t resolve(Job& j,uint32_t choice){
    auto& s=j.status;if(s.state!=Conflict)return Busy;
    if(choice==os::fileops::Replace){
        if((s.flags&(DirectoryJob|NoReplace)) || !j.transfer.hadOld)return Denied;
        s.flags|=Overwrite;s.state=Queued;s.result=Ok;return Ok;
    }
    if(choice==Skip){finish(j,Skipped,Ok);return Ok;}
    if(choice!=KeepBoth || j.transfer.temporary[0] || j.plan)return Busy;
    Path alternative;const auto rc=uniqueSibling(j.destination,alternative,&j,nullptr,(s.flags&DirectoryJob)!=0);
    if(rc!=Ok)return rc;
    j.destination=alternative;j.transfer={};s.flags&=~uint32_t(Overwrite|NoReplace|ConflictHint);s.state=Queued;s.result=Ok;return Ok;
}
bool interactive(const Job& j){return !j.batch || j.batch->interactive;}
void conflict(Job& j,bool replaceable){
    if(!interactive(j)){finish(j,Failed,uint32_t(Error::exists));return;}
    j.status.state=Conflict;j.status.result=uint32_t(Error::exists);j.rate=0;
    if(replaceable)j.status.flags&=~uint32_t(NoReplace);else j.status.flags|=NoReplace;
    if(j.batch && j.batch->policy)(void)resolve(j,j.batch->policy);
}
void sample(Job& j,uint32_t now){
    if(j.status.state!=Running){j.rate=0;j.sampleTick=now;j.sampleDone=j.status.done;return;}
    const uint32_t elapsed=now-j.sampleTick;
    if(!j.sampleTick || j.status.done<j.sampleDone){j.sampleTick=now;j.sampleDone=j.status.done;j.rate=0;return;}
    if(elapsed>=50){const auto delta=j.status.done-j.sampleDone;
        j.rate=delta>~uint64_t(0)/100?~uint64_t(0):delta*100/elapsed;
        j.sampleTick=now;j.sampleDone=j.status.done;
    }
}
uint32_t queuePage(const Request& r,uint32_t sender){
    SharedView v{};auto rc=validateShared(r.shared,sender,SharedReadWrite,v,sizeof(QueueSnapshot));if(rc!=Ok)return rc;
    auto& q=*reinterpret_cast<QueueSnapshot*>(v.address);q={};q.tick=ticks();q.offset=r.id;
    for(auto* j=head;j;j=j->next){
        auto& s=j->status;const unsigned index=q.count++;sample(*j,q.tick);
        if(!terminal(s.state)){++q.active;if(s.state==Queued)++q.waiting;if(s.state==Paused)++q.paused;
            if(s.state==Conflict){if(!q.conflicts)q.firstConflict=index;++q.conflicts;}if(s.flags&Planning)++q.planning;
            q.bytesPerSecond+=j->rate;
        }else if(s.state==Complete)++q.completed;else ++q.incomplete;
        if(!terminal(s.state) || s.state==Complete){q.done+=s.done;q.total+=s.total;}
        if(index<r.id || q.rows>=r.flags)continue;
        auto& row=q.entries[q.rows++];row.status=s;row.bytesPerSecond=j->rate;row.batch=j->batch?j->batch->result.id:0;
        const char* name=j->source.name();unsigned n=0;while(name[n] && n+1<sizeof row.name)++n;
        if(name[n])while(n && (uint8_t(name[n])&0xc0)==0x80)--n;
        memcpy(row.name,name,n);row.name[n]=0;
    }
    return sharedUnmap(r.shared);
}
uint32_t historyFlags(){return (historyBlocked?uint32_t(HistoryBlocked):0u)|(activeHistory?uint32_t(HistoryBusy):0u);}
uint32_t historyPage(const Request& r,uint32_t sender){
    SharedView v{};auto rc=validateShared(r.shared,sender,SharedReadWrite,v,sizeof(HistorySnapshot));if(rc!=Ok)return rc;
    auto& q=*reinterpret_cast<HistorySnapshot*>(v.address);q={};q.undoCount=stackCount(undoStack);q.redoCount=stackCount(redoStack);q.flags=historyFlags();q.offset=r.id;
    unsigned index=0;for(unsigned stack=0;stack<2;++stack)for(auto* h=stack?redoStack:undoStack;h;h=h->next){
        if(index++<r.id || q.rows>=r.flags)continue;
        auto& row=q.entries[q.rows++];const auto& e=h->entries()[0];row.kind=e.kind;row.items=h->count;row.redo=stack;
        const char* name=h->path(e.source);for(const char* p=name;*p;++p)if(*p=='\\')name=p+1;
        unsigned n=0;while(name[n] && n+1<sizeof row.name)++n;if(name[n])while(n && (uint8_t(name[n])&0xc0)==0x80)--n;
        memcpy(row.name,name,n);row.name[n]=0;
    }
    return sharedUnmap(r.shared);
}
uint32_t command(const Request& r,uint32_t sender,Status& out){
    if(!valid(r))return BadArgument;
    if(r.command==Undo || r.command==Redo)return replayHistory(r.command==Redo,sender,out);
    const bool forward=r.command==Submit || r.command==Paste || r.command==PasteKeepBoth || r.command==PasteInteractive ||
        r.command==RecycleGroup || r.command==DeleteGroup || r.command==RenameItem || r.command==RestoreItem || r.command==PurgeItem || r.command==DropGroup;
    if(forward || r.command==HistoryQuery || r.command==HistoryPage){
        if(forward && activeHistory)return Busy;
        const auto rc=historyCheck();if(rc!=Ok)return rc;
    }
    if(r.command==HistoryQuery){out.flags=historyFlags();out.done=stackCount(undoStack);out.total=stackCount(redoStack);return Ok;}
    if(r.command==HistoryPage)return historyPage(r,sender);
    if(r.command==Submit)return submit(r,sender,out);if(r.command==DropGroup)return dropGroup(r,sender,out);
    if(r.command==Paste || r.command==PasteKeepBoth || r.command==PasteInteractive)return paste(r,sender,out);
    if(r.command==RecycleGroup || r.command==DeleteGroup || r.command==RenameItem || r.command==RestoreItem || r.command==PurgeItem)return mutationRequest(r,sender,out);
    if(r.command==QueuePage)return queuePage(r,sender);
    if(r.command==PauseAll || r.command==ResumeAll){
        for(auto* j=head;j;j=j->next){auto& s=j->status;
            if(r.command==PauseAll && runnable(s.state)){s.state=Paused;j->busySince=0;}
            if(r.command==ResumeAll && s.state==Paused){s.state=j->transfer.temporary[0]?Running:Queued;j->busySince=0;}
            sample(*j,ticks());
        }return Ok;
    }
    if(r.command==ClearFinished){for(auto* j=head;j;){auto* next=j->next;if(!j->batch && terminal(j->status.state))discard(j);j=next;}return Ok;}
    if(r.command==BatchQuery || r.command==BatchForget){
        auto* b=findBatch(r.id);if(!b)return NoPeer;out=aggregate(*b);
        if(r.command==BatchForget){if(b->pending)return Busy;discardBatch(b);}return Ok;
    }
    if(r.command==List){for(auto* j=head;j;j=j->next)if(j->status.id>r.id){out=j->status;return Ok;}return Empty;}
    auto* j=find(r.id);if(!j)return NoPeer;auto& s=j->status;
    switch(r.command){
    case Query:break;
    case Describe:{const auto rc=describe(r,sender,*j);if(rc!=Ok)return rc;break;}
    case Pause:if(!runnable(s.state))return Busy;s.state=Paused;j->busySince=0;sample(*j,ticks());break;
    case Resume:if(s.state!=Paused)return Busy;s.state=j->transfer.temporary[0]?Running:Queued;j->busySince=0;j->sampleTick=ticks();j->sampleDone=s.done;j->rate=0;break;
    case Cancel:if(terminal(s.state))return Busy;finish(*j,Canceled,Interrupted);break;
    case os::fileops::Replace:case KeepBoth:case Skip:{const auto rc=resolve(*j,r.command);if(rc!=Ok)return rc;break;}
    case ResolveAll:{
        auto* b=j->batch;if(!b || !b->interactive)return BadArgument;
        const auto rc=resolve(*j,r.flags);if(rc!=Ok)return rc;b->policy=r.flags;
        for(auto* other=head;other;other=other->next)if(other!=j && other->batch==b && other->status.state==Conflict)(void)resolve(*other,r.flags);
        break;
    }
    case RunNext:if(!runnable(s.state))return Busy;priority=j;break;
    case Forget:if(j->batch || !terminal(s.state))return Busy;out=s;discard(j);return Ok;
    default:return BadArgument;
    }
    out=s;return Ok;
}
void complete(Job& j){
    finish(j,Complete,Ok);
    if(j.batch){log(j.status.flags&Move?"MOVE ":"COPY ");log(j.source.text());log(" -> ");log(j.destination.text());log("\r\n");}
}
void planQuantum(Job& j){
    if(!j.plan){
        FileInfo input{},dest{};auto rc=tree::stat(j.source,input);
        if(rc!=Ok || !(input.flags&Directory) || ((j.status.flags&Move) && tree::protectedEntry(j.source,input))){finish(j,Failed,rc==Ok?Denied:rc);return;}
        rc=tree::stat(j.destination,dest);
        if(rc==Ok){conflict(j,false);return;}
        if(rc!=tree::missing){finish(j,Failed,rc);return;}
        auto* mem=allocate(sizeof(tree::Plan));if(!mem){finish(j,Failed,OutOfMemory);return;}
        j.plan=new(mem) tree::Plan{};
        j.plan->scan=j.plan->add(nullptr,"",input.flags,0);
        if(!j.plan->scan){finish(j,Failed,OutOfMemory);return;}
    }
    const auto rc=tree::scanPage(*j.plan,j.source,j.destination,(j.status.flags&Move)!=0);
    if(rc!=Ok){finish(j,Failed,rc);return;}
    if(j.plan->scanned){j.status.total=j.plan->total;j.status.flags&=~uint32_t(Planning);if(j.batch)--j.batch->planning;
        log("FILEOPS TREE PLANNED\r\n");}
}
void recordOverlap(Job& j){
    for(auto* other=head;other;other=other->next)if(other!=&j && other->status.state==Running &&
        other->transfer.done && other->transfer.done<other->transfer.total){j.status.flags|=Interleaved;other->status.flags|=Interleaved;}
}
// Move removes each source file only after the existing journaled Commit.
// Source directories are removed only after all files have completed, in
// reverse plan order. Nonempty/changed source directories are never erased.
void advanceTree(Job& j){
    auto& p=*j.plan;const bool move=(j.status.flags&Move)!=0;
    if(!p.work){
        if(!move){complete(j);return;}
        while(p.cleanup && !(p.cleanup->flags&Directory))p.cleanup=p.cleanup->prev;
        if(!p.cleanup){complete(j);return;}
        Path src,dst;if(!tree::path(j.source,p.cleanup,src) || !tree::path(j.destination,p.cleanup,dst)){finish(j,Failed,BadArgument);return;}
        TransferState empty{};
        const FileTransferRequest r{address(src.text()),address(dst.text()),uint32_t(TransferPhase::RemoveEmptyDir),1,0,address(&empty)};
        const auto rc=transferResult(j,guardedCall(Call::FileTransfer,address(&r)));if(transferBusy(rc))return;if(rc!=Ok){finish(j,Failed,rc);return;}
        p.cleanup=p.cleanup->prev;return;
    }
    if(p.work->flags&Directory){
        Path src,dst;FileInfo f{};
        if(!currentPaths(j,src,dst)){finish(j,Failed,BadArgument);return;}
        auto rc=tree::stat(src,f);
        if(rc!=Ok || !(f.flags&Directory) || (move && tree::protectedEntry(src,f))){finish(j,Failed,rc==Ok?Denied:rc);return;}
        rc=tree::pathCall(Call::FileMkdir,dst);if(rc!=Ok){finish(j,Failed,rc);return;}
        j.status.flags|=Committed;j.status.state=Running;p.work=p.work->next;return;
    }
    if(!j.transfer.temporary[0]){
        Path src,dst;FileInfo f{};if(!currentPaths(j,src,dst)){finish(j,Failed,BadArgument);return;}
        auto rc=tree::stat(src,f);
        if(rc!=Ok || (f.flags&Directory) || f.size!=p.work->size){finish(j,Failed,rc==Ok?uint32_t(Error::conflict):rc);return;}
        rc=transfer(j,TransferPhase::Begin);
        if(transferBusy(rc))return;
        if(rc!=Ok){finish(j,Failed,rc);return;}
        if(j.transfer.total!=p.work->size){finish(j,Failed,uint32_t(Error::conflict));return;}
        j.status.state=Running;sample(j,ticks());return;
    }
    if(j.transfer.done<j.transfer.total){
        const auto rc=transfer(j,TransferPhase::Step);if(transferBusy(rc))return;if(rc!=Ok){finish(j,Failed,rc);return;}recordOverlap(j);sample(j,ticks());return;
    }
    const auto rc=transfer(j,TransferPhase::Commit);if(transferBusy(rc))return;if(rc!=Ok){finish(j,Failed,rc);return;}
    p.finished+=j.transfer.total;j.status.done=p.finished;j.transfer={};p.work=p.work->next;
}
uint32_t checkMutationWatch(Job& j){
    FileWatchResult w{};auto rc=tree::driveRevision(j.source.drive(),j.watch,w);
    if(rc!=Ok)return rc;if(w.changed)return uint32_t(Error::conflict);return Ok;
}
void changedMutation(Job& j){
    FileWatchResult w{};if(tree::driveRevision(j.source.drive(),0,w)!=Ok)return;
    const auto old=j.watch;
    for(auto* p=head;p;p=p->next)if(p->source.drive()==j.source.drive() && p->watch==old && (p->status.flags&MutationFlags))p->watch=w.revision;
}
uint32_t mutatePath(const Path& p,const Path* target,uint32_t flags,uint64_t size){
    const FileMutationRequest r{address(p.text()),target?address(target->text()):0u,flags&uint32_t(Directory|MutationTrash|MutationRestore|MutationPurge),uint32_t(size),uint32_t(size>>32)};
    return guardedCall(Call::FileMutation,address(&r));
}
void advanceMutation(Job& j){
    auto& s=j.status;auto rc=checkMutationWatch(j);if(rc!=Ok){finish(j,Failed,rc);return;}
    if(s.flags&Planning){
        if(!j.plan){
            auto* mem=allocate(sizeof(tree::Plan));if(!mem){finish(j,Failed,OutOfMemory);return;}
            j.plan=new(mem) tree::Plan{};j.plan->scan=j.plan->add(nullptr,"",j.entryFlags,0);
            if(!j.plan->scan){finish(j,Failed,OutOfMemory);return;}
        }
        Path dest=j.destination;
        if(s.flags&TrashJob){Path base;recycle::root(j.source.drive(),base);base.child("R0000000\\ITEM",dest);}
        rc=tree::scanPage(*j.plan,j.source,dest,true);
        if(rc!=Ok){finish(j,Failed,rc);return;}
        if(j.plan->scanned){s.total=j.plan->total;s.flags&=~uint32_t(Planning);if(j.batch)--j.batch->planning;log("FILEOPS DELETE PLANNED\r\n");}
        return;
    }
    if(s.flags&(TrashJob|RenameJob|RestoreJob)){
        if(s.flags&TrashJob){
            Path meta;rc=recycle::reserve(j.source.drive(),j.recycleSlot,j.destination,meta,ticks()+s.id);
            if(rc!=Ok){finish(j,Failed,rc);return;}
        }
        const auto intent=s.flags&TrashJob?uint32_t(MutationTrash):s.flags&RestoreJob?uint32_t(MutationRestore):0u;
        rc=mutatePath(j.source,&j.destination,j.entryFlags|intent,s.total);
        if(rc==Ok){s.done=s.total;s.flags|=Committed;
            changedMutation(j);finish(j,Complete,Ok);log(s.flags&TrashJob?"FILEOPS RECYCLED\r\n":s.flags&RestoreJob?"FILEOPS RESTORED\r\n":"FILEOPS RENAMED\r\n");}
        else finish(j,Failed,rc);
        return;
    }
    Path p=j.source;uint32_t flags=j.entryFlags;uint64_t size=s.total;
    if(j.plan){auto* n=j.plan->cleanup;if(!n){finish(j,Failed,Invalid);return;}
        if(!tree::path(j.source,n,p)){finish(j,Failed,BadArgument);return;}flags=n->flags;size=n->size;}
    if((s.flags&PurgeJob)&&app::file_open::same(p.text(),j.source.text()))flags|=MutationPurge;
    rc=mutatePath(p,nullptr,flags,size);
    if(rc!=Ok){finish(j,Failed,rc);return;}
    s.flags|=Committed;if(!(flags&Directory))s.done+=size;
    if(j.plan)j.plan->cleanup=j.plan->cleanup->prev;
    if(!j.plan || !j.plan->cleanup){
        changedMutation(j);finish(j,Complete,Ok);log("FILEOPS ERASED\r\n");}
    else {changedMutation(j);s.state=Running;sample(j,ticks());}
}
void advance(Job& j){
    auto& s=j.status;
    if((s.flags&(UndoJob|RedoJob)) && j.historyEpoch!=historyEpoch){finish(j,Failed,uint32_t(Error::conflict));return;}
    if(s.flags&LinkJob){
        if(j.historyEpoch!=historyEpoch){finish(j,Failed,uint32_t(Error::conflict));return;}
        char bytes[PathCapacity+sizeof(app::desktop::LinkHeader)]{};
        const auto h=sizeof(app::desktop::LinkHeader)-1,n=strlen(j.source.text());
        memcpy(bytes,app::desktop::LinkHeader,h);memcpy(bytes+h,j.source.text(),n);bytes[h+n]='\n';
        WriteRequest r{address(j.destination.text()),address(bytes),uint32_t(h+n+1),0};
        auto rc=guardedCall(Call::FileCreate,address(&r));
        if(rc==Ok){s.flags|=Committed;s.done=s.total;finish(j,Complete,Ok);log("FILEOPS LINK CREATED\r\n");}
        else finish(j,Failed,rc);return;
    }
    if(s.flags&(TrashJob|DeleteJob|RenameJob|RestoreJob|PurgeJob)){advanceMutation(j);return;}
    if(s.flags&Planning){planQuantum(j);return;}
    if(j.plan){advanceTree(j);return;}
    if(s.state==Queued){
        // Type mismatch, protected and same-file conflicts cannot Replace.
        if(interactive(j) && !(s.flags&Overwrite)){
            FileInfo f{};const auto exists=tree::stat(j.destination,f);
            if(exists==Ok && ((f.flags&(Directory|ReadOnly|Hidden|System)) || tree::contains(j.source,j.destination))){conflict(j,false);return;}
        }
        const auto rc=transfer(j,TransferPhase::Begin);
        if(transferBusy(rc))return;
        if(rc==uint32_t(Error::exists) && !(s.flags&Overwrite)){conflict(j,true);return;}
        if(rc!=Ok){finish(j,Failed,rc);return;}s.state=Running;sample(j,ticks());return;
    }
    if(j.transfer.done<j.transfer.total){
        const auto rc=transfer(j,TransferPhase::Step);if(transferBusy(rc))return;if(rc!=Ok){finish(j,Failed,rc);return;}recordOverlap(j);sample(j,ticks());return;
    }
    const auto rc=transfer(j,TransferPhase::Commit);if(transferBusy(rc))return;if(rc==Ok)complete(j);else finish(j,Failed,rc);
}
Job* nextJob(){
    unsigned active=0;for(auto* j=head;j;j=j->next)if(j->transfer.temporary[0] && !terminal(j->status.state))++active;
    auto eligible=[&](Job* j){return runnable(j->status.state) && ((j->status.flags&Planning) || ((!j->batch || !j->batch->planning) &&
            ((j->status.flags&MutationFlags) || j->transfer.temporary[0] || active<ActiveFiles)));};
    if(priority && eligible(priority)){auto* j=priority;priority=nullptr;return j;}
    if(!cursor)cursor=head;if(!cursor)return nullptr;
    auto* start=cursor;
    do{auto* j=cursor;cursor=j->next?j->next:head;
        if(eligible(j))return j;
    }while(cursor!=start);return nullptr;
}
void reply(const IpcMessage& m){
    if(m.type!=RequestType)return;
    prune();Reply response{Protocol,BadArgument,{}};
    if(m.bytes==sizeof(Request)){Request r{};memcpy(&r,m.data,sizeof r);response.result=command(r,m.sender,response.status);}
    (void)ipcReply(m.sender,ReplyType,m.token,&response,sizeof response);
}
void serve(){
    if(ipcOpen(Endpoint)!=Ok){log("FILEOPS SERVICE ERROR\r\n");return;}
    if(historyCheck()!=Ok){log("FILEOPS HISTORY INIT ERROR\r\n");return;}
    log("FILEOPS SERVICE READY\r\n");
    while(!stopRequested()){
        for(unsigned n=0;n<IpcDepth;++n){IpcMessage m{};const auto rc=ipcReceive(m,0);if(rc!=Ok)break;reply(m);reconcile();}
        if(auto* j=nextJob()){
            advance(*j);const bool backoff=j->busySince&&!terminal(j->status.state);reconcile();
            // A one-tick backoff gives the owning task its commit turn and
            // avoids spinning while a bank is prepared. IPC is serviced on
            // every following iteration rather than after a whole retry loop.
            if(!(backoff?sleep(1):yield()))break;
        }
        else {IpcMessage m{};const auto rc=ipcReceive(m);if(rc==Interrupted)break;if(rc==Ok){reply(m);reconcile();}else break;}
    }
    while(head){auto* j=head;head=j->next;if(!terminal(j->status.state))finish(*j,Canceled,Interrupted);destroy(j);}
    while(batches){auto* b=batches;batches=b->next;release(b);}
    clearHistory(undoStack);clearHistory(redoStack);if(activeHistory)freeHistory(activeHistory);activeHistory=nullptr;
    log("FILEOPS SERVICE EXIT\r\n");
}
}
namespace os::fileops::tree {uint32_t guardedWrite(Call op,uint32_t arg){return ::guardedCall(op,arg);}}
extern "C" void app_main(unsigned){serve();os::user::exit();}
