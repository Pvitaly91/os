#include "user/photo_decode.hpp"
#include "x86/modules.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>
#include <iterator>
using namespace os::photo;
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"photo check failed %d: %s\n",__LINE__,#x);return 1;}}while(0)
static unsigned live=0;
static void* alloc(uint32_t n){auto p=std::malloc(n);if(p)++live;return p;}
static int freeBlock(void* p){if(p){--live;std::free(p);}return 1;}
static const Heap heap{alloc,freeBlock};
int main(int argc,char** argv){
    CHECK(argc==4);Image images[3]{};
    for(unsigned i=0;i<3;++i){
        std::ifstream f(argv[i+1],std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)),{});
        CHECK(bytes.size()>100 && decode(bytes.data(),unsigned(bytes.size()),heap,images[i]));
        CHECK(images[i].width==480 && images[i].height==360);
        unsigned changed=0;for(unsigned j=1;j<480*360;++j)if(images[i].pixels[j]!=images[i].pixels[j-1])++changed;
        CHECK(changed>5000);
        for(unsigned size: {1u,16u,unsigned(bytes.size()/2),unsigned(bytes.size()-2)}){
            Image bad{};CHECK(!decode(bytes.data(),size,heap,bad));CHECK(!bad.pixels);
        }
        if(i==0){auto bad=bytes;bad[18]=0;bad[19]=0;bad[20]=0xff;bad[21]=0x7f;Image im{};CHECK(!decode(bad.data(),unsigned(bad.size()),heap,im));}
    }
    CHECK(!memcmp(images[0].pixels,images[1].pixels,480*360*4));
    for(auto& im:images)discard(heap,im);
    CHECK(live==0);
    CHECK(!os::module::find(os::module::Id::External));
    CHECK(os::module::external.role==os::module::Role::Program && os::module::userProgram(os::module::Id::External));
    std::puts("PASS BMP, PNG and JPEG, dimensions, BMP/PNG exact match, truncation and memory cleanup");
}
