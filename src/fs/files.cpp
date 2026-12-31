#include "fs/files.hpp"
#include <string.h>

namespace os {
namespace {
StorageEnter enterStorage;
StorageLeave leaveStorage;
class StorageGuard {
    uint32_t mask;bool locked;
public:
    explicit StorageGuard(uint32_t m=AllStorage):mask(m),locked(!enterStorage || enterStorage(m)){}
    ~StorageGuard(){if(locked && leaveStorage)leaveStorage(mask);}
    explicit operator bool() const{return locked;}
};
}
void storageHooks(StorageEnter enter,StorageLeave leave){enterStorage=enter;leaveStorage=leave;}
const char* message(Error e) {
    switch (e) {
    case Error::ok: return "OK";
    case Error::invalid: return "Invalid path or argument";
    case Error::tooLong: return "Name or path too long";
    case Error::aboveRoot: return "Cannot go above root";
    case Error::missingDrive: return "Drive offline";
    case Error::noFilesystem: return "Unknown filesystem";
    case Error::notFound: return "File or directory not found";
    case Error::exists: return "Already exists";
    case Error::readOnly: return "Write protected";
    case Error::denied: return "Access denied or directory not empty";
    case Error::noSpace: return "No free space";
    case Error::io: return "Disk I/O error";
    case Error::busy: return "Busy";
    case Error::crossDevice: return "Rename needs the same drive";
    case Error::recovery: return "Recovery required. Keep OSRECV.JRN, OSJ*.JRN and OS*.TMP / OS*.BAK";
    case Error::conflict: return "Document changed on disk";
    case Error::outOfMemory: return "Not enough memory";
    default: return "Filesystem error";
    }
}

static int indexOf(char letter) {
    if (letter >= 'a' && letter <= 'z') letter -= 'a' - 'A';
    return letter >= 'A' && letter <= 'Z' ? letter - 'A' : -1;
}
static Error recoverVolume(Volume&,char);
static bool equalName(const char* a,const char* b) {
    while (*a && *b) {
        const char x=*a++,y=*b++;
        if ((x>='a'&&x<='z'?x-32:x)!=(y>='a'&&y<='z'?y-32:y)) return false;
    }
    return *a==*b;
}
static Path journalPath(char drive) {
    char name[]="X:\\OSRECV.JRN";name[0]=drive;
    Path p;Path::parse(name,p);return p;
}
// OSJ + five hex digits: a root journal and its exclusively owned scratch pair.
static bool multiName(const char* s,const char* suffix) {
    if(strlen(s)!=12 || !equalName(s+8,suffix))return false;
    if((s[0]!='O'&&s[0]!='o')||(s[1]!='S'&&s[1]!='s')||(s[2]!='J'&&s[2]!='j'))return false;
    for(unsigned i=3;i<8;++i)if(!strchr("0123456789ABCDEFabcdef",s[i]))return false;
    return true;
}
static bool reserved(const Path& p) {
    if(multiName(p.name(),".JRN")||multiName(p.name(),".TMP")||multiName(p.name(),".BAK"))return true;
    if(p.name()==p.text()+3 && equalName(p.name(),"OSRECV.JRN"))return true;
    const char* s=p.name();
    if(strlen(s)!=12 || (s[0]!='F' && s[0]!='f') || (s[1]!='O' && s[1]!='o') || !equalName(s+8,".TMP"))return false;
    for(unsigned i=2;i<8;++i)if(!strchr("0123456789ABCDEFabcdef",s[i]))return false;
    return true;
}
// Defined beside the journal parser. The path locks are durable journal
// records, so there are no dangling references to suspended task stacks.
static Error checkPending(Volume&,const Path&,uint32_t);
Error Files::writable(Volume& v,const Path& p,bool privateOnly) {
    if(reserved(p))return Error::denied;
    const int i=indexOf(p.drive());
    if(i<0)return Error::invalid;
    if(recoveryPending(p.drive()))return Error::recovery;
    // Implicit metadata mutations cannot coexist with prepared explicit
    // overlays. Reject before creating any journal or making any change.
    if(!privateOnly&&v.privateAppendPending())return Error::busy;
    Entry info{};
    const auto e=v.stat(journalPath(p.drive()),info);
    if(e!=Error::notFound){if(e==Error::ok&&pendingSaves_[i])recovery_[i]=true;return e==Error::ok?Error::recovery:e;}
    const auto pending=pendingSaves_[i]?checkPending(v,p,pendingSaves_[i]):Error::ok;
    if(pending==Error::recovery)recovery_[i]=true;
    return pending;
}
Volume* Files::get(char d) const {
    int n = indexOf(d);
    return n < 0 ? nullptr : volumes_[n];
}
uint32_t Files::mountedMask() const {
    uint32_t mask=0;
    for (unsigned i=0;i<26;++i) if (volumes_[i]) mask|=uint32_t(1)<<i;
    return mask;
}
Error Files::mount(char d, Volume& v,bool removable) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    int n = indexOf(d);
    if (n < 0) return Error::invalid;
    if (volumes_[n]) return Error::busy;
    for (auto* other : volumes_) if (other == &v) return Error::busy;
    Error e = v.mount();
    if (e == Error::ok) {
        volumes_[n] = &v;
        pendingSaves_[n]=0;nextJournal_[n]=0;
        if(removable)removableMask_|=uint32_t(1)<<n;else removableMask_&=~(uint32_t(1)<<n);
        if(!++mountGeneration_[n])++mountGeneration_[n];
        if(recoverVolume(v,char('A'+n))!=Error::ok)recovery_[n]=true;
        else recovery_[n]=false;
    }
    return e;
}
bool Files::recoveryPending(char d) const {
    const int n=indexOf(d);return n>=0 && recovery_[n];
}
Error Files::unmount(char d) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    auto* v = get(d);
    if (!v) return Error::missingDrive;
    if(pendingSaves_[indexOf(d)])return Error::busy;
    Error e = v->sync();
    if (e == Error::ok) e = v->unmount();
    if (e == Error::ok) {const auto i=indexOf(d);volumes_[i]=nullptr;removableMask_&=~(uint32_t(1)<<i);}
    return e;
}
Error Files::detach(char d) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    auto* v=get(d);if(!v)return Error::missingDrive;
    const auto e=v->unmount();
    if(e==Error::ok){const auto i=indexOf(d);volumes_[i]=nullptr;pendingSaves_[i]=0;removableMask_&=~(uint32_t(1)<<i);recovery_[i]=false;}
    return e;
}
Error Files::sync(char d) {
    StorageGuard storageGuard(storageDrive(d));if(!storageGuard)return Error::busy;
    auto* v = get(d);
    return v ? v->sync() : Error::missingDrive;
}
Error Files::space(char d, Space& s) {
    StorageGuard storageGuard(storageDrive(d));if(!storageGuard)return Error::busy;
    auto* v = get(d);
    return v ? v->space(s) : Error::missingDrive;
}
Error Files::stat(const Path& p, Entry& entry) {
    StorageGuard storageGuard(storageDrive(p.drive()));if(!storageGuard)return Error::busy;
    auto* v = get(p.drive());
    return v ? v->stat(p, entry) : Error::missingDrive;
}
Error Files::sameFile(const Path& a,const Path& b,bool& same) {
    StorageGuard storageGuard(storageDrive(a.drive())|storageDrive(b.drive()));if(!storageGuard)return Error::busy;
    same=false;
    auto* src=get(a.drive());auto* dst=get(b.drive());
    if(!src || !dst)return Error::missingDrive;
    if(a.root() || b.root())return Error::invalid;
    return src==dst?src->sameFile(a,b,same):Error::ok;
}
Error Files::list(const Path& p, Visitor fn, void* ctx) {
    StorageGuard storageGuard(storageDrive(p.drive()));if(!storageGuard)return Error::busy;
    if (!fn) return Error::invalid;
    auto* v = get(p.drive());
    return v ? v->list(p, fn, ctx) : Error::missingDrive;
}
// Publish or drain the private bank while the storage-domain gate is held.
static Error commitBatch(Volume& v,const Mutation* steps,size_t count){
    PreparedAppend prepared{};
    auto e=v.prepareMutations(steps,count,0,prepared);
    if(e==Error::ok)e=v.finishAppend(prepared,0,true);
    if(prepared.transaction.token&&v.finishAppend(prepared,0,false)!=Error::ok)return Error::recovery;
    return e;
}
Error Files::prepareMutation(const Mutation& m,uint32_t owner,PreparedMutation& tx,bool& supported){
    supported=false;
    if(!m.path||tx.bank.transaction.token)return Error::invalid;
    const auto& p=*m.path;
    StorageGuard guard(storageDrive(p.drive()));if(!guard)return Error::busy;
    if(p.root())return Error::denied;
    if(m.kind==MutationKind::Rename&&(!m.destination||m.destination->root()||p.drive()!=m.destination->drive()))return Error::invalid;
    auto* v=get(p.drive());if(!v)return Error::missingDrive;
    supported=v->privateAppendSupported()&&(m.kind!=MutationKind::Create||m.bytes<=CopyBuffer);
    if(!supported)return Error::ok;
    auto e=writable(*v,p,true);
    if(e==Error::ok&&m.destination)e=writable(*v,*m.destination,true);
    if(e==Error::ok&&m.kind==MutationKind::Remove){
        Entry info{};e=v->stat(p,info);
        if(e==Error::ok&&(info.readOnly||info.hidden||info.system))e=Error::denied;
    }
    if(e!=Error::ok)return e;
    e=v->prepareMutations(&m,1,owner,tx.bank);
    if(tx.bank.transaction.token){tx.drive=p.drive();tx.mount=mountGeneration_[indexOf(p.drive())];}
    if(e==Error::recovery)recovery_[indexOf(p.drive())]=true;
    // A capacity/stale-context fallback is safe only if no bank survived.
    if(e==Error::busy&&!tx.bank.transaction.token&&!v->privateAppendPending()){
        supported=false;return Error::ok;
    }
    return e;
}
Error Files::finishMutation(PreparedMutation& tx,uint32_t owner,bool commit){
    if(!tx.bank.transaction.token||tx.bank.owner!=owner)return Error::invalid;
    StorageGuard guard(storageDrive(tx.drive));if(!guard)return Error::busy;
    const auto i=indexOf(tx.drive);auto* v=get(tx.drive);
    if(!v||i<0||mountGeneration_[i]!=tx.mount){tx.bank.transaction.token=0;return Error::conflict;}
    if(commit&&recovery_[i])return Error::recovery;
    const auto e=v->finishAppend(tx.bank,owner,commit);
    if(e==Error::recovery)recovery_[i]=true;
    return e;
}
Error Files::applyMutation(Volume& v,const Mutation& m){
    const auto& p=*m.path;
    const bool usePrivate=v.privateAppendSupported()&&(m.kind!=MutationKind::Create||m.bytes<=CopyBuffer);
    auto e=writable(v,p,usePrivate);
    if(e==Error::ok&&m.destination)e=writable(v,*m.destination,usePrivate);
    if(e!=Error::ok)return e;
    if(usePrivate){
        e=commitBatch(v,&m,1);
        if(e==Error::recovery)recovery_[indexOf(p.drive())]=true;
        // Capacity-limited operations can use the existing durable implicit
        // engine, never while a different prepared bank remains outstanding.
        if(e!=Error::busy||v.privateAppendPending())return e;
    }
    switch(m.kind){
    case MutationKind::MakeDirectory:return v.mkdir(p);
    case MutationKind::Remove:return v.remove(p);
    case MutationKind::Rename:return v.rename(p,*m.destination);
    case MutationKind::Create:break;
    }
    // The create fallback is handled by create(), which owns its writer.
    return Error::busy;
}
Error Files::mkdir(const Path& p) {
    StorageGuard storageGuard(storageDrive(p.drive()));if(!storageGuard)return Error::busy;
    if (p.root()) return Error::exists;
    auto* v = get(p.drive());
    if(!v)return Error::missingDrive;
    return applyMutation(*v,{MutationKind::MakeDirectory,&p});
}
Error Files::remove(const Path& p) {
    StorageGuard storageGuard(storageDrive(p.drive()));if(!storageGuard)return Error::busy;
    if (p.root()) return Error::denied;
    auto* v = get(p.drive());
    if(!v)return Error::missingDrive;
    return applyMutation(*v,{MutationKind::Remove,&p});
}
Error Files::rename(const Path& a, const Path& b) {
    StorageGuard storageGuard(storageDrive(a.drive())|storageDrive(b.drive()));if(!storageGuard)return Error::busy;
    if (a.root() || b.root()) return Error::denied;
    if (a.drive() != b.drive()) return Error::crossDevice;
    auto* v = get(a.drive());
    if(!v)return Error::missingDrive;
    return applyMutation(*v,{MutationKind::Rename,&a,&b});
}
static bool recycleSlot(const Path& item,Path& slot,Path& metadata){
    if(!equalName(item.name(),"ITEM")||item.child("..",slot)!=Error::ok)return false;
    const char* name=slot.name();if(strlen(name)!=8||(name[0]!='R'&&name[0]!='r'))return false;
    for(unsigned i=1;i<8;++i)if(!strchr("0123456789ABCDEFabcdef",name[i]))return false;
    Path base;
    return slot.child("..",base)==Error::ok&&base.name()==base.text()+3&&equalName(base.name(),"Recycle")&&
        slot.child("ORIGIN.TXT",metadata)==Error::ok;
}
Error Files::mutate(const Path& a,const Path* b,bool directory,FileSize size,MutationIntent intent){
    StorageGuard guard(storageDrive(a.drive())|(b?storageDrive(b->drive()):0));if(!guard)return Error::busy;
    if(a.root() || (b && (b->root() || a.drive()!=b->drive())))return Error::denied;
    auto* v=get(a.drive());if(!v)return Error::missingDrive;
    auto e=writable(*v,a,v->privateAppendSupported());if(e!=Error::ok)return e;
    Entry info{};e=v->stat(a,info);if(e!=Error::ok)return e;
    if(info.readOnly || info.hidden || info.system)return Error::denied;
    if(info.directory!=directory || (!directory && info.size!=size))return Error::conflict;
    if(b){
        // Trash creates the slot parent and both child paths in the same
        // plan. While another save is active, canonical() can only resolve
        // an absent final component, so check the new slot itself below.
        if(intent!=MutationIntent::Trash){
            e=writable(*v,*b,v->privateAppendSupported());if(e!=Error::ok)return e;
        }
        Entry existing{};e=v->stat(*b,existing);if(e!=Error::notFound)return e==Error::ok?Error::exists:e;
        if(intent!=MutationIntent::Ordinary){
            if(intent!=MutationIntent::Trash&&intent!=MutationIntent::Restore)return Error::invalid;
            const bool trash=intent==MutationIntent::Trash;
            Path slot,meta;
            if(!recycleSlot(trash?*b:a,slot,meta))return Error::invalid;
            e=writable(*v,slot,v->privateAppendSupported());if(e!=Error::ok)return e;
            if(!trash){e=writable(*v,meta,v->privateAppendSupported());if(e!=Error::ok)return e;}
            Mutation steps[3];
            if(trash){
                steps[0]={MutationKind::MakeDirectory,&slot};
                steps[1]={MutationKind::Create,&meta,nullptr,a.text(),strlen(a.text())+1};
                steps[2]={MutationKind::Rename,&a,b};
            }else{
                steps[0]={MutationKind::Rename,&a,b};
                steps[1]={MutationKind::Remove,&meta};
                steps[2]={MutationKind::Remove,&slot};
            }
            if(v->privateAppendSupported()){
                e=commitBatch(*v,steps,3);
                if(e==Error::recovery)recovery_[indexOf(a.drive())]=true;
                if(e!=Error::busy||v->privateAppendPending())return e;
            }
            // Legacy media: persist the origin *before* moving the payload.
            // On restore, never remove the origin until the payload is safe.
            if(trash){
                e=v->mkdir(slot);if(e!=Error::ok)return e;
                e=create(meta,a.text(),strlen(a.text())+1);
                if(e==Error::ok)e=v->sync();
                if(e==Error::ok)e=v->rename(a,*b);
                if(e!=Error::ok&&e!=Error::io&&e!=Error::recovery){
                    Entry item{};
                    if(v->stat(*b,item)==Error::notFound){v->remove(meta);v->remove(slot);}
                }
            }else{
                e=v->rename(a,*b);
                if(e==Error::ok){
                    if(v->sync()!=Error::ok)return Error::recovery;
                    v->remove(meta);v->remove(slot);
                }
            }
        }else e=applyMutation(*v,{MutationKind::Rename,&a,b});
    }else{
        if(intent==MutationIntent::Purge){
            Path slot,meta;if(!recycleSlot(a,slot,meta))return Error::invalid;
            e=writable(*v,slot,v->privateAppendSupported());if(e!=Error::ok)return e;
            e=writable(*v,meta,v->privateAppendSupported());if(e!=Error::ok)return e;
            if(v->privateAppendSupported()){
                const Mutation steps[]={{MutationKind::Remove,&a},{MutationKind::Remove,&meta},{MutationKind::Remove,&slot}};
                e=commitBatch(*v,steps,3);
                if(e==Error::recovery)recovery_[indexOf(a.drive())]=true;
                if(e!=Error::busy||v->privateAppendPending())return e;
            }
            e=v->remove(a);
            if(e==Error::ok){
                if(v->sync()!=Error::ok)return Error::recovery;
                v->remove(meta);v->remove(slot);
            }
        }else{
            if(intent!=MutationIntent::Ordinary)return Error::invalid;
            e=applyMutation(*v,{MutationKind::Remove,&a});
        }
    }
    if(e==Error::ok && v->sync()!=Error::ok)return Error::recovery;
    return e;
}
bool Files::cachedRead(const Path& p,FileSize offset,size_t bytes,BlockSnapshot& out){
    StorageGuard guard(storageDrive(p.drive()));if(!guard||p.root())return false;
    auto* v=get(p.drive());return v&&v->snapshot(p,offset,bytes,out);
}
Error Files::read(const Path& p, void* buf, size_t len, size_t& done, FileSize pos,bool warm) {
    StorageGuard storageGuard(storageDrive(p.drive()));if(!storageGuard)return Error::busy;
    done = 0;
    if ((!buf && len) || p.root()) return Error::invalid;
    auto* v = get(p.drive());
    if (!v) return Error::missingDrive;
    FileHandle h;
    if(warm)v->cacheWarm(true);
    Error e = v->openRead(h,p, pos);
    if (e != Error::ok) {if(warm)v->cacheWarm(false);return e;}
    if (len) e = v->read(h,buf, len, done);
    Error close = v->closeRead(h);
    if(warm)v->cacheWarm(false);
    return e == Error::ok ? close : e;
}
static Error recovery(Error cause, Error* primary) {
    if (primary) *primary=cause;
    return Error::recovery;
}
static Error finish(Volume& v,FileHandle& h, const Path& p, Error e, Error* primary=nullptr) {
    Error close = v.closeWrite(h);
    if (e == Error::ok) e = close;
    if (e != Error::ok && v.remove(p) != Error::ok) return recovery(e,primary);
    return e;
}
Error Files::create(const Path& p, const void* buf, size_t len) {
    StorageGuard storageGuard(storageDrive(p.drive()));if(!storageGuard)return Error::busy;
    if ((!buf && len) || p.root()) return Error::invalid;
    auto* v = get(p.drive());
    if (!v) return Error::missingDrive;
    if(v->privateAppendSupported()){
        if(len<=CopyBuffer){
            const auto e=applyMutation(*v,{MutationKind::Create,&p,nullptr,buf,len});
            if(e!=Error::busy||v->privateAppendPending())return e;
        }
        // Larger creations stage the bytes first, then publish their name.
        return stagedSave(p,buf,len,false,nullptr,true);
    }
    Error e = writable(*v,p);
    FileHandle h;
    if(e==Error::ok)e=v->createNew(h,p);
    if (e != Error::ok) return e;
    return finish(*v,h, p, len ? v->write(h,buf, len) : Error::ok);
}

