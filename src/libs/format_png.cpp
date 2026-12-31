#include "libs/format_image.hpp"

namespace os::format::png {
Status identify(const Source*,const uint8_t* p,uint32_t n,Info* info){
    if(n<8 || memcmp(p,"\x89PNG\r\n\x1a\n",8))return Status::Unknown;
    if(n<33 || photo::be32(p+8)!=13 || memcmp(p+12,"IHDR",4) ||
       photo::crc(p+12,17)!=photo::be32(p+29))return Status::Corrupt;
    info->width=photo::be32(p+16);
    info->height=photo::be32(p+20);
    const auto rc=raster::dimensions(info);
    if(rc!=Status::Ok)return rc;
    if(p[25]!=0 && p[25]!=2 && p[25]!=3 && p[25]!=4 && p[25]!=6)return Status::Corrupt;
    if(p[24]!=8 || p[26] || p[27] || p[28])return Status::Unsupported;
    for(uint32_t pos=33;pos+8<=n;){
        const uint32_t length=photo::be32(p+pos);
        if(pos+12>info->fileBytes || length>info->fileBytes-pos-12)return Status::Corrupt;
        const auto* name=p+pos+4;
        if(!memcmp(name,"IDAT",4))break;
        if(!memcmp(name,"tRNS",4) && p[25]!=3)return Status::Unsupported;
        if(length>n-pos-8)break;
        pos+=12+length;
    }
    return Status::Ok;
}
}
extern "C" int format_png_main(os::format::Handler* h){
    using namespace os::format;
    using Codec=raster::Codec<os::photo::png<raster::Budget>>;
    if(!h || h->abi!=Abi || h->size!=sizeof(*h))return 0;
    *h={Abi,sizeof(Handler),Png,Kind::Image,raster::Features,"PNG","",png::identify,
        nullptr,nullptr,Codec::preview,Codec::full};
    raster::advertise(h,PngExtensions);
    return 1;
}
