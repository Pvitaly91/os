#include "fs/fat.hpp"
#include "diskio.h"
#include "storage/trace.h"
#include <string.h>

namespace os {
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
    char id[] = { char('C' + slot_), ':', 0 };
    Error e = result(f_mount(&fs_, id, 1));
    if (e != Error::ok) f_mount(nullptr, id, 0);
    return e;
}
Error FatVolume::unmount() {
    char id[] = { char('C' + slot_), ':', 0 };
    return result(f_mount(nullptr, id, 0));
}
Error FatVolume::sync() {
    return disk_ioctl(slot_, CTRL_SYNC, nullptr) == RES_OK ? Error::ok : Error::io;
}
Error FatVolume::space(Space& out) {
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
    if (p.root()) { info = {}; info.directory = true; return Error::ok; }
    char path[PathCapacity];
    native(p, path);
    FILINFO fi{};
    Error e = result(f_stat(path, &fi));
    if (e == Error::ok) describe(fi, info);
    return e;
}
Error FatVolume::list(const Path& p, Visitor fn, void* ctx) {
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
    char path[PathCapacity];
    native(p, path);
    FRESULT r=f_mkdir(path);
    trace_io("f_mkdir",slot_,r,0,0);
    return result(r);
}
Error FatVolume::remove(const Path& p) {
    char path[PathCapacity];
    native(p, path);
    FRESULT r=f_unlink(path);
    trace_io("f_unlink",slot_,r,0,0);
    return result(r);
}
Error FatVolume::rename(const Path& a, const Path& b) {
    char from[PathCapacity], to[PathCapacity];
    native(a, from);
    native(b, to);
    FRESULT r=f_rename(from,to);
    trace_io("f_rename",slot_,r,0,0);
    return result(r);
}
Error FatVolume::sameFile(const Path& a, const Path& b, bool& same) {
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
Error FatVolume::openRead(const Path& p, FileSize offset) {
    char path[PathCapacity];
    native(p, path);
    Error e = result(f_open(&in_, path, FA_READ));
    if (e != Error::ok) return e;
    if (offset > f_size(&in_)) e = Error::invalid;
    else if (offset) e = result(f_lseek(&in_, offset));
    if (e != Error::ok) closeRead();
    return e;
}
Error FatVolume::read(void* buf, size_t len, size_t& done) {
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
Error FatVolume::closeRead() {
    FRESULT r=f_close(&in_);
    trace_io("close_read",slot_,r,in_.obj.fs!=nullptr,0);
    return result(r);
}
Error FatVolume::createNew(const Path& p) {
    char path[PathCapacity];
    native(p, path);
    FRESULT r=f_open(&out_,path,FA_CREATE_NEW | FA_WRITE);
    trace_io("create",slot_,r,0,0);
    return result(r);
}
Error FatVolume::openAppend(const Path& p,FileSize expected) {
    char path[PathCapacity];native(p,path);
    auto e=result(f_open(&out_,path,FA_WRITE|FA_OPEN_EXISTING));
    if(e!=Error::ok)return e;
    if(f_size(&out_)!=expected)e=Error::conflict;
    else e=result(f_lseek(&out_,expected));
    if(e!=Error::ok)closeWrite();
    return e;
}
Error FatVolume::write(const void* buf, size_t len) {
    const BYTE* data = static_cast<const BYTE*>(buf);
    while (len) {
        UINT part = len > CopyBuffer ? (UINT)CopyBuffer : (UINT)len;
        UINT n;
        FRESULT r=f_write(&out_,data,part,&n);
        trace_io("f_write",slot_,r,part,n);
        Error e = result(r);
        if (e != Error::ok) return e;
        if (n != part) return Error::noSpace;
        data += n;
        len -= n;
    }
    return Error::ok;
}
Error FatVolume::closeWrite() {
    FRESULT r=f_close(&out_);
    // R0.16 f_close calls f_sync first, retaining the object on failure.
    // With no locks, discard the failed writer before unlink. Do not
    // resubmit data or let the stale FIL survive into another copy.
    static_assert(FF_FS_LOCK==0);
    if (r==FR_DISK_ERR || r==FR_OK) trace_io("sync_in_close",slot_,r,0,0);
    trace_io("close_write",slot_,r,out_.obj.fs!=nullptr,0);
    if (r!=FR_OK) out_={};
    return result(r);
}
}
