#include "libs/format_image.hpp"

namespace os::format::bmp {
Status identify(const Source* source,const uint8_t* p,uint32_t n,Info* info){
    if(n<2 || p[0]!='B' || p[1]!='M')return Status::Unknown;
    // Avoid treating an ordinary line starting in "BM" as a bitmap.
    if(n<14 || photo::le32(p+6)!=0){
        bool text=true;
        for(uint32_t i=2;i<n;++i)if(p[i]<9 || (p[i]>13 && p[i]<32)){text=false;break;}
        if(text)return Status::Unknown;
    }
    if(n<18)return Status::Corrupt;
    const uint32_t off=photo::le32(p+10),dib=photo::le32(p+14);
    if(dib<40)return Status::Unsupported;
    if(n<54 || off>source->bytes || off<14 || dib>off-14)return Status::Corrupt;
    info->width=photo::le32(p+18);
    const uint32_t rh=photo::le32(p+22);
    info->height=(rh&0x80000000u)?0u-rh:rh;
    auto rc=raster::dimensions(info);
    if(rc!=Status::Ok)return rc;
    if(photo::le16(p+26)!=1)return Status::Corrupt;
    const auto bits=photo::le16(p+28);
    if((bits!=24 && bits!=32) || photo::le32(p+30))return Status::Unsupported;
    const uint32_t row=(info->width*(bits/8)+3)&~3u;
    return info->height*row>source->bytes-off?Status::Corrupt:Status::Ok;
}
}
extern "C" int format_bmp_main(os::format::Handler* h){
    using namespace os::format;
    using Codec=raster::Codec<os::photo::bmp<raster::Budget>>;
    if(!h || h->abi!=Abi || h->size!=sizeof(*h))return 0;
    *h={Abi,sizeof(Handler),Bmp,Kind::Image,raster::Features,"BMP","",bmp::identify,
        nullptr,nullptr,Codec::preview,Codec::full};
    raster::advertise(h,BmpExtensions);
    return 1;
}
