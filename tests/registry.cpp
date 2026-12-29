#include "core/app_registry.hpp"
#include <cstdio>
#include <cstring>
using namespace os;
using namespace os::app::registry;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"registry line %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(){
    char next[user::AppRegistryCapacity]{},again[user::AppRegistryCapacity]{};Path p,q;
    CHECK(valid(Defaults)&&Path::parse("E:\\Portable\\viewer.app",p)==Error::ok&&validPath(p));
    CHECK(update(Defaults,p,true,next)&&contains(next,p)&&valid(next));
    CHECK(Path::parse("e:\\PORTABLE\\VIEWER.APP",q)==Error::ok&&update(next,q,true,again)&&!strcmp(next,again));
    CHECK(update(next,p,false,again)&&!strcmp(again,Defaults));
    CHECK(!valid("Version=1\nC:\\OS\\System\\display.app\n")&&!valid("Version=1\nD:\\Apps\\a.app\nD:\\Apps\\A.APP\n")&&!valid("Version=1\nD:\\RECYCLE\\a.app\n"));
    unsigned n=0;CHECK(extensions("bmp;.png;JPG",[&](const char*){++n;return true;})&&n==3);
    CHECK(!extensions("txt;app",[](const char*){return true;})&&!extensions("txt;",[](const char*){return true;}));
    uint8_t image[4096]{};auto word=[&](unsigned i,uint32_t v){for(unsigned j=0;j<4;++j)image[i+j]=uint8_t(v>>(j*8));};
    word(0,0x314d534f);word(24,uint32_t(module::Id::External));word(28,uint32_t(module::Role::Program));word(module::MetadataOffset,module::MetadataMagic);word(module::MetadataOffset+4,2);word(module::MetadataOffset+8,11);
    const char payload[]="Viewer\0" "2.5\0" "Example\0" "bmp;png\0";memcpy(image+module::MetadataOffset+16,payload,sizeof payload);
    module::PortableMetadata m{};CHECK(module::portableMetadata(image,sizeof image,m)&&!strcmp(m.version,"2.5")&&!strcmp(m.author,"Example")&&!strcmp(m.extensions,"bmp;png")&&m.art==11);
    word(module::MetadataOffset+4,1);CHECK(module::portableMetadata(image,sizeof image,m)&&!strcmp(m.name,"Viewer")&&!m.author[0]);
    std::puts("PASS registry paths, duplicate protection, metadata compatibility, extension validation");
}
