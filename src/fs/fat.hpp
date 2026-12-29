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
    FIL in_{}, out_{};
    BYTE slot_;
    void native(const Path&, char* dest) const;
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
    Error openRead(const Path&, FileSize) override;
    Error read(void*, size_t, size_t&) override;
    Error closeRead() override;
    Error createNew(const Path&) override;
    Error openAppend(const Path&,FileSize) override;
    Error write(const void*, size_t) override;
    Error closeWrite() override;
};
}
