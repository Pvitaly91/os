#pragma once
#include "core/format_api.hpp"
#include "core/format_images.hpp"
#include "user/photo_decode.hpp"

namespace os::format::raster {
static_assert(MaxFile==photo::MaxFile);
template<size_t N> inline void advertise(Handler* h,const char (&list)[N]){
    static_assert(N<=sizeof(h->extensions));
    memcpy(h->extensions,list,N);
}
constexpr uint32_t Features=Metadata|DecodePreview|DecodeImage;
inline Status dimensions(Info* info){
    if(!info->width || !info->height)return Status::Corrupt;
    if(!photo::dimensions(info->width,info->height) || info->fileBytes>MaxFile)return Status::Limit;
    return Status::Ok;
}
// One ledger per call, including compressed input, deflate stream, filtered
// rows and original pixels. No global heap, caller identity or current image.
struct Budget {
    const Heap& heap;
    uint32_t limit;
    struct Allocation {void* data;uint32_t bytes;};
    mutable Allocation blocks[4]{};
    mutable uint32_t used=0,peak=0;
    mutable Status failure=Status::Corrupt;
    void* allocate(uint32_t n)const{
        if(!n || n>limit-used){failure=Status::Limit;return nullptr;}
        for(auto& block:blocks)if(!block.data){
            void* p=heap.allocate(n);
            if(!p){failure=Status::NoMemory;return nullptr;}
            used+=n;
            if(used>peak)peak=used;
            block={p,n};
            return p;
        }
        failure=Status::Limit;
        return nullptr;
    }
    void release(void* data)const{
        for(auto& block:blocks)if(block.data==data){
            heap.release(data);
            used-=block.bytes;
            block={};
            return;
        }
    }
};
using Decode=bool(*)(const uint8_t*,unsigned,const Budget&,photo::Image&);
template<Decode decoder> struct Codec {
    static Status run(const Session* s,const Budget& b,photo::Image& result){
        if(!s->source.bytes || s->source.bytes>MaxFile)return Status::Limit;
        const uint32_t n=uint32_t(s->source.bytes);
        auto* input=static_cast<uint8_t*>(b.allocate(n));
        if(!input)return b.failure;
        auto rc=readRange(s->source,0,input,n);
        if(rc==Status::Ok && !decoder(input,n,b,result))rc=b.failure;
        b.release(input);
        if(rc==Status::Ok && s->info.width && (s->info.width!=result.width || s->info.height!=result.height))
            rc=Status::Stale;
        if(rc!=Status::Ok)photo::discard(b,result);
        return rc;
    }
    static Status full(const Session* s,const Heap* heap,Image* out){
        const Budget b{*heap,0xffffffffu};
        photo::Image original{};
        const auto rc=run(s,b,original);
        if(rc==Status::Ok)*out={original.width,original.height,original.pixels,
                                 original.width,original.width*original.height};
        return rc;
    }
    static Status preview(const Session* s,const Heap* heap,Preview* out){
        const auto& info=s->info;
        if(!photo::dimensions(info.width,info.height) || info.fileBytes>PreviewBudget)return Status::Limit;
        const uint32_t pixels=info.width*info.height*4;
        const uint32_t n=uint32_t(info.fileBytes);
        // Before reading the complete payload, include the worst-case RGBA
        // PNG filter rows and whichever of stream or pixels is larger.
        const uint32_t bound=info.id==Png?n+pixels+info.height+(n>pixels?n:pixels):n+pixels;
        if(bound>PreviewBudget)return Status::Limit;
        const uint32_t mw=out->maxWidth>MaxWidth?MaxWidth:out->maxWidth;
        const uint32_t mh=out->maxHeight>MaxHeight?MaxHeight:out->maxHeight;
        uint32_t w=info.width,h=info.height;
        if(w>mw || h>mh){
            if(w*mh>h*mw){h=h*mw/w;w=mw;}
            else {w=w*mh/h;h=mh;}
        }
        if(!w)w=1;
        if(!h)h=1;
        if(out->capacity<w*h*4)return Status::Limit;
        const Budget b{*heap,PreviewBudget};
        photo::Image im{};
        const auto rc=run(s,b,im);
        out->peakBytes=b.peak;
        if(rc!=Status::Ok)return rc;
        auto* dest=static_cast<uint32_t*>(out->data);
        for(uint32_t y=0;y<h;++y){
            const auto* row=im.pixels+(y*im.height/h)*im.width;
            for(uint32_t x=0;x<w;++x)*dest++=row[x*im.width/w];
        }
        photo::discard(b,im);
        out->bytes=w*h*4;
        out->width=w;
        out->height=h;
        out->stride=w;
        return Status::Ok;
    }
};
}
