#pragma once
#include "core/memory.hpp"
#include <vector>
// Host-only caller-supplied metadata; boot reserves actual E820 RAM.
struct TestPagePool : os::memory::PagePool {
    std::vector<uint64_t> storage;
    bool init(const os::memory::Range* ranges,uint32_t count,uint32_t first,uint64_t limit=uint64_t(1)<<32){
        if(!prepare(ranges,count,first,limit))return false;
        storage.resize((metadataBytes()+7)/8);
        return attach(storage.data(),uint32_t(storage.size()*8));
    }
};
