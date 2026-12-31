#pragma once
#include <stdint.h>
#include <stddef.h>
#include "storage/block.h"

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
    // Native FAT packed date/time (date in high word); zero means absent.
    uint32_t created,modified,accessed;
    bool accessTime;
};
struct Space {
    const char* type;
    FileSize capacity, free;
};

// Return false to stop listing. Entry storage is borrowed until return.
// A visitor runs under the volume transaction. Do not re-enter the FS.
using Visitor = bool (*)(void*, const Entry&);

// Private per-open driver descriptor, never shared with another file operation.
// Metadata operations remain under the volume transaction.
struct FileHandle { alignas(8) unsigned char opaque[1024]{}; };
// Kernel-owned prepared append; no open FIL or FATFS pointer survives prepare.
// Owner is the trusted task ID (zero for supervisor/host callers).
struct PreparedAppend { BlockTransaction transaction{};uint32_t owner{}; };
// Kernel-only mutation plan. Paths and data are borrowed during preparation;
// the retained token contains no pointers into a task or FatFs context.
enum class MutationKind { MakeDirectory, Remove, Rename, Create };
enum class MutationIntent { Ordinary, Trash, Restore, Purge };
struct Mutation {
    MutationKind kind;
    const Path* path;
    const Path* destination=nullptr;
    const void* data=nullptr;
    size_t bytes=0;
};
struct PreparedMutation {
    PreparedAppend bank{};
    char drive{};
    uint32_t mount{};
};
// The caller owns the driver and the lifetime of each handle.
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
    virtual Error openRead(FileHandle&,const Path&, FileSize offset) = 0;
    virtual Error read(FileHandle&,void*, size_t length, size_t& done) = 0;
    virtual Error closeRead(FileHandle&) = 0;
    virtual Error createNew(FileHandle&,const Path&) = 0;
    // Open an existing regular file for append only if its length matches.
    virtual Error openAppend(FileHandle&,const Path&,FileSize) { return Error::denied; }
    virtual Error write(FileHandle&,const void*, size_t length) = 0;
    virtual Error writeBuffered(FileHandle& h,const void* data,size_t n){return write(h,data,n);}
    virtual Error closeWrite(FileHandle&) = 0;
    virtual Error prepareAppend(const Path&,FileSize,const void*,size_t,uint32_t,PreparedAppend&) {return Error::denied;}
    virtual Error prepareMutations(const Mutation*,size_t,uint32_t,PreparedAppend&) {return Error::denied;}
    virtual Error finishAppend(PreparedAppend&,uint32_t,bool) {return Error::denied;}
    virtual bool privateAppendSupported() const {return false;}
    virtual bool privateAppendPending() const {return false;}
    virtual void cacheWarm(bool) {}
    virtual bool snapshot(const Path&,FileSize,size_t,BlockSnapshot&) { return false; }
protected:
    ~Volume() = default;
};

