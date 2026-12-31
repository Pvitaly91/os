#pragma once
#include "core/preview.hpp"
#include "core/format_api.hpp"
#include "core/clipboard_store.hpp" // bounded UTF-8 validation at the receiver

namespace os::preview {
constexpr uint32_t Protocol=1;
constexpr uint32_t DataBytes=format::MaxWidth*format::MaxHeight*4;
constexpr uint32_t DebounceTicks=15, TimeoutTicks=1200, IdleTicks=500;
struct Request {
    uint32_t protocol,session,serial,handle,revision,mask;
};
struct Result {
    format::Info info;
    uint32_t bytes,width,height,stride,truncated,peakBytes;
    alignas(4) uint8_t data[DataBytes+1];
};
// Files owns and initially maps the block. One grant to the kernel-authenticated
// service, one request per handle. The service writes the completion tag last,
// then unmaps. Files must revoke successfully before reading any result fields.
struct Block {
    volatile uint32_t done,cancelled;
    Request reply;
    format::Status status;
    char path[user::MaxPath];
    Result result;
};
static_assert(sizeof(Request)==24 && sizeof(Request)<=user::IpcPayload,"preview request");
static_assert(sizeof(format::Info)==56 && sizeof(Block)<=user::SharedMaxBytes,"preview block");
inline bool matches(const Request& expected,const Block& b){
    return b.done==expected.serial && expected.serial && !b.cancelled &&
        expected.protocol==Protocol && expected.session && expected.handle &&
        expected.mask && !(expected.mask&~user::FileWatchDrives) &&
        !memcmp(&expected,&b.reply,sizeof(Request));
}
inline bool validResult(const Result& r,format::Status status){
    using namespace format;
    const auto& f=r.info;
    if(uint32_t(status)>uint32_t(Status::Invalid) || r.peakBytes>PreviewBudget)return false;
    if(f.id || status==Status::Ok){
        if(!f.id || f.abi!=Abi || f.size!=sizeof(Info) || !f.label[0] || f.label[sizeof f.label-1] ||
           !(f.capabilities&Metadata) || uint32_t(f.kind)>uint32_t(Kind::Image))return false;
        for(unsigned i=0;f.label[i];++i)if(f.label[i]<' ' || f.label[i]>'~')return false;
    }else if(f.kind!=Kind::None || f.label[0] || f.width || f.height)return false;
    if(status!=Status::Ok)return !r.bytes && !r.width && !r.height && !r.stride && !r.truncated;
    if(!(f.capabilities&DecodePreview))return false;
    if(f.kind==Kind::Text){
        return !r.width && !r.height && !r.stride && r.truncated<=1 &&
            r.bytes<=MaxText && r.bytes<=f.fileBytes && !r.data[r.bytes] &&
            clipboard::validText(r.data,r.bytes);
    }
    return f.kind==Kind::Image && f.width && f.height && !r.truncated &&
        r.width && r.width<=MaxWidth && r.height && r.height<=MaxHeight &&
        r.stride>=r.width && r.stride<=MaxWidth && r.bytes==4*r.stride*r.height;
}
}
