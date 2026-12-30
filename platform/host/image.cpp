#include "host/image.hpp"
#include <filesystem>
#include <limits>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace host {
static bool seek(std::FILE* f, uint64_t offset) {
    if (offset > INT64_MAX) return false;
#ifdef _WIN32
    return _fseeki64(f, static_cast<int64_t>(offset), SEEK_SET) == 0;
#else
    static_assert(sizeof(off_t) >= 8);
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

bool Image::open(Disk disk, bool create, bool readOnly) {
    unsigned i = static_cast<unsigned>(disk);
    if (i >= sizeof(names)/sizeof(names[0])) return false;
    return openFile(names[i],sizes[i],create,readOnly);
}
bool Image::openFile(const std::filesystem::path& name,uint64_t bytes,bool create,bool readOnly) {
    if(file_ || (create&&readOnly) || !bytes || bytes%BLOCK_SIZE || bytes>INT64_MAX)return false;
    if (!create && (!std::filesystem::is_regular_file(std::filesystem::symlink_status(name)) ||
                    std::filesystem::file_size(name) != bytes)) return false;
#ifdef _WIN32
    file_ = _wfopen(name.c_str(),create ? L"wb+x" : readOnly ? L"rb" : L"rb+");
#else
    file_ = std::fopen(name, create ? "wb+x" : readOnly ? "rb" : "rb+");
#endif
    if (!file_) return false;
    readOnly_ = readOnly;
    device.sectors = bytes / BLOCK_SIZE;
    if (create && (!seek(file_, bytes-1) || std::fputc(0, file_) == EOF || sync(this))) {
        close();
        return false;
    }
    return true;
}
bool Image::close() {
    bool ok = !file_ || !std::fclose(file_);
    file_ = nullptr;
    device.sectors = 0;
    return ok;
}
int Image::init(BlockDevice* d) { return static_cast<Image*>(d->context)->file_ ? 0 : -1; }
unsigned Image::status(void* p) {
    auto& self = *static_cast<Image*>(p);
    return !self.file_ ? BLOCK_OFFLINE : self.readOnly_ ? BLOCK_READ_ONLY : 0;
}
int Image::read(void* p, Sector first, uint32_t count, uint8_t* buf) {
    auto* f = static_cast<Image*>(p)->file_;
    return !seek(f, first * BLOCK_SIZE) || std::fread(buf, BLOCK_SIZE, count, f) != count;
}
int Image::write(void* p, Sector first, uint32_t count, const uint8_t* buf) {
    auto* f = static_cast<Image*>(p)->file_;
    return !seek(f, first * BLOCK_SIZE) || std::fwrite(buf, BLOCK_SIZE, count, f) != count;
}
int Image::sync(void* p) {
    auto& self = *static_cast<Image*>(p);
    if (self.readOnly_) return 0;
    if (std::fflush(self.file_)) return -1;
#ifdef _WIN32
    return _commit(_fileno(self.file_));
#else
    return fsync(fileno(self.file_));
#endif
}
}
