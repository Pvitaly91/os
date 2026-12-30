#include "fs/files.hpp"
#include <string.h>

namespace os {
namespace {
StorageEnter enterStorage;
StorageLeave leaveStorage;
class StorageGuard {
    bool locked;
public:
    StorageGuard():locked(!enterStorage || enterStorage()){}
    ~StorageGuard(){if(locked && leaveStorage)leaveStorage();}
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
    case Error::recovery: return "Recovery required. Keep OSRECV.JRN and OS*.TMP / OS*.BAK";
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
static bool reserved(const Path& p) {
    if(p.name()==p.text()+3 && equalName(p.name(),"OSRECV.JRN"))return true;
    const char* s=p.name();
    if(strlen(s)!=12 || (s[0]!='F' && s[0]!='f') || (s[1]!='O' && s[1]!='o') || !equalName(s+8,".TMP"))return false;
    for(unsigned i=2;i<8;++i)if(!strchr("0123456789ABCDEFabcdef",s[i]))return false;
    return true;
}
// The kernel serializes all filesystem calls. Never mutate a volume while an
// unresolved transaction is present (including an unrecognized journal).
static Error writable(Volume& v,const Path& p) {
    if (reserved(p)) return Error::denied;
    Entry info{};
    const auto e=v.stat(journalPath(p.drive()),info);
    return e==Error::notFound?Error::ok:e==Error::ok?Error::recovery:e;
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
        if(removable)removableMask_|=uint32_t(1)<<n;else removableMask_&=~(uint32_t(1)<<n);
        if(!++mountGeneration_[n])++mountGeneration_[n];
        if(recoverVolume(v,char('A'+n))!=Error::ok)recoveryMask_|=uint32_t(1)<<n;
        else recoveryMask_&=~(uint32_t(1)<<n);
    }
    return e;
}
bool Files::recoveryPending(char d) const {
    const int n=indexOf(d);return n>=0 && (recoveryMask_&(uint32_t(1)<<n));
}
Error Files::unmount(char d) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    auto* v = get(d);
    if (!v) return Error::missingDrive;
    Error e = v->sync();
    if (e == Error::ok) e = v->unmount();
    if (e == Error::ok) {const auto i=indexOf(d);volumes_[i]=nullptr;removableMask_&=~(uint32_t(1)<<i);}
    return e;
}
Error Files::detach(char d) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    auto* v=get(d);if(!v)return Error::missingDrive;
    const auto e=v->unmount();
    if(e==Error::ok){const auto i=indexOf(d);volumes_[i]=nullptr;removableMask_&=~(uint32_t(1)<<i);recoveryMask_&=~(uint32_t(1)<<i);}
    return e;
}
Error Files::sync(char d) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    auto* v = get(d);
    return v ? v->sync() : Error::missingDrive;
}
Error Files::space(char d, Space& s) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    auto* v = get(d);
    return v ? v->space(s) : Error::missingDrive;
}
Error Files::stat(const Path& p, Entry& entry) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    auto* v = get(p.drive());
    return v ? v->stat(p, entry) : Error::missingDrive;
}
Error Files::sameFile(const Path& a,const Path& b,bool& same) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    same=false;
    auto* src=get(a.drive());auto* dst=get(b.drive());
    if(!src || !dst)return Error::missingDrive;
    if(a.root() || b.root())return Error::invalid;
    return src==dst?src->sameFile(a,b,same):Error::ok;
}
Error Files::list(const Path& p, Visitor fn, void* ctx) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    if (!fn) return Error::invalid;
    auto* v = get(p.drive());
    return v ? v->list(p, fn, ctx) : Error::missingDrive;
}
Error Files::mkdir(const Path& p) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    if (p.root()) return Error::exists;
    auto* v = get(p.drive());
    if(!v)return Error::missingDrive;
    const auto e=writable(*v,p);return e==Error::ok?v->mkdir(p):e;
}
Error Files::remove(const Path& p) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    if (p.root()) return Error::denied;
    auto* v = get(p.drive());
    if(!v)return Error::missingDrive;
    const auto e=writable(*v,p);return e==Error::ok?v->remove(p):e;
}
Error Files::rename(const Path& a, const Path& b) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    if (a.root() || b.root()) return Error::denied;
    if (a.drive() != b.drive()) return Error::crossDevice;
    auto* v = get(a.drive());
    if(!v)return Error::missingDrive;
    auto e=writable(*v,a);if(e==Error::ok)e=writable(*v,b);
    return e==Error::ok?v->rename(a,b):e;
}
Error Files::mutate(const Path& a,const Path* b,bool directory,FileSize size){
    StorageGuard guard;if(!guard)return Error::busy;
    if(a.root() || (b && (b->root() || a.drive()!=b->drive())))return Error::denied;
    auto* v=get(a.drive());if(!v)return Error::missingDrive;
    auto e=writable(*v,a);if(e!=Error::ok)return e;
    Entry info{};e=v->stat(a,info);if(e!=Error::ok)return e;
    if(info.readOnly || info.hidden || info.system)return Error::denied;
    if(info.directory!=directory || (!directory && info.size!=size))return Error::conflict;
    if(b){
        e=writable(*v,*b);if(e!=Error::ok)return e;
        Entry existing{};e=v->stat(*b,existing);if(e!=Error::notFound)return e==Error::ok?Error::exists:e;
        e=v->rename(a,*b);
    }else e=v->remove(a);
    if(e==Error::ok && v->sync()!=Error::ok)return Error::recovery;
    return e;
}
Error Files::read(const Path& p, void* buf, size_t len, size_t& done, FileSize pos) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    done = 0;
    if ((!buf && len) || p.root()) return Error::invalid;
    auto* v = get(p.drive());
    if (!v) return Error::missingDrive;
    Error e = v->openRead(p, pos);
    if (e != Error::ok) return e;
    if (len) e = v->read(buf, len, done);
    Error close = v->closeRead();
    return e == Error::ok ? close : e;
}
static Error recovery(Error cause, Error* primary) {
    if (primary) *primary=cause;
    return Error::recovery;
}
static Error finish(Volume& v, const Path& p, Error e, Error* primary=nullptr) {
    Error close = v.closeWrite();
    if (e == Error::ok) e = close;
    if (e != Error::ok && v.remove(p) != Error::ok) return recovery(e,primary);
    return e;
}
Error Files::create(const Path& p, const void* buf, size_t len) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    if ((!buf && len) || p.root()) return Error::invalid;
    auto* v = get(p.drive());
    if (!v) return Error::missingDrive;
    Error e = writable(*v,p);
    if(e==Error::ok)e=v->createNew(p);
    if (e != Error::ok) return e;
    return finish(*v, p, len ? v->write(buf, len) : Error::ok);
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

