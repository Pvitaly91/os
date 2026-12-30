// Read-only fixture check, deliberately not linked to the filesystem under test.
// Single sector-zero exFAT volume. Both test directories fit in one cluster.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

using Bytes = std::vector<uint8_t>;
static void require(bool value) {
    if (!value) throw std::runtime_error("unexpected exFAT fixture");
}
static uint64_t le(const Bytes& b, size_t p, unsigned n) {
    uint64_t v = 0;
    for (unsigned i=0; i<n; ++i) v |= uint64_t(b.at(p+i)) << (i*8);
    return v;
}
struct Stream { uint64_t first, length; bool contiguous; };
class Fixture {
    std::ifstream img{"D.img",std::ios::binary};
    uint64_t fat, heap, count, clusterBytes;
    Bytes read(uint64_t off, size_t n) {
        Bytes b(n);
        require(bool(img.seekg(off).read(reinterpret_cast<char*>(b.data()), n)));
        return b;
    }
    Bytes cluster(uint64_t i) {
        require(i>=2 && i-2<count);
        return read(heap+(i-2)*clusterBytes, size_t(clusterBytes));
    }
public:
    uint64_t root;
    Fixture() {
        auto boot = read(0,512);
        require(!memcmp(&boot[3],"EXFAT   ",8) && le(boot,64,8)==0 &&
                boot[108]==9 && boot[109]==3 && le(boot,510,2)==0xaa55);
        fat = le(boot,80,4)*512;
        heap = le(boot,88,4)*512;
        count = le(boot,92,4);
        root = le(boot,96,4);
        clusterBytes = 512ull<<boot[109];
    }
    Stream find(uint64_t dir, const std::u16string& name, bool folder) {
        auto b = cluster(dir);
        for (size_t i=0; i+96<=b.size() && b[i]; i+=32) {
            if (b[i]!=0x85 || b[i+32]!=0xc0) continue;
            std::u16string actual;
            for (unsigned j=0; j<b[i+35]; ++j) {
                size_t p=i+64+32*(j/15);
                require(b.at(p)==0xc1);
                actual.push_back(char16_t(le(b,p+2+2*(j%15),2)));
            }
            if (actual!=name) continue;
            require(bool(b[i+4]&16)==folder && le(b,i+40,8)==le(b,i+56,8));
            return {le(b,i+52,4),le(b,i+56,8),bool(b[i+33]&2)};
        }
        throw std::runtime_error("entry missing");
    }
    void compare(Stream s, const std::string& bytes) {
        require(s.length==bytes.size());
        size_t pos=0;
        while (pos<bytes.size()) {
            auto chunk=cluster(s.first);
            size_t n=bytes.size()-pos;
            if (n>chunk.size()) n=chunk.size();
            require(!memcmp(chunk.data(),bytes.data()+pos,n));
            pos+=n;
            if (pos<bytes.size())
                s.first=s.contiguous ? s.first+1 : le(read(fat+s.first*4,4),0,4);
        }
        std::printf("raw exFAT stream: %zu bytes matched\n",pos);
    }
};
int main(int argc, char** argv) try {
    Fixture image;
    if (argc==2 && !std::strcmp(argv[1],"vm")) {
        auto dir=image.find(image.root,u"out",true);
        image.compare(image.find(dir.first,u"HELLO.TXT",false),
            "Hello from OS!\r\nThis file lives on C: (FAT32).\r\nTry F5 to copy it to D: (exFAT).\r\n");
        image.compare(image.find(dir.first,u"Привіт.txt",false),u8"Привіт, світе!\r\n");
    } else {
        auto dir=image.find(image.root,u"Копії",true);
        std::string bytes=u8"Звіт\r\n";
        for (size_t i=bytes.size(); i<49289; ++i) bytes+=char(i*37);
        image.compare(image.find(dir.first,u"Звіт.txt",false),bytes);
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