// Never reuse a pre-existing scratch file, even after an interrupted operation.
static Error unused(Volume& v, const Path& dst, bool backup, Path& path,bool job=false) {
    char name[] = "OS000000.TMP";
    if(job){name[0]='F';name[1]='O';}
    if (backup) memcpy(name + 9, "BAK", 3);
    Path parent;
    Error e = dst.child("..", parent);
    if (e != Error::ok) return e;
    for (unsigned i = 0; i < 1024; ++i) {
        for (int k = 0; k < 3; ++k) name[7-k] = "0123456789ABCDEF"[(i >> (4*k)) & 15];
        e = parent.child(name, path);
        if (e != Error::ok) return e;
        if(equalName(path.text(),dst.text()))continue;
        Entry entry;
        e = v.stat(path, entry);
        if (e == Error::notFound) return Error::ok;
        if (e != Error::ok) return e;
    }
    return Error::busy;
}

static Error transfer(Volume& src,FileHandle& in, Volume& dst,FileHandle& out, FileSize size) {
    unsigned char data[CopyBuffer];
    while (size) {
        size_t len = size < CopyBuffer ? (size_t)size : CopyBuffer;
        size_t done;
        Error e = src.read(in,data, len, done);
        if (e != Error::ok) return e;
        if (done != len) return Error::io;
        e = dst.write(out,data, done);
        if (e != Error::ok) return e;
        size -= done;
    }
    return Error::ok;
}

