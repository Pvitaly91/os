#include "libs/format_image.hpp"
#include "libs/svg_raster.hpp"

namespace os::format::svgcodec {
using namespace os::svg;
inline bool common(Span k){
    return metadata(k)||k.is("style")||k.is("transform")||k.is("fill")||k.is("stroke")||
        k.is("stroke-width")||k.is("fill-rule")||k.is("opacity")||k.is("fill-opacity")||
        k.is("stroke-opacity")||k.is("stroke-linecap")||k.is("stroke-linejoin");
}
inline bool attributes(const Tag& t){
    for(unsigned i=0;i<t.count;++i){
        const auto k=t.attrs[i].name;if(common(k))continue;
        if(t.name.is("svg")&&(k.is("viewBox")||k.is("width")||k.is("height")||k.is("preserveAspectRatio")))continue;
        if(t.name.is("path")&&k.is("d"))continue;
        if(t.name.is("rect")&&(k.is("x")||k.is("y")||k.is("width")||k.is("height")||k.is("rx")||k.is("ry")))continue;
        if(t.name.is("circle")&&(k.is("cx")||k.is("cy")||k.is("r")))continue;
        if(t.name.is("ellipse")&&(k.is("cx")||k.is("cy")||k.is("rx")||k.is("ry")))continue;
        if(t.name.is("line")&&(k.is("x1")||k.is("x2")||k.is("y1")||k.is("y2")))continue;
        if((t.name.is("polygon")||t.name.is("polyline"))&&k.is("points"))continue;
        return false;
    }
    return true;
}
Status identify(const Source*,const uint8_t* bytes,uint32_t n,Info* info){
    if(!looksLike(bytes,n))return Status::Unknown;
    if(info->fileBytes>FileLimit)return Status::Limit;
    Span input{reinterpret_cast<const char*>(bytes),reinterpret_cast<const char*>(bytes)+n};
    View v{};Tag t{};const auto rc=root(input,t,v);
    info->width=v.width;info->height=v.height;
    return rc;
}
struct State {Paint paint;Transform transform;};
Status render(const char* data,unsigned n,const Info& info,Workspace& workspace,uint32_t* out,unsigned width,unsigned height){
    Span input{data,data+n};
    View v{};Tag t{};
    auto rc=root(input,t,v);
    if(rc!=Status::Ok)return rc;
    if(v.width!=info.width||v.height!=info.height)return Status::Stale;
    State stack[Depth]{};unsigned depth=1;
    if(!attributes(t)||!presentation(t,stack[0].paint,stack[0].transform))return Status::Unsupported;
    if(stack[0].paint.alpha!=255)return Status::Unsupported; // group opacity needs a compositing layer
    for(unsigned i=0;i<width*height;++i)out[i]=0xffffff;
    Viewport viewport{v,width,height};
    Raster raster{workspace,out,width,height};
    if(t.empty)depth=0;
    while(depth){
        input.ws();
        if(input.take("<!--")){if(!input.until("-->"))return Status::Corrupt;continue;}
        if(!tag(input,t))return Status::Corrupt;
        if(t.close){
            if((depth==1&&!t.name.is("svg"))||(depth>1&&!t.name.is("g")))return Status::Corrupt;
            --depth;continue;
        }
        if(t.name.is("title")||t.name.is("desc")){
            if(!t.empty){
                while(!input.empty()&&input.peek()!='<')++input.p;
                Tag close{};if(!tag(input,close)||!close.close||close.name.size()!=t.name.size()||
                    memcmp(close.name.p,t.name.p,t.name.size()))return Status::Corrupt;
            }
            continue;
        }
        State state=stack[depth-1];
        if(!attributes(t)||!presentation(t,state.paint,state.transform))return Status::Unsupported;
        if(t.name.is("g")){
            if(state.paint.alpha!=255)return Status::Unsupported;
            if(!t.empty){if(depth==Depth)return Status::Limit;stack[depth++]=state;}continue;
        }
        rc=raster.shape(t,viewport,state.paint,state.transform);
        if(rc!=Status::Ok)return rc;
        if(!t.empty){
            input.ws();Tag end{};if(!tag(input,end)||!end.close||end.name.size()!=t.name.size()||
                memcmp(end.name.p,t.name.p,t.name.size()))return Status::Corrupt;
        }
    }
    input.ws();
    while(input.take("<!--")){if(!input.until("-->"))return Status::Corrupt;input.ws();}
    return input.empty()?Status::Ok:Status::Corrupt;
}
Status run(const Session* s,const raster::Budget& b,uint32_t* out,unsigned width,unsigned height){
    if(!s->source.bytes||s->source.bytes>FileLimit)return Status::Limit;
    const unsigned n=uint32_t(s->source.bytes);
    auto* data=static_cast<char*>(b.allocate(n));if(!data)return b.failure;
    auto rc=readRange(s->source,0,data,n);
    if(rc==Status::Ok){
        auto* work=static_cast<Workspace*>(b.allocate(sizeof(Workspace)));
        if(!work)rc=b.failure;
        else{rc=render(data,n,s->info,*work,out,width,height);b.release(work);}
    }
    b.release(data);return rc;
}
Status full(const Session* s,const Heap* heap,Image* image){
    const unsigned w=image->width?image->width:s->info.width,h=image->height?image->height:s->info.height;
    if(!photo::dimensions(w,h))return Status::Limit;
    const raster::Budget budget{*heap,photo::MaxPixels*4+FileLimit+uint32_t(sizeof(Workspace))};
    auto* out=static_cast<uint32_t*>(budget.allocate(w*h*4));if(!out)return budget.failure;
    const auto rc=run(s,budget,out,w,h);
    if(rc!=Status::Ok){budget.release(out);return rc;}
    *image={w,h,out,w,w*h};return Status::Ok;
}
Status preview(const Session* s,const Heap* heap,Preview* out){
    unsigned w=s->info.width,h=s->info.height;
    if(!photo::dimensions(w,h))return Status::Limit;
    const unsigned mw=out->maxWidth>MaxWidth?MaxWidth:out->maxWidth,mh=out->maxHeight>MaxHeight?MaxHeight:out->maxHeight;
    if(!mw||!mh)return Status::Invalid;
    // Vector previews rasterize to the actual preview bounds, including upscaling.
    if(w*mh>h*mw){h=h*mw/w;w=mw;}
    else {w=w*mh/h;h=mh;}
    if(!w)w=1;if(!h)h=1;
    if(out->capacity<w*h*4)return Status::Limit;
    const raster::Budget budget{*heap,PreviewBudget};
    const auto rc=run(s,budget,static_cast<uint32_t*>(out->data),w,h);
    out->peakBytes=budget.peak;
    if(rc!=Status::Ok)return rc;
    out->bytes=w*h*4;out->width=w;out->height=h;out->stride=w;return Status::Ok;
}
}
extern "C" int format_svg_main(os::format::Handler* h){
    using namespace os::format;
    if(!h||h->abi!=Abi||h->size!=sizeof(*h))return 0;
    *h={Abi,sizeof(Handler),Svg,Kind::Image,raster::Features|DecodeAtSize,"SVG","",svgcodec::identify,
        nullptr,nullptr,svgcodec::preview,svgcodec::full};
    raster::advertise(h,SvgExtensions);
    return 1;
}
