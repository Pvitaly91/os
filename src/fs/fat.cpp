#include "fs/fat.hpp"
#include "diskio.h"
#include "storage/trace.h"
#include "storage/metadata_lock.h"
#include <string.h>

inline void* operator new(size_t,void* p) noexcept {return p;}
namespace os {
namespace {
constexpr uint32_t Allocation= META_FAT|META_BITMAP;
constexpr uint32_t Lookup=Allocation|META_DIRECTORY;
constexpr uint32_t MetadataMutation=Lookup|META_INFO|META_WORKSPACE;
class MetadataGuard {
    MetadataLease lease{};
public:
    MetadataGuard(unsigned slot,uint32_t shared,uint32_t exclusive,bool conservative=false){
        metadata_lock_try(slot,conservative?0:shared,conservative?MetadataMutation:exclusive,&lease);
    }
    ~MetadataGuard(){if(lease.held)metadata_lock_release(&lease);}
    explicit operator bool() const{return lease.held!=0;}
    MetadataGuard(const MetadataGuard&)=delete;
    MetadataGuard& operator=(const MetadataGuard&)=delete;
};
}
static_assert(sizeof(FIL)<=sizeof(FileHandle)&&alignof(FIL)<=alignof(FileHandle));
static FIL& handle(FileHandle& h){return *reinterpret_cast<FIL*>(h.opaque);}
static FIL& openHandle(FileHandle& h){return *new(h.opaque) FIL{};}
static_assert(sizeof(FSIZE_t) == 8 && sizeof(LBA_t) == 8 && sizeof(UINT) == 4);
static_assert(FF_LFN_UNICODE == 2 && FF_LFN_BUF + 1 == NameCapacity);
static_assert(FF_USE_MKFS == 0, "formatter must be isolated");

static Error result(FRESULT r) {
    switch (r) {
    case FR_OK: return Error::ok;
    case FR_NO_FILE: case FR_NO_PATH: return Error::notFound;
    case FR_DISK_ERR: case FR_TIMEOUT: return Error::io;
    case FR_NOT_READY: case FR_INVALID_DRIVE: case FR_NOT_ENABLED: return Error::missingDrive;
    case FR_NO_FILESYSTEM: return Error::noFilesystem;
    case FR_WRITE_PROTECTED: return Error::readOnly;
    case FR_INVALID_NAME: case FR_INVALID_PARAMETER: return Error::invalid;
    case FR_DENIED: return Error::denied;
    case FR_EXIST: return Error::exists;
    case FR_LOCKED: case FR_TOO_MANY_OPEN_FILES: return Error::busy;
    default: return Error::internal;
    }
}

static void describe(const FILINFO& fi, Entry& out) {
    memcpy(out.name, fi.fname, strlen(fi.fname)+1);
    out.size = fi.fsize;
    out.directory = (fi.fattrib & AM_DIR) != 0;
    out.readOnly = (fi.fattrib & AM_RDO) != 0;
    out.hidden = (fi.fattrib & AM_HID) != 0;
    out.system = (fi.fattrib & AM_SYS) != 0;
    out.archive = (fi.fattrib & AM_ARC) != 0;
    out.modified = (uint32_t(fi.fdate)<<16)|fi.ftime;
    out.created = (uint32_t(fi.crdate)<<16)|fi.crtime;
    out.accessed = (uint32_t(fi.acdate)<<16)|fi.actime;
    out.accessTime = fi.actime_valid != 0;
}
void FatVolume::native(const Path& p, char* dest) const {
    dest[0] = char('C' + slot_);
    const char* s = p.text() + 1;
    while (*s) {
        *++dest = *s == '\\' ? '/' : *s;
        ++s;
    }
    *++dest = 0;
}
Error FatVolume::mount() {
    if (slot_ >= FF_VOLUMES) return Error::invalid;
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard||writer_||block_tx_preparing(slot_))return Error::busy;
    metadataWriter_=false;writerFailed_=false;
    char id[] = { char('C' + slot_), ':', 0 };
    Error e = result(f_mount(&fs_, id, 1));
    if (e != Error::ok) f_mount(nullptr, id, 0);
    return e;
}
Error FatVolume::unmount() {
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard||writer_||block_tx_preparing(slot_))return Error::busy;
    char id[] = { char('C' + slot_), ':', 0 };
    return result(f_mount(nullptr, id, 0));
}
Error FatVolume::sync() {
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    return disk_ioctl(slot_, CTRL_SYNC, nullptr) == RES_OK ? Error::ok : Error::io;
}
bool FatVolume::needsMutationGuard() const {
    // The outer storage-domain gate protects this inspection. A lazy mount or
    // window eviction during a read can write metadata; reserve all classes.
    return writer_||!fs_.fs_type||fs_.wflag||fs_.fat_dirty||fs_.bitmap_dirty||
        (disk_status(slot_)&STA_NOINIT);
}
Error FatVolume::space(Space& out) {
    MetadataGuard guard(slot_,Allocation,META_INFO|META_WORKSPACE,needsMutationGuard());if(!guard)return Error::busy;
    char id[] = { char('C' + slot_), ':', 0 };
    FATFS* fs;
    DWORD freeClusters;
    Error e = result(f_getfree(id, &freeClusters, &fs));
    if (e != Error::ok) return e;
    switch (fs->fs_type) {
    case FS_FAT12: out.type = "FAT12"; break;
    case FS_FAT16: out.type = "FAT16"; break;
    case FS_FAT32: out.type = "FAT32"; break;
    case FS_EXFAT: out.type = "exFAT"; break;
    default: return Error::noFilesystem;
    }
    FileSize bytes = FileSize(fs->csize) * FF_MAX_SS;
    out.capacity = (fs->n_fatent - 2) * bytes;
    out.free = freeClusters * bytes;
    return Error::ok;
}
Error FatVolume::stat(const Path& p, Entry& info) {
    MetadataGuard guard(slot_,Lookup,META_WORKSPACE,needsMutationGuard());if(!guard)return Error::busy;
    if (p.root()) { info = {}; info.directory = true; return Error::ok; }
    char path[PathCapacity];
    native(p, path);
    FILINFO fi{};
    Error e = result(f_stat(path, &fi));
    if (e == Error::ok) describe(fi, info);
    return e;
}
Error FatVolume::list(const Path& p, Visitor fn, void* ctx) {
    MetadataGuard guard(slot_,Lookup,META_WORKSPACE,needsMutationGuard());if(!guard)return Error::busy;
    char path[PathCapacity];
    native(p, path);
    DIR dir;
    Error e = result(f_opendir(&dir, path));
    if (e != Error::ok) return e;
    for (;;) {
        FILINFO fi{};
        e = result(f_readdir(&dir, &fi));
        if (e != Error::ok || !fi.fname[0]) break;
        Entry entry{};
        describe(fi, entry);
        if (!fn(ctx, entry)) break;
    }
    Error close = result(f_closedir(&dir));
    return e == Error::ok ? close : e;
}
Error FatVolume::mkdir(const Path& p) {
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    char path[PathCapacity];
    native(p, path);
    int scope;auto e=beginMetadata(scope);if(e!=Error::ok)return e;
    FRESULT r=f_mkdir(path);
    trace_io("f_mkdir",slot_,r,0,0);
    return finishMetadata(scope,r);
}
Error FatVolume::remove(const Path& p) {
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    char path[PathCapacity];
    native(p, path);
    int scope;auto e=beginMetadata(scope);if(e!=Error::ok)return e;
    FRESULT r=f_unlink(path);
    trace_io("f_unlink",slot_,r,0,0);
    return finishMetadata(scope,r);
}
Error FatVolume::rename(const Path& a, const Path& b) {
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    char from[PathCapacity], to[PathCapacity];
    native(a, from);
    native(b, to);
    int scope;auto e=beginMetadata(scope);if(e!=Error::ok)return e;
    FRESULT r=f_rename(from,to);
    trace_io("f_rename",slot_,r,0,0);
    return finishMetadata(scope,r);
}
Error FatVolume::beginMetadata(int& scope){
    if(writer_||block_tx_preparing(slot_))return Error::busy;
    // Recover invalidated FatFs state before acquiring WAL ownership. A lazy
    // remount inside an active WAL scope would otherwise reset that scope.
    if(!fs_.fs_type||(disk_status(slot_)&STA_NOINIT)){
        char id[]={char('C'+slot_),':',0};
        const auto e=result(f_mount(&fs_,id,1));if(e!=Error::ok)return e;
    }
    if(disk_status(slot_)&STA_PROTECT)return Error::readOnly;
    scope=block_metadata_begin(slot_);return scope<0?Error::io:Error::ok;
}
Error FatVolume::finishMetadata(int scope,FRESULT rc){
    if(scope<=0)return result(rc);
    if(block_metadata_end(slot_,rc==FR_OK)){
        // Publication may be durable despite an I/O failure. Do not retain
        // dirty allocation/directory state or claim the operation was undone.
        fs_.fs_type=0;fs_.wflag=0;fs_.fat_dirty=0;fs_.bitmap_dirty=0;return Error::recovery;
    }
    if(rc!=FR_OK){
        // Failed scopes never changed home metadata. Re-mount to discard
        // any in-memory allocation counters/window and invalidate stale FILs.
        fs_.fs_type=0;fs_.wflag=0;fs_.fat_dirty=0;fs_.bitmap_dirty=0;
    }
    return result(rc);
}
Error FatVolume::sameFile(const Path& a, const Path& b, bool& same) {
    MetadataGuard guard(slot_,Lookup,META_WORKSPACE,needsMutationGuard());if(!guard)return Error::busy;
    // Compare entry locations, not names or first clusters. A FAT short alias
    // may name the same file, and two different empty files share cluster 0.
    char path[PathCapacity];
    FIL first{}, second{};
    native(a, path);
    Error e = result(f_open(&first, path, FA_READ));
    if (e != Error::ok) return e;
    native(b, path);
    e = result(f_open(&second, path, FA_READ));
    if (e == Error::ok) {
        if (fs_.fs_type == FS_EXFAT)
            same = first.obj.c_scl == second.obj.c_scl && first.obj.c_ofs == second.obj.c_ofs;
        else
            same = first.dir_sect == second.dir_sect && first.dir_ptr == second.dir_ptr;
        e = result(f_close(&second));
    }
    Error close = result(f_close(&first));
    return e == Error::ok ? close : e;
}
bool FatVolume::snapshot(const Path& p,FileSize offset,size_t bytes,BlockSnapshot& out){
    MetadataGuard guard(slot_,Lookup,META_WORKSPACE,needsMutationGuard());if(!guard)return false;
    if(bytes<4096||bytes>65536||!block_remote_safe(slot_))return false;
    BlockCacheStats stats{};block_cache_stats(&stats);if(!stats.pages)return false;
    char path[PathCapacity];native(p,path);FIL file{};
    if(f_open(&file,path,FA_READ)!=FR_OK)return false;
    Sector sectors[BLOCK_CACHE_MAX_READ];UINT count=0,actual=0;
    auto rc=f_readmap(&file,offset,(UINT)bytes,sectors,BLOCK_CACHE_MAX_READ,&count,&actual);
    const auto close=f_close(&file);
    if(rc!=FR_OK||close!=FR_OK||!actual)return false;
    return block_cache_pin(slot_,sectors,count,(unsigned)(offset%BLOCK_SIZE),actual,&out)!=0;
}
Error FatVolume::openRead(FileHandle& h,const Path& p, FileSize offset) {
    MetadataGuard guard(slot_,Lookup,META_WORKSPACE,needsMutationGuard());if(!guard)return Error::busy;
    auto& in_=openHandle(h);
    char path[PathCapacity];
    native(p, path);
    Error e = result(f_open(&in_, path, FA_READ));
    if (e != Error::ok) return e;
    if (offset > f_size(&in_)) e = Error::invalid;
    else if (offset) e = result(f_lseek(&in_, offset));
    if (e != Error::ok) f_close(&in_);
    return e;
}
Error FatVolume::read(FileHandle& h,void* buf, size_t len, size_t& done) {
    MetadataGuard guard(slot_,Lookup,META_WORKSPACE,needsMutationGuard());if(!guard){done=0;return Error::busy;}
    auto& in_=handle(h);
    done = 0;
    while (len) {
        UINT part = len > CopyBuffer ? (UINT)CopyBuffer : (UINT)len;
        UINT n;
        FRESULT r=f_read(&in_, static_cast<BYTE*>(buf) + done, part, &n);
        trace_io("f_read",slot_,r,part,n);
        Error e = result(r);
        if (e != Error::ok) return e;
        done += n;
        if (n < part) break;
        len -= n;
    }
    return Error::ok;
}
Error FatVolume::closeRead(FileHandle& h) {
    MetadataGuard guard(slot_,Lookup,META_WORKSPACE,needsMutationGuard());if(!guard)return Error::busy;
    auto& in_=handle(h);
    FRESULT r=f_close(&in_);
    trace_io("close_read",slot_,r,in_.obj.fs!=nullptr,0);
    return result(r);
}
Error FatVolume::createNew(FileHandle& h,const Path& p) {
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard||writer_)return Error::busy;
    auto& out_=openHandle(h);
    char path[PathCapacity];
    native(p, path);
    int scope;auto e=beginMetadata(scope);if(e!=Error::ok)return e;
    FRESULT r=f_open(&out_,path,FA_CREATE_NEW | FA_WRITE);
    trace_io("create",slot_,r,0,0);
    if(r!=FR_OK)return finishMetadata(scope,r);
    metadataWriter_=scope>0;writerFailed_=false;writer_=&h;return Error::ok;
}
Error FatVolume::openAppend(FileHandle& h,const Path& p,FileSize expected) {
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard||writer_)return Error::busy;
    auto& out_=openHandle(h);
    char path[PathCapacity];native(p,path);
    int scope;auto e=beginMetadata(scope);if(e!=Error::ok)return e;
    const auto rc=f_open(&out_,path,FA_WRITE|FA_OPEN_EXISTING);
    if(rc!=FR_OK)return finishMetadata(scope,rc);
    metadataWriter_=scope>0;writerFailed_=false;writer_=&h;e=Error::ok;
    if(f_size(&out_)!=expected)e=Error::conflict;
    else e=result(f_lseek(&out_,expected));
    if(e!=Error::ok)closeWriteImpl(h);
    return e;
}
Error FatVolume::write(FileHandle& h,const void* buf, size_t len) {
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    return writeImpl(h,buf,len);
}
Error FatVolume::writeImpl(FileHandle& h,const void* buf,size_t len){
    if(writer_!=&h)return Error::invalid;
    auto& out_=handle(h);
    const BYTE* data = static_cast<const BYTE*>(buf);
    while (len) {
        UINT part = len > CopyBuffer ? (UINT)CopyBuffer : (UINT)len;
        UINT n;
        FRESULT r=f_write(&out_,data,part,&n);
        trace_io("f_write",slot_,r,part,n);
        Error e = result(r);
        if (e != Error::ok){writerFailed_=true;return e;}
        if (n != part){writerFailed_=true;return Error::noSpace;}
        data += n;
        len -= n;
    }
    return Error::ok;
}
// Deferred data only for the journal-owned scratch file. Drain before
// close/sync can expose any of its metadata. No dirty page survives a phase.
Error FatVolume::writeBuffered(FileHandle& h,const void* data,size_t n){
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    if(writer_!=&h)return Error::invalid;
    block_writeback_begin(slot_);auto e=writeImpl(h,data,n);
    const auto flush=block_writeback_end(slot_,e==Error::ok);
    if(flush)writerFailed_=true;
    return e==Error::ok&&flush?Error::io:e;
}
Error FatVolume::closeWrite(FileHandle& h) {
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    return closeWriteImpl(h);
}
Error FatVolume::closeWriteImpl(FileHandle& h){
    if(writer_!=&h)return Error::invalid;
    auto& out_=handle(h);
    FRESULT r=f_close(&out_);
    // R0.16 f_close calls f_sync first, retaining the object on failure.
    // With no locks, discard the failed writer before unlink. Do not
    // resubmit data or let the stale FIL survive into another copy.
    static_assert(FF_FS_LOCK==0);
    if (r==FR_DISK_ERR || r==FR_OK) trace_io("sync_in_close",slot_,r,0,0);
    trace_io("close_write",slot_,r,out_.obj.fs!=nullptr,0);
    if (r!=FR_OK) out_={};
    const bool scope=metadataWriter_,failed=writerFailed_;
    metadataWriter_=false;writerFailed_=false;writer_=nullptr;
    if(scope&&failed&&r==FR_OK)r=FR_DISK_ERR;
    return finishMetadata(scope?1:0,r);
}
static Error txError(int r){
    if(!r)return Error::ok;
    if(r==BLOCK_TX_CONFLICT||r==BLOCK_TX_FULL)return Error::busy;
    return r==BLOCK_TX_RECOVERY?Error::recovery:Error::io;
}
Error FatVolume::beginPrivate(FATFS& local,uint32_t owner,PreparedAppend& out){
    if(!block_tx_available(slot_))return Error::denied;
    if(out.transaction.token||needsMutationGuard())return Error::busy;
    // A local copy of mounted geometry, not a second mount. No dirty or
    // previously read window may be inherited without a WAL read claim.
    local=fs_;local.winsect=local.fatsect=local.bitmapsect=(LBA_t)-1;
    local.wflag=local.fat_dirty=local.bitmap_dirty=0;local.free_clst=0xffffffffu;local.fsi_flag&=0x80;
    local.lfnbuf=nullptr;local.dirbuf=nullptr;
    int rc=block_tx_begin(slot_,&out.transaction);if(rc)return txError(rc);out.owner=owner;
    rc=block_tx_select(&out.transaction);
    if(rc||!f_exchange_context(slot_,&fs_,&local)){
        if(!rc)block_tx_unselect(&out.transaction);
        block_tx_end(&out.transaction,0);return Error::internal;
    }
    return Error::ok;
}
Error FatVolume::endPrivate(FATFS& local,PreparedAppend& out,Error e){
    // Restore the registered primary context before returning or yielding.
    const auto restored=f_exchange_context(slot_,&local,&fs_);
    const int rc=block_tx_unselect(&out.transaction);if(rc)e=txError(rc);
    if(!restored)e=Error::internal;
    if(e!=Error::ok){if(block_tx_end(&out.transaction,0))e=Error::recovery;if(e==Error::recovery)fs_.fs_type=0;}
    return e;
}
Error FatVolume::prepareAppend(const Path& p,FileSize expected,const void* data,size_t len,uint32_t owner,PreparedAppend& out){
    if(out.transaction.token||!data||!len||len>CopyBuffer||p.root())return Error::invalid;
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    FATFS local;auto e=beginPrivate(local,owner,out);if(e!=Error::ok)return e;
    char path[PathCapacity];native(p,path);FIL file{};
    e=result(f_open(&file,path,FA_WRITE|FA_OPEN_EXISTING));
    if(e==Error::ok){
        if(f_size(&file)!=expected)e=Error::conflict;
        else e=result(f_lseek(&file,expected));
        if(e==Error::ok){UINT n=0;e=result(f_write(&file,data,(UINT)len,&n));if(e==Error::ok&&n!=len)e=Error::noSpace;}
        const auto close=result(f_close(&file));if(e==Error::ok)e=close;
    }
    return endPrivate(local,out,e);
}
Error FatVolume::prepareMutations(const Mutation* steps,size_t count,uint32_t owner,PreparedAppend& out){
    if(!steps||!count||out.transaction.token)return Error::invalid;
    const char drive=steps[0].path?steps[0].path->drive():0;
    for(size_t i=0;i<count;++i){
        const auto& m=steps[i];
        if(!m.path||!drive||m.path->drive()!=drive||m.path->root())return Error::invalid;
        if(m.kind==MutationKind::Rename&&(!m.destination||m.destination->drive()!=drive||m.destination->root()))return Error::invalid;
        if(m.kind==MutationKind::Create&&((!m.data&&m.bytes)||m.bytes>CopyBuffer))return Error::invalid;
    }
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    FATFS local;auto e=beginPrivate(local,owner,out);if(e!=Error::ok)return e;
    char from[PathCapacity],to[PathCapacity];
    for(size_t i=0;i<count&&e==Error::ok;++i){
        const auto& m=steps[i];native(*m.path,from);
        switch(m.kind){
        case MutationKind::MakeDirectory:e=result(f_mkdir(from));break;
        case MutationKind::Remove:e=result(f_unlink(from));break;
        case MutationKind::Rename:native(*m.destination,to);e=result(f_rename(from,to));break;
        case MutationKind::Create:{
            FIL file{};
            e=result(f_open(&file,from,FA_WRITE|FA_CREATE_NEW));
            if(e==Error::ok){
                if(m.bytes){UINT n=0;e=result(f_write(&file,m.data,(UINT)m.bytes,&n));if(e==Error::ok&&n!=m.bytes)e=Error::noSpace;}
                const auto close=result(f_close(&file));if(e==Error::ok)e=close;
            }
            break;
        }
        default:e=Error::invalid;break;
        }
    }
    return endPrivate(local,out,e);
}
Error FatVolume::finishAppend(PreparedAppend& p,uint32_t owner,bool commit){
    if(!p.transaction.token||p.transaction.slot!=slot_||p.owner!=owner)return Error::invalid;
    MetadataGuard guard(slot_,0,MetadataMutation);if(!guard)return Error::busy;
    const int rc=block_tx_end(&p.transaction,commit);
    if(commit&&!rc){
        // The primary view may have cached sectors or free counts changed by
        // the explicit commit. Discard clean windows without re-mounting;
        // another independent transaction may still be preparing.
        fs_.winsect=fs_.fatsect=fs_.bitmapsect=(LBA_t)-1;fs_.free_clst=0xffffffffu;
        fs_.wflag=fs_.fat_dirty=fs_.bitmap_dirty=0;fs_.fsi_flag&=0x80;
    }else if(rc==BLOCK_TX_RECOVERY){fs_.fs_type=0;}
    return txError(rc);
}
}
