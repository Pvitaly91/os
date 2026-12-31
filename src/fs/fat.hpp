#pragma once
#include "fs/files.hpp"
#include "ff.h"
#if defined(_WIN32)
// Do not propagate the Windows-only FatFs math macros into C++ headers.
#undef isnan
#undef isinf
#endif

namespace os {
// Only platform initialization needs this concrete adapter.
class FatVolume final : public Volume {
    FATFS fs_{};
    BYTE slot_;
    bool metadataWriter_=false,writerFailed_=false;
    FileHandle* writer_=nullptr;
    bool needsMutationGuard() const;
    void native(const Path&, char* dest) const;
    Error beginMetadata(int& scope);
    Error finishMetadata(int scope,FRESULT rc);
    Error writeImpl(FileHandle&,const void*,size_t);
    Error closeWriteImpl(FileHandle&);
    Error beginPrivate(FATFS&,uint32_t,PreparedAppend&);
    Error endPrivate(FATFS&,PreparedAppend&,Error);
public:
    explicit FatVolume(BYTE slot) : slot_(slot) {}
    Error mount() override;
    Error unmount() override;
    Error sync() override;
    Error space(Space&) override;
    Error stat(const Path&, Entry&) override;
    Error list(const Path&, Visitor, void*) override;
    Error mkdir(const Path&) override;
    Error remove(const Path&) override;
    Error rename(const Path&, const Path&) override;
    Error sameFile(const Path&, const Path&, bool&) override;
    Error openRead(FileHandle&,const Path&, FileSize) override;
    Error read(FileHandle&,void*, size_t, size_t&) override;
    Error closeRead(FileHandle&) override;
    Error createNew(FileHandle&,const Path&) override;
    Error openAppend(FileHandle&,const Path&,FileSize) override;
    Error write(FileHandle&,const void*, size_t) override;
    Error writeBuffered(FileHandle&,const void*,size_t) override;
    Error closeWrite(FileHandle&) override;
    Error prepareAppend(const Path&,FileSize,const void*,size_t,uint32_t,PreparedAppend&) override;
    Error prepareMutations(const Mutation*,size_t,uint32_t,PreparedAppend&) override;
    Error finishAppend(PreparedAppend&,uint32_t,bool) override;
    bool privateAppendSupported() const override {return block_tx_available(slot_)!=0;}
    bool privateAppendPending() const override {return block_tx_preparing(slot_)!=0;}
    void cacheWarm(bool enable) override {block_cache_warm(slot_,enable);}
    bool snapshot(const Path&,FileSize,size_t,BlockSnapshot&) override;
};
}