static Error transfer(Volume& src, Volume& dst, FileSize size) {
    unsigned char data[CopyBuffer];
    while (size) {
        size_t len = size < CopyBuffer ? (size_t)size : CopyBuffer;
        size_t done;
        Error e = src.read(data, len, done);
        if (e != Error::ok) return e;
        if (done != len) return Error::io;
        e = dst.write(data, done);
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
    e=v.openRead(p,0);if(e!=Error::ok)return e;
    Digest digest;uint8_t data[4096];FileSize left=info.size;
    while(left){
        size_t n=left<sizeof data?size_t(left):sizeof data,got=0;
        e=v.read(data,n,got);if(e!=Error::ok || got!=n){if(e==Error::ok)e=Error::io;break;}
        digest.add(data,n);left-=n;
    }
    const auto close=v.closeRead();if(e==Error::ok)e=close;
    if(e==Error::ok)out=digest.result();return e;
}
// One durable, checksummed redo/rollback record per volume. The record is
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
                   const FileVersion* old,const FileVersion& next,Error* primary) {
    Journal j{};j.magic=JournalMagic;j.hadOld=old!=nullptr;
    if(old)j.oldVersion=*old;j.newVersion=next;
    memcpy(j.target,target.text(),strlen(target.text())+1);
    memcpy(j.temporary,output.name(),13);memcpy(j.backup,backup.name(),13);
    const auto hash=journalDigest(j);memcpy(j.checksum,hash.digest,32);
    const auto marker=journalPath(target.drive());
    auto e=v.createNew(marker);if(e!=Error::ok)return e;
    e=finish(v,marker,v.write(&j,sizeof j),primary);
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

static Error recoverVolume(Volume& v,char drive) {
    const auto marker=journalPath(drive);
    Entry info{};auto e=v.stat(marker,info);
    if(e==Error::notFound)return Error::ok;
    if(e!=Error::ok || info.directory || info.size!=sizeof(Journal))return Error::recovery;
    Journal j{};size_t n=0;
    e=v.openRead(marker,0);if(e!=Error::ok)return Error::recovery;
    e=v.read(&j,sizeof j,n);auto close=v.closeRead();
    if(e!=Error::ok || close!=Error::ok || n!=sizeof j)return Error::recovery;
    const auto hash=journalDigest(j);
    if(j.magic!=JournalMagic || j.hadOld>1 || memcmp(j.checksum,hash.digest,32) ||
       !terminated(j.target,sizeof j.target) || !terminated(j.temporary,sizeof j.temporary) ||
       !terminated(j.backup,sizeof j.backup) || !scratch(j.temporary,".TMP") || !scratch(j.backup,".BAK"))return Error::recovery;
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
static Error abortJournal(Volume& v,char drive,Error cause,Error* primary) {
    if(recoverVolume(v,drive)!=Error::ok)return recovery(cause,primary);
    return cause;
}
static Error publish(Volume& v,const Path& target,const Path& output,const Path& backup,
                     bool hadOld,Error* primary) {
    auto e=durable(v,Error::ok);
    if(e!=Error::ok)return abortJournal(v,target.drive(),e,primary);
    if(hadOld)e=durable(v,v.rename(target,backup));
    if(e==Error::ok)e=durable(v,v.rename(output,target));
    if(e==Error::ok && hadOld)e=durable(v,v.remove(backup));
    if(e==Error::ok)e=durable(v,v.remove(journalPath(target.drive())));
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
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    return stagedSave(b,buf,len,true,primary);
}
Error Files::version(const Path& p,FileVersion& out) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
    auto* v=get(p.drive());return v?versionOf(*v,p,out):Error::missingDrive;
}
Error Files::readVersion(const Path& p,void* buf,size_t capacity,size_t& got,FileVersion& out) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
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
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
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
    const auto e=stagedSave(p,buf,n,expected!=nullptr,primary);
    if(e==Error::ok)next=fingerprint(buf,n);
    return e;
}
Error Files::stagedSave(const Path& b,const void* buf,size_t len,bool replace,Error* primary) {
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
    if (e==Error::ok) e=unused(*dst,target,false,output);
    if (e==Error::ok) e=unused(*dst,target,true,backup);
    if (e==Error::ok && replace)e=versionOf(*dst,target,previous);
    if (e!=Error::ok)return e;
    const auto next=fingerprint(buf,len);
    e=beginJournal(*dst,target,output,backup,replace?&previous:nullptr,next,primary);
    if(e!=Error::ok)return e;
    e=dst->createNew(output);
    if(e!=Error::ok)return abortJournal(*dst,b.drive(),e,primary);
    e=finish(*dst,output,len ? dst->write(buf,len) : Error::ok,primary);
    if(e!=Error::ok)return abortJournal(*dst,b.drive(),e,primary);
    return publish(*dst,target,output,backup,replace,primary);
}

