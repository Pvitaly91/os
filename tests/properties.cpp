#include "core/file_properties.hpp"
#include <cstdio>
#include <cstdlib>

using namespace os;
#define CHECK(v) do{if(!(v)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#v);return 1;}}while(0)
int main(){
    char time[32];const uint32_t d=(46u<<9)|(12u<<5)|28u,t=(13u<<11)|(45u<<5)|15u;
    properties::date((d<<16)|t,true,time);CHECK(!strcmp(time,"2026-12-28 13:45:30"));
    properties::date(d<<16,false,time);CHECK(!strcmp(time,"2026-12-28"));
    properties::date(0,true,time);CHECK(!strcmp(time,"Not recorded"));
    char size[64];properties::size(3*1048576+524288,size);CHECK(!strcmp(size,"3670016 bytes  (3.50 MiB)"));
    Path p,q;CHECK(Path::parse("D:\\Photos\\Test.bmp",p)==Error::ok);char bytes[properties::LinkCapacity];
    auto count=properties::linkBytes(p,bytes);CHECK(count && properties::linkTarget(bytes,count,q) && !strcmp(p.text(),q.text()));
    CHECK(!properties::linkTarget(bytes,count-1,q));
    const char bad[]="OSLINK1\nC:\\Test.txt\nD:\\Other.txt\n";CHECK(!properties::linkTarget(bad,sizeof bad-1,q));
    uint8_t head[44]{};auto word=[&](unsigned i,uint32_t v){for(unsigned j=0;j<4;++j)head[i+j]=uint8_t(v>>(8*j));};
    word(0,0x314d534f);word(4,16384);word(8,0x1001000);word(16,module::Abi);word(20,0x14c);word(24,uint32_t(module::Id::External));word(28,2);word(32,0x1000000);word(36,12288);word(40,5);
    properties::ModuleHeader m{};CHECK(properties::moduleHeader(head,sizeof head,16384,m)&&m.role==2&&m.fixups==5);
    CHECK(!properties::moduleHeader(head,sizeof head,8192,m));word(36,4096);CHECK(!properties::moduleHeader(head,sizeof head,16384,m));
    return 0;
}
