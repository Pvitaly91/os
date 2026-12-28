#pragma once
#include <stdint.h>
#include <stddef.h>

namespace os {
using FileSize = uint64_t;
constexpr size_t PathCapacity = 1536, NameCapacity = 766, CopyBuffer = 16384;
static_assert(sizeof(FileSize) == 8 && sizeof(size_t) >= 4, "unsupported ABI");

enum class Error {
    ok, invalid, tooLong, aboveRoot, missingDrive, noFilesystem, notFound,
    exists, readOnly, denied, noSpace, io, busy, crossDevice, recovery, internal, conflict, outOfMemory
};
const char* message(Error e);

class Path {
    char value_[PathCapacity]{};
    Error append(const char* relative);
public:
    static Error parse(const char* absolute, Path& out);
    Error child(const char* relative, Path& out) const;
    const char* text() const { return value_; }
    const char* name() const;
    char drive() const { return value_[0]; }
    bool root() const { return drive() && !value_[3]; }
};

struct Entry {
    char name[NameCapacity];
    FileSize size;
    bool directory, readOnly, hidden, system, archive;
};
struct Space {
    const char* type;
    FileSize capacity, free;
};

// Return false to stop listing. Entry storage is borrowed until return.
// FatFs has one shared LFN buffer. Do not call back into the FS from a visitor.
using Visitor = bool (*)(void*, const Entry&);

// Each mounted driver supports one reader and one exclusive new writer.
// The caller owns the drivers. All operations are serialized.
class Volume {
public:
    virtual Error mount() = 0;
    virtual Error unmount() = 0;
    virtual Error sync() = 0;
    virtual Error space(Space&) = 0;
    virtual Error stat(const Path&, Entry&) = 0;
    virtual Error list(const Path&, Visitor, void*) = 0;
    virtual Error mkdir(const Path&) = 0;
    virtual Error remove(const Path&) = 0;
    virtual Error rename(const Path&, const Path&) = 0;
    virtual Error sameFile(const Path&, const Path&, bool&) = 0;
    virtual Error openRead(const Path&, FileSize offset) = 0;
    virtual Error read(void*, size_t length, size_t& done) = 0;
    virtual Error closeRead() = 0;
    virtual Error createNew(const Path&) = 0;
    virtual Error write(const void*, size_t length) = 0;
    virtual Error closeWrite() = 0;
protected:
    ~Volume() = default;
};

enum class Replace { no, yes };
// Optional supervisor serialization. Host tests remain synchronous. A guard
// covers the entire public operation, including journal recovery and nested
// version checks, not just individual disk requests.
using StorageEnter=bool (*)();
using StorageLeave=void (*)();
void storageHooks(StorageEnter,StorageLeave);
// Content version (not a FAT timestamp). Identical bytes are the same version.
struct FileVersion {
    FileSize size;
    uint8_t digest[32];
};
static_assert(sizeof(FileVersion)==40,"file version wire layout");
class Files {
    Volume* volumes_[26]{};
    uint32_t recoveryMask_{};
    Volume* get(char letter) const;
    Error stagedSave(const Path&,const void*,size_t,bool,Error*);
public:
    // One bit per mounted logical drive A: through Z:. No filesystem I/O.
    uint32_t mountedMask() const;
    Error mount(char letter, Volume& driver);
    Error unmount(char letter);
    Error sync(char letter);
    Error space(char letter, Space&);
    Error stat(const Path&, Entry&);
    // Compare actual directory entries, including case variants and FAT aliases.
    Error sameFile(const Path&, const Path&, bool&);
    Error list(const Path&, Visitor, void*);
    Error mkdir(const Path&);
    Error remove(const Path&);
    Error rename(const Path&, const Path&);
    Error create(const Path&, const void*, size_t);
    // Save an existing regular file using the same staged replacement as copy.
    Error save(const Path&, const void*, size_t, Error* primary = nullptr);
    Error version(const Path&, FileVersion&);
    // Read the complete document AND its version in the same filesystem operation.
    Error readVersion(const Path&,void*,size_t,size_t&,FileVersion&);
    // nullptr means exclusive new document. Comparison and publication are serialized.
    Error saveVersion(const Path&,const void*,size_t,const FileVersion*,FileVersion&,Error* primary=nullptr);
    bool recoveryPending(char letter) const;
    Error read(const Path&, void*, size_t, size_t& done, FileSize offset = 0);
    // On recovery failure, also report the original operation's error.
    Error copy(const Path&, const Path&, Replace replace = Replace::no, Error* primary = nullptr);
};
}