namespace {
// SHA-256: stable across FAT/exFAT, clock changes, same-size edits and reboots.
struct Digest {
    uint32_t h[8]{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint8_t block[64]{};
    uint64_t total{};
    unsigned used{};
    static uint32_t rot(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
    void transform() {
        static constexpr uint32_t k[]={
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for(unsigned i=0;i<16;++i)w[i]=(uint32_t(block[4*i])<<24)|(uint32_t(block[4*i+1])<<16)|(uint32_t(block[4*i+2])<<8)|block[4*i+3];
        for(unsigned i=16;i<64;++i){
            const auto a=w[i-15],b=w[i-2];
            w[i]=w[i-16]+(rot(a,7)^rot(a,18)^(a>>3))+w[i-7]+(rot(b,17)^rot(b,19)^(b>>10));
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],z=h[7];
        for(unsigned i=0;i<64;++i){
            const auto t=z+(rot(e,6)^rot(e,11)^rot(e,25))+((e&f)^(~e&g))+k[i]+w[i];
            const auto u=(rot(a,2)^rot(a,13)^rot(a,22))+((a&b)^(a&c)^(b&c));
            z=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=z;
    }
    void add(const void* data,size_t n) {
        total+=n;const auto* p=static_cast<const uint8_t*>(data);
        while(n){unsigned m=64-used;if(n<m)m=unsigned(n);memcpy(block+used,p,m);p+=m;n-=m;used+=m;
            if(used==64){transform();used=0;}}
    }
    FileVersion result(){
        FileVersion v{};v.size=total;const uint64_t bits=total*8;
        block[used++]=0x80;
        if(used>56){while(used<64)block[used++]=0;transform();used=0;}
        while(used<56)block[used++]=0;
        // Use IA-32 native shifts; no freestanding 64-bit variable-shift helper.
        const auto hi=uint32_t(bits>>32),lo=uint32_t(bits);
        for(unsigned i=0;i<4;++i){block[56+i]=uint8_t(hi>>(24-i*8));block[60+i]=uint8_t(lo>>(24-i*8));}
        transform();
        for(unsigned i=0;i<32;++i)v.digest[i]=uint8_t(h[i/4]>>(24-8*(i%4)));
        return v;
    }
};
FileVersion fingerprint(const void* p,size_t n){Digest d;d.add(p,n);return d.result();}
bool sameVersion(const FileVersion& a,const FileVersion& b){
    return a.size==b.size && !memcmp(a.digest,b.digest,sizeof a.digest);
}
Error versionOf(Volume& v,const Path& p,FileVersion& out) {
    Entry info{};auto e=v.stat(p,info);if(e!=Error::ok)return e;
    if(info.directory)return Error::denied;
    FileHandle h;e=v.openRead(h,p,0);if(e!=Error::ok)return e;
    Digest digest;uint8_t data[4096];FileSize left=info.size;
    while(left){
        size_t n=left<sizeof data?size_t(left):sizeof data,got=0;
        e=v.read(h,data,n,got);if(e!=Error::ok || got!=n){if(e==Error::ok)e=Error::io;break;}
        digest.add(data,n);left-=n;
    }
    const auto close=v.closeRead(h);if(e==Error::ok)e=close;
    if(e==Error::ok)out=digest.result();return e;
}
// Durable checksummed redo/rollback record (legacy singleton or OSJ transaction). The record is
// flushed BEFORE the temporary file is created or either rename is attempted.
// Scratch names are exclusive and located in the destination directory.
struct Journal {
    uint32_t magic,hadOld;
    FileVersion oldVersion,newVersion;
    char target[PathCapacity],temporary[13],backup[13];
    uint8_t checksum[32];
    uint8_t padding[6]; // fixed disk format on 32- and 64-bit hosts
};
static_assert(sizeof(Journal)==1688,"stable OJR1 disk record");
constexpr uint32_t JournalMagic=0x31524a4f; // OJR1
FileVersion journalDigest(const Journal& j) {
    // The freestanding target has no standard offsetof macro.
    const auto* start=reinterpret_cast<const uint8_t*>(&j);
    return fingerprint(start,size_t(j.checksum-start));
}
bool scratch(const char* s,const char* suffix) {
    if(strlen(s)!=12 || (memcmp(s,"OS000",5) && (memcmp(s,"FO000",5) || strcmp(suffix,".TMP"))) || strcmp(s+8,suffix))return false;
    for(unsigned i=5;i<8;++i)if(!strchr("0123456789ABCDEF",s[i]))return false;
    return true;
}
bool terminated(const char* s,size_t n){for(size_t i=0;i<n;++i)if(!s[i])return true;return false;}
Error durable(Volume& v,Error e){return e==Error::ok?v.sync():e;}
Error beginJournal(Volume& v,const Path& target,const Path& output,const Path& backup,
                   const FileVersion* old,const FileVersion& next,Error* primary,const Path* record=nullptr) {
    Journal j{};j.magic=JournalMagic;j.hadOld=old!=nullptr;
    if(old)j.oldVersion=*old;j.newVersion=next;
    memcpy(j.target,target.text(),strlen(target.text())+1);
    memcpy(j.temporary,output.name(),13);memcpy(j.backup,backup.name(),13);
    const auto hash=journalDigest(j);memcpy(j.checksum,hash.digest,32);
    const auto marker=record?*record:journalPath(target.drive());
    FileHandle h;auto e=v.createNew(h,marker);if(e!=Error::ok)return e;
    e=finish(v,h,marker,v.write(h,&j,sizeof j),primary);
    if(e!=Error::ok)return e;
    e=v.sync();return e==Error::ok?e:recovery(e,primary);
}
Error presence(Volume& v,const Path& p,bool& present) {
    Entry entry{};const auto e=v.stat(p,entry);present=e==Error::ok;
    if(e==Error::notFound)return Error::ok;
    if(e==Error::ok && entry.directory)return Error::recovery;
    return e;
}
bool matches(Volume& v,const Path& p,const FileVersion& expected) {
    FileVersion actual{};return versionOf(v,p,actual)==Error::ok && sameVersion(actual,expected);
}
} // namespace

static Error recoverRecord(Volume& v,char drive,const Path& marker) {
    Entry info{};auto e=v.stat(marker,info);
    if(e==Error::notFound)return Error::ok;
    if(e!=Error::ok || info.directory || info.size!=sizeof(Journal))return Error::recovery;
    Journal j{};size_t n=0;
    FileHandle h;e=v.openRead(h,marker,0);if(e!=Error::ok)return Error::recovery;
    e=v.read(h,&j,sizeof j,n);auto close=v.closeRead(h);
    if(e!=Error::ok || close!=Error::ok || n!=sizeof j)return Error::recovery;
    const auto hash=journalDigest(j);
    if(j.magic!=JournalMagic || j.hadOld>1 || memcmp(j.checksum,hash.digest,32) ||
       !terminated(j.target,sizeof j.target) || !terminated(j.temporary,sizeof j.temporary) ||
       !terminated(j.backup,sizeof j.backup))return Error::recovery;
    if(multiName(marker.name(),".JRN")){
        const bool ownScratch=multiName(j.temporary,".TMP")&&!memcmp(marker.name(),j.temporary,8);
        const bool transferScratch=scratch(j.temporary,".TMP")&&!memcmp(j.temporary,"FO000",5);
        if((!ownScratch&&!transferScratch)||!multiName(j.backup,".BAK")||memcmp(marker.name(),j.backup,8))return Error::recovery;
    }else if(!scratch(j.temporary,".TMP")||!scratch(j.backup,".BAK"))return Error::recovery;
    Path target,parent,output,backup;
    if(Path::parse(j.target,target)!=Error::ok || strcmp(target.text(),j.target) ||
       target.root() || reserved(target) || target.drive()!=drive ||
       target.child("..",parent)!=Error::ok || parent.child(j.temporary,output)!=Error::ok ||
       parent.child(j.backup,backup)!=Error::ok || equalName(target.name(),output.name()) ||
       equalName(target.name(),backup.name()))return Error::recovery;
    bool t=false,o=false,b=false;
    if(presence(v,target,t)!=Error::ok || presence(v,output,o)!=Error::ok || presence(v,backup,b)!=Error::ok)return Error::recovery;
    // FAT directory updates are not inherently atomic. Refuse ambiguous
    // states rather than deleting a potentially sole surviving copy.
    if(j.hadOld) {
        if (!t) {
            if(!b || !matches(v,backup,j.oldVersion))return Error::recovery;
            if(durable(v,v.rename(backup,target))!=Error::ok)return Error::recovery;
        } else if(b) {
            if(o || !matches(v,target,j.newVersion) || !matches(v,backup,j.oldVersion))return Error::recovery;
            if(durable(v,v.remove(backup))!=Error::ok)return Error::recovery;
        } else {
            if(!matches(v,target,j.oldVersion) && (o || !matches(v,target,j.newVersion)))return Error::recovery;
        }
    } else {
        if(b || (t && (o || !matches(v,target,j.newVersion))))return Error::recovery;
    }
    if(o && durable(v,v.remove(output))!=Error::ok)return Error::recovery;
    return durable(v,v.remove(marker))==Error::ok?Error::ok:Error::recovery;
}
// Enumerate one marker at a time, outside any directory visitor. No fixed
// array of transactions, no nested directory I/O, no deletion during readdir.
struct JournalScan {const char* after;char found[13]{};};
static bool visitJournal(void* ctx,const Entry& e){
    auto& s=*static_cast<JournalScan*>(ctx);
    if(multiName(e.name,".JRN")&&strcmp(e.name,s.after)>0&&(!s.found[0]||strcmp(e.name,s.found)<0))
        memcpy(s.found,e.name,13);
    return true;
}
static Error nextRecord(Volume& v,char drive,const char* after,Path& out){
    char rootName[]="X:\\";
    rootName[0]=drive;Path root;Path::parse(rootName,root);
    JournalScan scan{after};
    auto e=v.list(root,visitJournal,&scan);
    if(e!=Error::ok)return e;
    return scan.found[0]?root.child(scan.found,out):Error::notFound;
}
static Error recoverVolume(Volume& v,char drive){
    auto e=recoverRecord(v,drive,journalPath(drive));if(e!=Error::ok)return e;
    for(;;){
        Path marker;e=nextRecord(v,drive,"",marker);
        if(e==Error::notFound)return Error::ok;
        if(e!=Error::ok||recoverRecord(v,drive,marker)!=Error::ok)return Error::recovery;
    }
}
// Resolve every existing component to its stored spelling (including 8.3
// aliases). A final absent component is allowed for creation/rename; its
// parent must resolve. Active save targets always exist until publication,
// which itself holds the volume gate.
static Error canonical(Volume& v,const Path& p,Path& out){
    char rootName[]="X:\\";rootName[0]=p.drive();
    Path parent;auto e=Path::parse(rootName,parent);if(e!=Error::ok)return e;
    const char* s=p.text()+3;
    while(*s){
        char name[NameCapacity];size_t n=0;
        while(s[n]&&s[n]!='\\')++n;
        if(n>=sizeof name)return Error::tooLong;
        memcpy(name,s,n);name[n]=0;s+=n;if(*s)++s;
        Path child;e=parent.child(name,child);if(e!=Error::ok)return e;
        Entry entry{};e=v.stat(child,entry);
        if(e==Error::notFound&&!*s){out=child;return Error::ok;}
        if(e!=Error::ok)return e;
        e=parent.child(entry.name,child);if(e!=Error::ok)return e;
        parent=child;
    }
    out=parent;return Error::ok;
}
static bool ancestorOrEqual(const Path& a,const Path& b){
    const char* x=a.text();const char* y=b.text();
    while(*x&&*x==*y){++x;++y;}
    return !*x&&(!*y||*y=='\\'||a.root());
}
// Only read and validate the OJR1 record here; never recover a live save.
static Error lockedTarget(Volume& v,const Path& marker,Path& target){
    Journal j{};size_t n=0;Entry ent{};auto e=v.stat(marker,ent);
    if(e!=Error::ok||ent.directory||ent.size!=sizeof j)return Error::recovery;
    FileHandle h;e=v.openRead(h,marker,0);if(e!=Error::ok)return Error::recovery;
    e=v.read(h,&j,sizeof j,n);const auto c=v.closeRead(h);
    if(e!=Error::ok||c!=Error::ok||n!=sizeof j)return Error::recovery;
    const auto digest=journalDigest(j);
    if(j.magic!=JournalMagic||j.hadOld!=1||memcmp(digest.digest,j.checksum,32)||
       !terminated(j.target,sizeof j.target)||Path::parse(j.target,target)!=Error::ok||
       target.drive()!=marker.drive()||target.root()||reserved(target)||strcmp(target.text(),j.target))return Error::recovery;
    return Error::ok;
}
static Error checkPending(Volume& v,const Path& p,uint32_t count){
    Path resolved;auto e=canonical(v,p,resolved);if(e!=Error::ok)return e;
    char after[13]{};uint32_t seen=0;
    for(;;){
        Path marker,target;e=nextRecord(v,p.drive(),after,marker);
        if(e==Error::notFound)return seen==count?Error::ok:Error::recovery;
        if(e!=Error::ok||lockedTarget(v,marker,target)!=Error::ok)return Error::recovery;
        ++seen;
        if(ancestorOrEqual(resolved,target)||ancestorOrEqual(target,resolved))return Error::busy;
        memcpy(after,marker.name(),13);
    }
}
static Error abortJournal(Volume& v,char drive,Error cause,Error* primary) {
    // The legacy transaction must never recover another live OSJ transaction.
    if(recoverRecord(v,drive,journalPath(drive))!=Error::ok)return recovery(cause,primary);
    return cause;
}
static Error publish(Volume& v,const Path& target,const Path& output,const Path& backup,
                     bool hadOld,Error* primary,const Path* record=nullptr) {
    auto e=durable(v,Error::ok);
    if(e!=Error::ok)return record?recovery(e,primary):abortJournal(v,target.drive(),e,primary);
    if(v.privateAppendSupported()){
        const Path marker=record?*record:journalPath(target.drive());
        Mutation steps[4];size_t count=0;
        if(hadOld)steps[count++]={MutationKind::Rename,&target,&backup};
        steps[count++]={MutationKind::Rename,&output,&target};
        if(hadOld)steps[count++]={MutationKind::Remove,&backup};
        steps[count++]={MutationKind::Remove,&marker};
        e=commitBatch(v,steps,count);
        if(e==Error::ok)return e;
        // Preserve the durable document journal on uncertainty. Only an
        // aborted, capacity-limited batch may use the old recovery protocol.
        if(e!=Error::busy||v.privateAppendPending())return recovery(e,primary);
        e=Error::ok;
    }
    if(hadOld)e=durable(v,v.rename(target,backup));
    if(e==Error::ok)e=durable(v,v.rename(output,target));
    if(e==Error::ok && hadOld)e=durable(v,v.remove(backup));
    if(e==Error::ok)e=durable(v,v.remove(record?*record:journalPath(target.drive())));
    // Publication may already have happened. Never claim a failed save
    // was rolled back; retain the journal for recovery on next mount.
    return e==Error::ok?e:recovery(e,primary);
}

// An overwrite is not a rename: retain the spelling returned by the volume,
// even when the caller used another case or an 8.3 alias.
static Error storedPath(const Path& requested,const Entry& entry,Path& out) {
    Path parent;
    const auto e=requested.child("..",parent);
    return e==Error::ok?parent.child(entry.name,out):e;
}
Error Files::save(const Path& b, const void* buf, size_t len, Error* primary) {
    StorageGuard storageGuard(storageDrive(b.drive()));if(!storageGuard)return Error::busy;
    return stagedSave(b,buf,len,true,primary);
}
// Allocate a unique journal and scratch basename, checking all three names
// before creation under the volume gate. The counter is a hint, not identity.
static Error saveNames(Volume& v,SaveTransaction& tx,uint32_t& counter){
    Path parent,root;auto e=tx.target.child("..",parent);if(e!=Error::ok)return e;
    char name[]="OSJ00000.JRN",rootName[]="X:\\";
    rootName[0]=tx.target.drive();Path::parse(rootName,root);
    for(unsigned i=0;i<0x100000u;++i){
        unsigned id=counter++&0xfffffu;
        for(unsigned k=0;k<5;++k){name[7-k]="0123456789ABCDEF"[id&15];id>>=4;}
        memcpy(name+9,"JRN",3);e=root.child(name,tx.marker);if(e!=Error::ok)return e;
        memcpy(name+9,"TMP",3);e=parent.child(name,tx.temporary);if(e!=Error::ok)return e;
        memcpy(name+9,"BAK",3);e=parent.child(name,tx.backup);if(e!=Error::ok)return e;
        bool free=true;const Path* paths[]={&tx.marker,&tx.temporary,&tx.backup};for(const Path* p:paths){
            Entry ent{};e=v.stat(*p,ent);
            if(e==Error::ok){free=false;break;}
            if(e!=Error::notFound)return e;
        }
        if(free)return Error::ok;
    }
    return Error::busy;
}
Error Files::beginSave(const Path& p,const void* buf,size_t len,SaveTransaction& tx,const FileVersion* expected){
    StorageGuard guard(storageDrive(p.drive()));if(!guard)return Error::busy;
    if(tx.active||p.root()||(!buf&&len))return Error::invalid;
    auto* v=get(p.drive());if(!v)return Error::missingDrive;
    auto e=writable(*v,p);if(e!=Error::ok)return e;
    Entry old{};e=v->stat(p,old);if(e!=Error::ok)return expected&&e==Error::notFound?Error::conflict:e;
    if(old.directory)return expected?Error::conflict:Error::denied;
    if(old.readOnly||old.hidden||old.system)return Error::denied;
    tx={};e=canonical(*v,p,tx.target);if(e!=Error::ok)return e;
    const auto i=indexOf(p.drive());
    e=saveNames(*v,tx,nextJournal_[i]);if(e!=Error::ok)return e;
    FileVersion previous{};e=versionOf(*v,tx.target,previous);if(e!=Error::ok)return e;
    if(expected&&!sameVersion(previous,*expected))return Error::conflict;
    tx.next=fingerprint(buf,len);tx.mount=mountGeneration_[i];
    e=beginJournal(*v,tx.target,tx.temporary,tx.backup,&previous,tx.next,&tx.primary,&tx.marker);
    if(e!=Error::ok){
        if(e==Error::recovery)recovery_[i]=true;
        return e;
    }
    ++pendingSaves_[i];tx.active=true;
    FileHandle h;e=v->createNew(h,tx.temporary);
    if(e==Error::ok)e=finish(*v,h,tx.temporary,Error::ok,&tx.primary);
    return e==Error::ok?e:endSave(tx,e,true);
}
// End a live transaction under its volume gate. A failed publication
// quarantines the volume and retains the durable record for the next mount.
Error Files::endSave(SaveTransaction& tx,Error cause,bool rollback){
    const auto i=indexOf(tx.target.drive());auto* v=get(tx.target.drive());
    if(!tx.active)return Error::invalid;
    tx.active=false;
    if(!v||i<0||tx.mount!=mountGeneration_[i])return Error::conflict;
    if(pendingSaves_[i])--pendingSaves_[i];
    if(rollback&&recoverRecord(*v,tx.target.drive(),tx.marker)!=Error::ok){if(tx.primary==Error::ok)tx.primary=cause==Error::ok?Error::io:cause;cause=Error::recovery;}
    if(cause==Error::recovery)recovery_[i]=true;
    return cause;
}
Error Files::stepSave(SaveTransaction& tx,const void* data,size_t bytes){
    auto e=prepareSaveStep(tx,data,bytes);
    if(e==Error::ok&&tx.prepared.transaction.token)e=finishSaveStep(tx);
    if(e!=Error::ok&&e!=Error::busy&&tx.active){
        const auto cleanup=abortSave(tx);
        if(cleanup!=Error::ok)return cleanup;
    }
    return e;
}
Error Files::prepareSaveStep(SaveTransaction& tx,const void* data,size_t bytes){
    if(!tx.active)return Error::invalid;
    StorageGuard guard(storageDrive(tx.target.drive()));if(!guard)return Error::busy;
    auto* v=get(tx.target.drive());const auto i=indexOf(tx.target.drive());
    if(!v||i<0||tx.mount!=mountGeneration_[i]){tx.active=false;return Error::conflict;}
    // A different transaction may have failed while this one yielded. Never
    // mutate the volume or even roll back until mount recovery resolves it.
    Entry legacy{};
    if(recoveryPending(tx.target.drive())||v->stat(journalPath(tx.target.drive()),legacy)!=Error::notFound){
        recovery_[i]=true;return Error::recovery;
    }
    if(tx.prepared.transaction.token||!data||!bytes||bytes>CopyBuffer||tx.done>tx.next.size||bytes>tx.next.size-tx.done)
        return Error::invalid;
    if(v->privateAppendSupported()){
        const auto rc=v->prepareAppend(tx.temporary,tx.done,data,bytes,tx.owner,tx.prepared);
        if(rc==Error::ok)tx.preparedBytes=bytes;
        else if(rc==Error::recovery)recovery_[i]=true;
        // A sector/cluster conflict is retryable; never switch to an
        // implicit writer behind the back of an outstanding private bank.
        if(rc!=Error::busy||tx.prepared.transaction.token||v->privateAppendPending())return rc;
        // Intrinsic bank-capacity or stale-context limits may use the
        // original safe writer when no private bank remains.
    }
    if(v->privateAppendPending())return Error::busy;
    FileHandle h;auto e=v->openAppend(h,tx.temporary,tx.done);
    if(e!=Error::ok)return e;
    e=v->writeBuffered(h,data,bytes);const auto close=v->closeWrite(h);
    if(e==Error::ok)e=close;
    if(e!=Error::ok){if(e==Error::recovery)recovery_[i]=true;return e;}
    tx.done+=bytes;return Error::ok;
}
Error Files::finishSaveStep(SaveTransaction& tx){
    if(!tx.active)return Error::invalid;
    StorageGuard guard(storageDrive(tx.target.drive()));if(!guard)return Error::busy;
    auto* v=get(tx.target.drive());const auto i=indexOf(tx.target.drive());
    if(!v||i<0||tx.mount!=mountGeneration_[i]){tx.active=false;return Error::conflict;}
    if(!tx.prepared.transaction.token)return Error::ok; // legacy already appended
    if(recoveryPending(tx.target.drive()))return Error::recovery;
    const auto e=v->finishAppend(tx.prepared,tx.owner,true);
    if(e==Error::ok){tx.done+=tx.preparedBytes;tx.preparedBytes=0;}
    else if(e==Error::recovery)recovery_[i]=true;
    return e;
}
Error Files::commitSave(SaveTransaction& tx){
    if(!tx.active)return Error::invalid;
    StorageGuard guard(storageDrive(tx.target.drive()));if(!guard)return Error::busy;
    auto* v=get(tx.target.drive());const auto i=indexOf(tx.target.drive());
    if(!v||i<0||tx.mount!=mountGeneration_[i]){tx.active=false;return Error::conflict;}
    if(tx.prepared.transaction.token)return Error::invalid;
    if(v->privateAppendPending())return Error::busy;
    // A different transaction may have failed while this one yielded. Never
    // mutate the volume or even roll back until mount recovery resolves it.
    Entry legacy{};
    if(recoveryPending(tx.target.drive())||v->stat(journalPath(tx.target.drive()),legacy)!=Error::notFound)
        return endSave(tx,Error::recovery,false);
    if(tx.done!=tx.next.size||!matches(*v,tx.temporary,tx.next))return endSave(tx,Error::conflict,true);
    return endSave(tx,publish(*v,tx.target,tx.temporary,tx.backup,true,&tx.primary,&tx.marker),false);
}
Error Files::abortSave(SaveTransaction& tx){
    if(!tx.active)return Error::invalid;
    StorageGuard guard(storageDrive(tx.target.drive()));if(!guard)return Error::busy;
    auto* v=get(tx.target.drive());const auto i=indexOf(tx.target.drive());
    if(!v||i<0||tx.mount!=mountGeneration_[i]){tx.active=false;return Error::conflict;}
    if(tx.prepared.transaction.token){
        const auto rc=v->finishAppend(tx.prepared,tx.owner,false);
        if(rc==Error::busy&&tx.prepared.transaction.token)return rc;
        if(rc!=Error::ok){recovery_[i]=true;return endSave(tx,Error::recovery,false);}
        tx.preparedBytes=0;
    }
    // Drop our bank first; another owner must be able to finish even if we
    // are canceling. Recovery of the scratch file itself must wait.
    if(v->privateAppendPending())return Error::busy;
    Entry legacy{};
    if(recoveryPending(tx.target.drive())||v->stat(journalPath(tx.target.drive()),legacy)!=Error::notFound)
        return endSave(tx,Error::recovery,false);
    return endSave(tx,Error::ok,true);
}
Error Files::version(const Path& p,FileVersion& out) {
    StorageGuard storageGuard(storageDrive(p.drive()));if(!storageGuard)return Error::busy;
    auto* v=get(p.drive());return v?versionOf(*v,p,out):Error::missingDrive;
}
Error Files::readVersion(const Path& p,void* buf,size_t capacity,size_t& got,FileVersion& out) {
    StorageGuard storageGuard(storageDrive(p.drive()));if(!storageGuard)return Error::busy;
    got=0;
    if(p.root() || (!buf && capacity))return Error::invalid;
    Entry info{};auto e=stat(p,info);if(e!=Error::ok)return e;
    if(info.directory)return Error::denied;
    if(info.size>capacity)return Error::tooLong;
    e=read(p,buf,size_t(info.size),got);
    if(e==Error::ok && got!=info.size)e=Error::io;
    if(e==Error::ok)out=fingerprint(buf,got);
    return e;
}
Error Files::saveVersion(const Path& p,const void* buf,size_t n,const FileVersion* expected,FileVersion& next,Error* primary) {
    StorageGuard storageGuard(storageDrive(p.drive()));if(!storageGuard)return Error::busy;
    if(primary)*primary=Error::ok;
    if(p.root() || (!buf && n))return Error::invalid;
    if(expected){
        FileVersion current{};auto e=version(p,current);
        if(e==Error::notFound || e==Error::denied)return Error::conflict;
        if(e!=Error::ok)return e;
        if(!sameVersion(current,*expected))return Error::conflict;
    } else {
        Entry existing{};auto e=stat(p,existing);
        if(e==Error::ok)return Error::conflict;
        if(e!=Error::notFound)return e;
    }
    const auto e=stagedSave(p,buf,n,expected!=nullptr,primary,true);
    if(e==Error::ok)next=fingerprint(buf,n);
    return e;
}
Error Files::stagedSave(const Path& b,const void* buf,size_t len,bool replace,Error* primary,bool independent) {
    if (primary) *primary=Error::ok;
    if (b.root() || (!buf && len)) return Error::invalid;
    auto* dst=get(b.drive());
    if (!dst) return Error::missingDrive;
    Error e=writable(*dst,b);if(e!=Error::ok)return e;
    Entry old{};e=dst->stat(b,old);
    if(replace){
        if(e!=Error::ok)return e;
        if(old.directory || old.readOnly || old.system || old.hidden)return Error::denied;
    }else if(e!=Error::notFound)return e==Error::ok?Error::exists:e;
    Path output,backup,target=b;
    FileVersion previous{};
    e=replace?storedPath(b,old,target):Error::ok;
    SaveTransaction names{};
    const auto index=indexOf(b.drive());
    if(e==Error::ok && independent){names.target=target;e=saveNames(*dst,names,nextJournal_[index]);output=names.temporary;backup=names.backup;}
    if (e==Error::ok && !independent) e=unused(*dst,target,false,output);
    if (e==Error::ok && !independent) e=unused(*dst,target,true,backup);
    if (e==Error::ok && replace)e=versionOf(*dst,target,previous);
    if (e!=Error::ok)return e;
    const auto next=fingerprint(buf,len);
    const Path* marker=independent?&names.marker:nullptr;
    auto result=[&](Error rc){if(independent&&rc==Error::recovery)recovery_[index]=true;return rc;};
    auto abort=[&](Error rc){if(!independent)return abortJournal(*dst,b.drive(),rc,primary);
        return result(recoverRecord(*dst,b.drive(),*marker)==Error::ok?rc:recovery(rc,primary));};
    e=beginJournal(*dst,target,output,backup,replace?&previous:nullptr,next,primary,marker);
    if(e!=Error::ok)return result(e);
    FileHandle h;e=dst->createNew(h,output);
    if(e!=Error::ok)return abort(e);
    e=finish(*dst,h,output,len ? dst->write(h,buf,len) : Error::ok,primary);
    if(e!=Error::ok)return abort(e);
    return result(publish(*dst,target,output,backup,replace,primary,marker));
}

Error Files::copy(const Path& a, const Path& b, Replace replace, Error* primary) {
    StorageGuard storageGuard(storageDrive(a.drive())|storageDrive(b.drive()));if(!storageGuard)return Error::busy;
    if (primary) *primary=Error::ok;
    auto* src = get(a.drive());
    auto* dst = get(b.drive());
    if (!src || !dst) return Error::missingDrive;
    if (a.root() || b.root()) return Error::invalid;
    auto guard=writable(*dst,b);if(guard!=Error::ok)return guard;
    Entry input, old;
    Error e = src->stat(a, input);
    if (e != Error::ok) return e;
    if (input.directory) return Error::denied;
    e = dst->stat(b, old);
    bool exists = e == Error::ok;
    if (!exists && e != Error::notFound) return e;
    Path output = b, backup, target=b;
    if (exists) {
        if (replace == Replace::no) return Error::exists;
        if (old.directory || old.readOnly) return Error::denied;
        e=storedPath(b,old,target);
        if(e!=Error::ok)return e;
        if (src == dst) {
            bool same;
            e = src->sameFile(a, b, same);
            if (e != Error::ok) return e;
            if (same) return Error::exists;
        }
        e = unused(*dst, target, false, output);
        if (e == Error::ok) e = unused(*dst, target, true, backup);
        if (e != Error::ok) return e;
        FileVersion oldVersion{},nextVersion{};
        e=versionOf(*dst,target,oldVersion);
        if(e==Error::ok)e=versionOf(*src,a,nextVersion);
        if(e==Error::ok)e=beginJournal(*dst,target,output,backup,&oldVersion,nextVersion,primary);
        if(e!=Error::ok)return e;
    }
    FileHandle in,out;e = src->openRead(in,a, 0);
    if (e != Error::ok) return exists?abortJournal(*dst,b.drive(),e,primary):e;
    e = dst->createNew(out,output);
    if (e != Error::ok) { src->closeRead(in); return exists?abortJournal(*dst,b.drive(),e,primary):e; }
    e = transfer(*src,in,*dst,out,input.size);
    Error close = src->closeRead(in);
    e = finish(*dst,out, output, e == Error::ok ? close : e, primary);
    if (!exists)return e;
    if(e!=Error::ok)return abortJournal(*dst,b.drive(),e,primary);

    return publish(*dst,target,output,backup,true,primary);
}

// Do not reserve the bounce buffer in Begin/Commit/Abort or under nested
// path/journal scans. This keeps the fixed service kernel stack bounded.
static __declspec(noinline) Error privateTransferStep(Volume& src,Volume& dst,const Path& a,const Path& temp,TransferState& s){
    unsigned char data[TransferPrivateQuantum];size_t got=0;
    const size_t n=s.total-s.done<TransferPrivateQuantum?size_t(s.total-s.done):TransferPrivateQuantum;
    FileHandle in;auto e=src.openRead(in,a,s.done);if(e!=Error::ok)return e;
    e=src.read(in,data,n,got);const auto close=src.closeRead(in);
    if(e==Error::ok)e=close;if(e!=Error::ok)return e;if(got!=n)return Error::io;
    PreparedAppend prepared{};
    e=dst.prepareAppend(temp,s.done,data,n,0,prepared);
    if(e==Error::ok)e=dst.finishAppend(prepared,0,true);
    if(prepared.transaction.token&&dst.finishAppend(prepared,0,false)!=Error::ok)e=Error::recovery;
    if(e==Error::ok)s.done+=n;
    return e;
}
Error Files::fileTransfer(const Path& a,const Path& b,TransferPhase phase,bool move,bool replace,TransferState& s) {
    StorageGuard guard(storageDrive(a.drive())|storageDrive(b.drive()));if(!guard)return Error::busy;
    auto* src=get(a.drive());auto* dst=get(b.drive());
    if(!src || !dst)return Error::missingDrive;
    if(a.root() || b.root() || reserved(a) || reserved(b))return Error::denied;
    const auto sourceMount=mountGeneration_[indexOf(a.drive())],destinationMount=mountGeneration_[indexOf(b.drive())];
    // Never step, commit or clean up a staged file on a replacement medium.
    if((s.sourceMount||s.destinationMount)&&(s.sourceMount!=sourceMount||s.destinationMount!=destinationMount))return Error::conflict;
    if(phase!=TransferPhase::Begin&&phase!=TransferPhase::RemoveEmptyDir&&(!s.sourceMount||!s.destinationMount))return Error::invalid;
    if(phase==TransferPhase::RemoveEmptyDir){
        if(!move || replace || s.temporary[0] || s.committed)return Error::invalid;
        if(a.drive()==b.drive() && equalName(a.text(),b.text()))return Error::invalid;
        Entry from{},to{};auto e=src->stat(a,from);if(e!=Error::ok)return e;
        e=dst->stat(b,to);if(e!=Error::ok)return e;
        if(!from.directory || !to.directory || from.readOnly || from.system || from.hidden)return Error::denied;
        // Check type and unlink under the same storage lock. A newly created
        // regular file at the old directory name must never be removed.
        e=writable(*src,a);if(e!=Error::ok)return e;
        e=applyMutation(*src,{MutationKind::Remove,&a});if(e==Error::ok)e=src->sync();return e;
    }
    auto e=writable(*dst,b,phase==TransferPhase::Step&&dst->privateAppendSupported());if(e!=Error::ok)return e;
    Path parent,temp;
    if(b.child("..",parent)!=Error::ok)return Error::invalid;
    if(phase==TransferPhase::Begin){
        if(s.temporary[0] || s.committed)return Error::invalid;
        Entry input{},old{};
        e=src->stat(a,input);if(e!=Error::ok)return e;
        if(input.directory || (move && (input.readOnly || input.system || input.hidden)))return Error::denied;
        if(move){e=writable(*src,a);if(e!=Error::ok)return e;}
        e=dst->stat(b,old);const bool exists=e==Error::ok;
        if(!exists && e!=Error::notFound)return e;
        if(exists && src==dst){bool same=false;e=src->sameFile(a,b,same);if(e!=Error::ok)return e;if(same)return Error::invalid;}
        if(exists && (old.directory || old.readOnly || old.system || old.hidden))return Error::denied;
        TransferState next{};next.total=input.size;next.hadOld=exists;next.sourceMount=sourceMount;next.destinationMount=destinationMount;
        if(exists){e=versionOf(*dst,b,next.previous);if(e!=Error::ok)return e;}
        // An Ask/Replace response applies only to the version that caused
        // the conflict, not to a newer document created while the UI waited.
        if(s.hadOld && (!exists || !sameVersion(s.previous,next.previous)))return Error::conflict;
        if(exists && !replace){s=next;return Error::exists;}
        e=unused(*dst,b,false,temp,true);if(e!=Error::ok)return e;
        FileHandle h;e=dst->createNew(h,temp);if(e!=Error::ok)return e;
        e=finish(*dst,h,temp,Error::ok);if(e!=Error::ok)return e;
        memcpy(next.temporary,temp.name(),13);s=next;return Error::ok;
    }
    if(s.committed || s.hadOld>1 || s.done>s.total || !terminated(s.temporary,sizeof s.temporary) ||
       memcmp(s.temporary,"FO000",5) || !scratch(s.temporary,".TMP") || parent.child(s.temporary,temp)!=Error::ok)return Error::invalid;
    if(phase==TransferPhase::Abort){
        e=dst->remove(temp);if(e==Error::notFound)e=Error::ok;
        if(e==Error::ok)e=dst->sync();if(e==Error::ok)s.temporary[0]=0;
        return e;
    }
    if(phase==TransferPhase::Step){
        if(s.done==s.total)return Error::ok;
        if(dst->privateAppendSupported()){
            // The trusted FileOps service keeps its revision guard for this
            // quantum. Use the same WAL3 allocator, but never leave a bank in
            // a user-owned TransferState between syscalls.
            e=privateTransferStep(*src,*dst,a,temp,s);
            if(e==Error::recovery)recovery_[indexOf(b.drive())]=true;
            if(e!=Error::busy||dst->privateAppendPending())return e;
            // No private bank survived a capacity-limited attempt.
        }
        FileSize n=s.total-s.done;if(n>TransferQuantum)n=TransferQuantum;
        FileHandle in,out;e=src->openRead(in,a,s.done);if(e!=Error::ok)return e;
        e=dst->openAppend(out,temp,s.done);
        if(e!=Error::ok){src->closeRead(in);return e;}
        e=transfer(*src,in,*dst,out,n);
        const auto r=src->closeRead(in),w=dst->closeWrite(out);
        if(e==Error::ok)e=r;if(e==Error::ok)e=w;
        if(e==Error::ok)s.done+=n;return e;
    }
    if(phase!=TransferPhase::Commit || s.done!=s.total)return Error::invalid;
    // Recheck both files while keeping the lock until durable publication
    // and (for Move) source removal. No mismatched or partial copy is published.
    FileVersion actual{},staged{};
    e=versionOf(*src,a,actual);if(e!=Error::ok)return e;
    e=versionOf(*dst,temp,staged);if(e!=Error::ok)return e;
    if(actual.size!=s.total || !sameVersion(actual,staged))return Error::conflict;
    if(move){e=writable(*src,a);if(e!=Error::ok)return e;}
    Entry old{};e=dst->stat(b,old);Path target=b,backup;
    if(s.hadOld){
        if(e!=Error::ok || old.directory || old.readOnly || old.system || old.hidden)return Error::conflict;
        if(src==dst){bool same=false;e=src->sameFile(a,b,same);if(e!=Error::ok)return e;if(same)return Error::conflict;}
        if(!matches(*dst,b,s.previous))return Error::conflict;
        e=storedPath(b,old,target);if(e!=Error::ok)return e;
    }else if(e!=Error::notFound)return e==Error::ok?Error::conflict:e;
    SaveTransaction names{};names.target=target;const auto index=indexOf(b.drive());
    e=saveNames(*dst,names,nextJournal_[index]);if(e!=Error::ok)return e;
    e=beginJournal(*dst,target,temp,names.backup,s.hadOld?&s.previous:nullptr,staged,nullptr,&names.marker);
    if(e==Error::ok)e=publish(*dst,target,temp,names.backup,s.hadOld!=0,nullptr,&names.marker);
    if(e!=Error::ok){if(e==Error::recovery)recovery_[index]=true;return e;}
    s.committed=1;s.temporary[0]=0;
    if(move){e=applyMutation(*src,{MutationKind::Remove,&a});if(e==Error::ok)e=src->sync();}
    return e;
}
}