enum class Replace { no, yes };
// Optional supervisor serialization. Host tests remain synchronous. A guard
// covers the entire public operation, including journal recovery and nested
// version checks, not just individual disk requests.
constexpr uint32_t AllStorage=0xffffffffu;
constexpr uint32_t storageDrive(char d){return d>='A'&&d<='Z'?1u<<(d-'A'):d>='a'&&d<='z'?1u<<(d-'a'):AllStorage;}
using StorageEnter=bool (*)(uint32_t);
using StorageLeave=void (*)(uint32_t);
void storageHooks(StorageEnter,StorageLeave);
// Content version (not a FAT timestamp). Identical bytes are the same version.
struct FileVersion {
    FileSize size;
    uint8_t digest[32];
};
static_assert(sizeof(FileVersion)==40,"file version wire layout");
// Private state of a phased file operation. The trusted Ring 3 service owns
// it; each call reopens and closes the files under the storage lock.
enum class TransferPhase : uint32_t { Begin=1, Step, Commit, Abort, RemoveEmptyDir };
struct TransferState {
    FileVersion previous;
    FileSize total,done;
    uint32_t hadOld,committed;
    char temporary[13]; uint8_t padding[3];
    uint32_t sourceMount,destinationMount;
};
static_assert(sizeof(TransferState)==88,"transfer wire layout");
constexpr FileSize TransferQuantum=64*1024;
// Private FatFs context and WAL claim processing need bounded workspace on
// the FileOps supervisor stack. The explicit sub-quantum is independent of
// the total file size and the legacy transfer quantum.
constexpr size_t TransferPrivateQuantum=8*1024;
// Supervisor-only durable staged replacement. The caller retains the immutable
// source buffer and this token until commit or abort. No Ring 3 ABI change.
struct SaveTransaction {
    Path target,temporary,backup,marker;
    FileVersion next{};
    FileSize done{};
    uint32_t mount{};
    uint32_t owner{};
    Error primary{Error::ok};
    bool active{};
    PreparedAppend prepared{};
    size_t preparedBytes{};
};
class Files {
    Volume* volumes_[26]{};
    uint32_t pendingSaves_[26]{},nextJournal_[26]{};
    bool recovery_[26]{}; // distinct storage domains must not share a read-modify-write word
    uint32_t removableMask_{};
    uint32_t mountGeneration_[26]{};
    Volume* get(char letter) const;
    Error stagedSave(const Path&,const void*,size_t,bool,Error*,bool independent=false);
    Error writable(Volume&,const Path&,bool privateOnly=false);
    Error endSave(SaveTransaction&,Error,bool);
    Error applyMutation(Volume&,const Mutation&);
public:
    // One bit per mounted logical drive A: through Z:. No filesystem I/O.
    uint32_t mountedMask() const;
    uint32_t removableMask() const { return removableMask_; }
    Error mount(char letter, Volume& driver,bool removable=false);
    Error unmount(char letter);
    Error detach(char letter); // surprise removal: unregister without I/O
    Error sync(char letter);
    Error space(char letter, Space&);
    Error stat(const Path&, Entry&);
    // Compare actual directory entries, including case variants and FAT aliases.
    Error sameFile(const Path&, const Path&, bool&);
    Error list(const Path&, Visitor, void*);
    Error mkdir(const Path&);
    Error remove(const Path&);
    Error rename(const Path&, const Path&);
    Error mutate(const Path&,const Path*,bool directory,FileSize expectedSize,MutationIntent=MutationIntent::Ordinary);
    // Private split-phase path for the syscall scheduler. Unsupported media
    // returns supported=false; failed preparation retains no bank.
    Error prepareMutation(const Mutation&,uint32_t,PreparedMutation&,bool& supported);
    Error finishMutation(PreparedMutation&,uint32_t,bool commit);
    Error create(const Path&, const void*, size_t);
    // Save an existing regular file using the same staged replacement as copy.
    Error save(const Path&, const void*, size_t, Error* primary = nullptr);
    Error beginSave(const Path&,const void*,size_t,SaveTransaction&,const FileVersion* expected=nullptr);
    Error stepSave(SaveTransaction&,const void*,size_t);
    // Each phase owns its own storage reservation. A busy preparation has
    // not advanced done; retry with the identical input after yielding.
    Error prepareSaveStep(SaveTransaction&,const void*,size_t);
    Error finishSaveStep(SaveTransaction&);
    Error commitSave(SaveTransaction&);
    Error abortSave(SaveTransaction&);
    Error version(const Path&, FileVersion&);
    // Read the complete document AND its version in the same filesystem operation.
    Error readVersion(const Path&,void*,size_t,size_t&,FileVersion&);
    // nullptr means exclusive new document. Comparison and publication are serialized.
    Error saveVersion(const Path&,const void*,size_t,const FileVersion*,FileVersion&,Error* primary=nullptr);
    bool recoveryPending(char letter) const;
    Error read(const Path&, void*, size_t, size_t& done, FileSize offset = 0,bool warm=false);
    bool cachedRead(const Path&,FileSize,size_t,BlockSnapshot&);
    // On recovery failure, also report the original operation's error.
    Error copy(const Path&, const Path&, Replace replace = Replace::no, Error* primary = nullptr);
    Error fileTransfer(const Path&,const Path&,TransferPhase,bool move,bool replace,TransferState&);
};
}