Error Files::copy(const Path& a, const Path& b, Replace replace, Error* primary) {
    StorageGuard storageGuard;if(!storageGuard)return Error::busy;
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
    e = src->openRead(a, 0);
    if (e != Error::ok) return exists?abortJournal(*dst,b.drive(),e,primary):e;
    e = dst->createNew(output);
    if (e != Error::ok) { src->closeRead(); return exists?abortJournal(*dst,b.drive(),e,primary):e; }
    e = transfer(*src, *dst, input.size);
    Error close = src->closeRead();
    e = finish(*dst, output, e == Error::ok ? close : e, primary);
    if (!exists)return e;
    if(e!=Error::ok)return abortJournal(*dst,b.drive(),e,primary);

    return publish(*dst,target,output,backup,true,primary);
}

Error Files::fileTransfer(const Path& a,const Path& b,TransferPhase phase,bool move,bool replace,TransferState& s) {
    StorageGuard guard;if(!guard)return Error::busy;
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
        e=src->remove(a);if(e==Error::ok)e=src->sync();return e;
    }
    auto e=writable(*dst,b);if(e!=Error::ok)return e;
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
        e=dst->createNew(temp);if(e!=Error::ok)return e;
        e=finish(*dst,temp,Error::ok);if(e!=Error::ok)return e;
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
        FileSize n=s.total-s.done;if(n>TransferQuantum)n=TransferQuantum;
        e=src->openRead(a,s.done);if(e!=Error::ok)return e;
        e=dst->openAppend(temp,s.done);
        if(e!=Error::ok){src->closeRead();return e;}
        e=transfer(*src,*dst,n);
        const auto r=src->closeRead(),w=dst->closeWrite();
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
    e=unused(*dst,target,true,backup);if(e!=Error::ok)return e;
    e=beginJournal(*dst,target,temp,backup,s.hadOld?&s.previous:nullptr,staged,nullptr);if(e!=Error::ok)return e;
    e=publish(*dst,target,temp,backup,s.hadOld!=0,nullptr);if(e!=Error::ok)return e;
    s.committed=1;s.temporary[0]=0;
    if(move){e=src->remove(a);if(e==Error::ok)e=src->sync();}
    return e;
}
}

