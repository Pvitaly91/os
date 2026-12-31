#include "apps/format_file.hpp"
#include "apps/format_library.hpp"
#include "apps/file_open.hpp"
#include "core/preview_protocol.hpp"

namespace {
using namespace os;
using namespace os::preview;
using namespace os::user;
using format::Status;

void report(const Request& req,const Block& b,const MemoryStats& before){
    MemoryStats after{};stats(&after);
    char text[MaxLog]="PREVIEW";char* p=text+7;
    auto field=[&](const char* key,uint32_t n){
        while(*key)*p++=*key++;
        char digits[10];unsigned i=0;do{digits[i++]=char('0'+n%10);n/=10;}while(n);
        while(i)*p++=digits[--i];
    };
    field(" window=",req.session);field(" request=",req.serial);field(" status=",uint32_t(b.status));
    field(" format=",b.result.info.id);field(" bytes=",b.result.bytes);field(" peakBytes=",b.result.peakBytes);
    field(" freeBeforeKiB=",before.freeKiB);field(" freeAfterKiB=",after.freeKiB);
    *p++='\r';*p++='\n';*p=0;log(text);
}
const volatile uint32_t* cancelled;
void* previewAllocate(uint32_t bytes){
    return *cancelled?nullptr:allocate(bytes);
}
Status decode(const Request& req,Block& b){
    // Work from an immutable local copy. Never follow a shell link, dispatch
    // an application or inspect code selected in the browser.
    char name[MaxPath];memcpy(name,b.path,sizeof name);
    unsigned length=0;while(length<MaxPath && name[length])++length;
    Path path;
    if(length==MaxPath || Path::parse(name,path)!=Error::ok || path.root() ||
       strcmp(path.text(),name) || req.mask!=(1u<<(path.drive()-'A')))return Status::Invalid;
    using app::file_open::extension;
    if(extension(path.name(),".APP") || extension(path.name(),".LIB") ||
       extension(path.name(),".DRV") || extension(path.name(),".LNK"))return Status::Unsupported;
    FileWatchResult watch{};
    if(fileWatch(req.revision,req.mask,watch,0)!=Ok)return Status::Io;
    if(watch.changed)return Status::Stale;
    if(b.cancelled)return Status::Cancelled;
    FormatFile file;
    auto rc=file.open(name,&b.cancelled);if(rc!=Status::Ok)return rc;
    format::Api api{};rc=formatOpenStatus(api);if(rc!=Status::Ok)return rc;
    format::Session session{};
    auto& result=b.result;
    rc=api.open(&file.source,&session);
    if(rc==Status::Ok)rc=api.getInfo(&session,&result.info);
    else result.info=session.info; // partial metadata on unsupported variants
    if(rc==Status::Ok && (rc=file.check())==Status::Ok){
        const format::Heap heap{previewAllocate,release};
        format::Preview out{result.data,DataBytes,format::MaxWidth,format::MaxHeight};
        cancelled=&b.cancelled;
        rc=api.decodePreview(&session,&heap,&out);
        cancelled=nullptr;
        result.peakBytes=out.peakBytes;
        if(rc==Status::Ok){
            if(out.bytes>DataBytes)rc=Status::Invalid;
            else{
                result.bytes=out.bytes;result.width=out.width;result.height=out.height;
                result.stride=out.stride;result.truncated=out.truncated;
                result.data[out.bytes]=0;
            }
        }
    }
    api.close(&session);
    const auto checked=file.check();
    return checked==Status::Ok?rc:checked;
}
void handle(const IpcMessage& message){
    if(message.type!=RequestType || message.bytes!=sizeof(Request))return;
    Request req{};memcpy(&req,message.data,sizeof req);
    // The broker authenticates Manager + ReadFiles on both send paths.
    // The sender must also own the exact grant used for this transaction.
    if(req.protocol!=Protocol || !req.serial || req.serial!=message.token ||
       !req.session || req.session!=message.sender)return;
    SharedRecord record{};
    if(sharedInfo(req.handle,record)!=Ok || record.owner!=message.sender ||
       record.bytes!=sizeof(Block) || record.granted!=SharedReadWrite)return;
    SharedView view{};
    if(sharedMap(req.handle,SharedReadWrite,view)!=Ok)return;
    if(view.address && view.bytes==sizeof(Block) && view.rights==SharedReadWrite){
        auto& b=*reinterpret_cast<Block*>(view.address);
        if(!b.done && !b.cancelled){
            MemoryStats before{};stats(&before);
            auto& result=b.result;
            result.info={};result.bytes=result.width=result.height=result.stride=result.truncated=result.peakBytes=0;
            b.status=decode(req,b);
            if(b.status!=Status::Ok)result.bytes=result.width=result.height=result.stride=result.truncated=0;
            b.reply=req;
            report(req,b,before);
            b.done=req.serial;
        }
    }
    (void)sharedUnmap(req.handle);
}
}
extern "C" void app_main(unsigned){
    using namespace os::user;
    if(ipcOpen(os::preview::Endpoint)==Ok){
        log("PREVIEW SERVICE READY\r\n");
        while(!stopRequested()){
            IpcMessage m{};
            if(ipcReceive(m,os::preview::IdleTicks)!=Ok)break;
            handle(m);
        }
        (void)ipcClose();
        log("PREVIEW SERVICE EXIT\r\n");
    }
    os::user::exit();
}
