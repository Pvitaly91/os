#include "core/format_api.hpp"
#include "core/identity.hpp"
#include "core/svg_probe.hpp"
#ifndef OS_FORMAT_HOST
#include "apps/format_library.hpp"
#endif

namespace os::format {
namespace {
struct Registration {
    uint32_t id;
    module::Id library;
    const char* signature;
    uint32_t length;
};
// Signature routes to a *candidate*. Only its structural probe can accept
// the document. The final entry validates UTF-8, including extensionless text.
// This is the only dispatch catalogue; there is no path or association lookup.
constexpr Registration catalog[]={
#define OS_IMAGE_FORMAT(id,library,signature,list) {id,module::Id::library,signature,sizeof(signature)-1},
#include "core/format_images.def"
#undef OS_IMAGE_FORMAT
#ifdef OS_FORMAT_TEST_ENTRY
    OS_FORMAT_TEST_ENTRY
#endif
    {Utf8,module::Id::FmtTxt,nullptr,0}
};
#ifndef OS_FORMAT_HOST
Status bindHandler(module::Id id,Handler& h){
    user::LibraryView v{};
    const auto rc=user::libraryOpen(id,v);
    if(rc!=user::Ok)return user::formatLoadError(rc);
    if(!user::validLibrary(v,id) || !reinterpret_cast<HandlerStart>(v.entry)(&h))return Status::Incompatible;
    if(!user::formatEntry(v,h.probe) ||
       (h.readText && !user::formatEntry(v,h.readText)) ||
       (h.validateText && !user::formatEntry(v,h.validateText)) ||
       (h.decodeImage && !user::formatEntry(v,h.decodeImage)) ||
       (h.decodePreview && !user::formatEntry(v,h.decodePreview)))return Status::Incompatible;
    return Status::Ok;
}
#endif
Status resolve(const Registration& reg,Handler& h){
    h={Abi,sizeof(Handler)};
    const auto rc=bindHandler(reg.library,h);
    if(rc!=Status::Ok)return rc;
    if(h.abi!=Abi || h.size!=sizeof(h) || h.id!=reg.id || !h.probe || !h.label[0] ||
       h.label[sizeof(h.label)-1] || h.extensions[sizeof(h.extensions)-1] ||
       !h.extensions[0] || uint32_t(h.kind)>uint32_t(Kind::Image) ||
       !(h.capabilities&Metadata))return Status::Incompatible;
    if(h.kind==Kind::Text && (!(h.capabilities&ReadText) || !h.readText))return Status::Incompatible;
    if(h.id==Utf8 && (h.kind!=Kind::Text || !h.validateText))return Status::Incompatible;
    if(h.kind==Kind::Image && (h.capabilities&DecodeImage) && !h.decodeImage)return Status::Incompatible;
    if(h.kind!=Kind::Text && (h.capabilities&DecodePreview) && !h.decodePreview)return Status::Incompatible;
    return Status::Ok;
}
Status detect(const Source* src,Session* session){
    if(!session)return Status::Invalid;
    *session={};
    if(!src || !src->read || (src->nameBytes && !src->name) || src->nameBytes>4096)return Status::Invalid;
    uint8_t prefix[ProbeBytes];
    const uint32_t n=src->bytes>ProbeBytes?ProbeBytes:uint32_t(src->bytes);
    auto rc=readRange(*src,0,prefix,n);
    if(rc!=Status::Ok)return rc;
    for(const auto& reg:catalog){
        if(reg.id==Svg){if(!os::svg::looksLike(prefix,n))continue;}
        else if(reg.length && (reg.length>n || memcmp(prefix,reg.signature,reg.length)))continue;
        Handler h{};
        rc=resolve(reg,h);
        if(rc!=Status::Ok)return rc;
        Info info{Abi,sizeof(Info),h.id,h.kind,h.capabilities};
        info.fileBytes=src->bytes;
        memcpy(info.label,h.label,sizeof(info.label));
        rc=h.probe(src,prefix,n,&info);
        if(rc==Status::Unknown)continue;
        session->info=info; // preserve metadata on limit/unsupported for Probe
        if(rc!=Status::Ok)return rc;
        session->source=*src;
        session->handler=h;
        return Status::Ok;
    }
    return Status::Unknown;
}
Status probe(const Source* src,Info* info){
    if(!info)return Status::Invalid;
    Session s{};
    const auto rc=detect(src,&s);
    *info=s.info;
    return rc;
}
bool live(const Session* s){return s && s->handler.abi==Abi && s->handler.size==sizeof(Handler) && s->source.read;}
Status getInfo(const Session* s,Info* info){
    if(!info || !live(s))return Status::Invalid;
    *info=s->info;
    return Status::Ok;
}
void close(Session* s){if(s)*s={};}
Status validateText(const Source* src){
    if(!src || !src->read)return Status::Invalid;
    Handler h{};
    for(const auto& reg:catalog)if(reg.id==Utf8){
        const auto rc=resolve(reg,h);
        return rc==Status::Ok?h.validateText(src):rc;
    }
    return Status::Missing;
}
Status readText(const Session* s,Text* text){
    if(!live(s) || !text || (!text->data && text->capacity))return Status::Invalid;
    text->bytes=text->truncated=0;
    return s->handler.readText?s->handler.readText(&s->source,text):Status::Unsupported;
}
Status decodePreview(const Session* s,const Heap* heap,Preview* p){
    if(!live(s) || !p || !p->data || !p->capacity)return Status::Invalid;
    p->bytes=p->width=p->height=p->stride=p->truncated=p->peakBytes=0;
    if(!(s->handler.capabilities&DecodePreview))return Status::Unsupported;
    if(s->info.kind==Kind::Text){
        Text text{static_cast<char*>(p->data),p->capacity>MaxText?MaxText:p->capacity};
        const auto rc=readText(s,&text);
        if(rc==Status::Ok){p->bytes=text.bytes;p->truncated=text.truncated;}
        return rc;
    }
    if(!heap || !heap->allocate || !heap->release || !p->maxWidth || !p->maxHeight ||
       (reinterpret_cast<size_t>(p->data)&3))return Status::Invalid;
    return s->handler.decodePreview(s,heap,p);
}
Status decodeImage(const Session* s,const Heap* heap,Image* image){
    if(!live(s) || !image || image->pixels || !heap || !heap->allocate || !heap->release)return Status::Invalid;
    const unsigned w=image->width,h=image->height;
    *image={};
    if(!(s->handler.capabilities&DecodeImage) || !s->handler.decodeImage)return Status::Unsupported;
    if(s->handler.capabilities&DecodeAtSize){
        if((w==0)!=(h==0))return Status::Invalid;
        image->width=w;image->height=h;
    }
    const auto rc=s->handler.decodeImage(s,heap,image);
    if(rc!=Status::Ok)*image={};
    return rc;
}
}
}
extern "C" int format_main(os::format::Api* api){
    using namespace os::format;
    if(!api || api->abi!=Abi || api->size!=sizeof(*api))return 0;
    *api={Abi,sizeof(Api),probe,detect,getInfo,os::format::close,readText,decodePreview,decodeImage,validateText};
    return 1;
}
