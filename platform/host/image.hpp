#pragma once
#include "storage/block.h"
#include <cstdio>
#include <filesystem>

namespace host {
enum class Disk { fat32, exfat, fat12, fat16 };
constexpr uint64_t MiB = 1024 * 1024;
constexpr const char* names[] = {"C.img", "D.img", "fat12.img", "fat16.img"};
constexpr uint64_t sizes[] = {128*MiB, 256*MiB, MiB, 16*MiB};

class Image {
    std::FILE* file_ = nullptr;
    bool readOnly_ = false;
    static int init(BlockDevice* dev);
    static unsigned status(void*);
    static int read(void*, Sector, uint32_t, uint8_t*);
    static int write(void*, Sector, uint32_t, const uint8_t*);
    static int sync(void*);
public:
    BlockDevice device{this, BLOCK_SIZE, 0, init, status, read, write, sync};
    Image() = default;
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    ~Image() { close(); }
    bool open(Disk disk, bool create, bool readOnly = false);
    bool openFile(const std::filesystem::path&, uint64_t bytes, bool create, bool readOnly = false);
    bool close();
};
}
