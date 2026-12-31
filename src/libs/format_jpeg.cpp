#include "libs/format_image.hpp"

namespace os::format::jpeg {
Status identify(const Source* src,const uint8_t* p,uint32_t n,Info* info){
    if(n<2 || p[0]!=255 || p[1]!=216)return Status::Unknown;
    // Large APPn/COM segments can put SOF outside the analysis window.
    // In that case only DecodeImage may continue, using the original
    // bounded JPEG decoder. Preview never assumes unknown dimensions.
    const auto deferred=src->bytes>MaxFile?Status::Limit:
        (n<src->bytes?Status::Ok:Status::Corrupt);
    uint32_t pos=2;
    while(pos<n){
        if(p[pos++]!=255)return Status::Corrupt;
        while(pos<n && p[pos]==255)++pos;
        if(n-pos<3)return deferred;
        const auto marker=p[pos++];
        if(!marker || marker==0xd9 || marker==0xda)return Status::Corrupt;
        const auto length=photo::be16(p+pos);
        if(length<2 || length>src->bytes-pos)return Status::Corrupt;
        if(marker>=0xc0 && marker<=0xcf && marker!=0xc4){
            if(length<8)return Status::Corrupt;
            if(n-pos<8)return deferred;
            info->height=photo::be16(p+pos+3);
            info->width=photo::be16(p+pos+5);
            const auto rc=raster::dimensions(info);
            if(rc!=Status::Ok)return rc;
            const auto count=p[pos+7];
            if(marker!=0xc0 || p[pos+2]!=8 || (count!=1 && count!=3))return Status::Unsupported;
            if(length!=8u+3u*count)return Status::Corrupt;
            if(length>n-pos)return deferred;
            unsigned maxH=0,maxV=0,blocks=0;
            for(unsigned i=0;i<count;++i){
                const auto* comp=p+pos+8+i*3;
                const unsigned h=comp[1]>>4,v=comp[1]&15;
                if(!h || h>4 || !v || v>4 || comp[2]>3)return Status::Corrupt;
                if(comp[0]!=i+1)return Status::Unsupported;
                if(h>maxH)maxH=h;
                if(v>maxV)maxV=v;
                blocks+=h*v;
            }
            if(blocks>10 || (count==1 && blocks!=1))return Status::Unsupported;
            for(unsigned i=0;i<count;++i){
                const uint8_t pair=p[pos+9+i*3];
                if(maxH%(pair>>4) || maxV%(pair&15))return Status::Unsupported;
            }
            return Status::Ok;
        }
        pos+=length;
    }
    return deferred;
}
}
extern "C" int format_jpeg_main(os::format::Handler* h){
    using namespace os::format;
    using Codec=raster::Codec<os::photo::jpeg<raster::Budget>>;
    if(!h || h->abi!=Abi || h->size!=sizeof(*h))return 0;
    *h={Abi,sizeof(Handler),Jpeg,Kind::Image,raster::Features,"JPEG","",jpeg::identify,
        nullptr,nullptr,Codec::preview,Codec::full};
    raster::advertise(h,JpegExtensions);
    return 1;
}
