#pragma once
#include "apps/user_libraries.hpp"
#include <string.h>

namespace os::clipboard_library_demo {
using namespace os::clipboard;
using namespace os::user;
constexpr uint32_t Magic=0x434c4c32, Ready=0x434c4c33, Other=0x434c4c34;
constexpr char Text[]=u8"Clipboard library: Привіт, світе! 🌍";
constexpr char Changed[]=u8"Незалежний процес";
constexpr char Packed[]=u8"C:\\Folder\\Привіт.txt\0D:\\Photos\0";
struct Args {uint32_t magic,parent; Snapshot before;};
inline void probe(const Args& arg){
    Api api{};
    Snapshot changed{};
    char text[sizeof Changed]{};
    LibraryView lib{};
    if(openClipboard(api)!=Ok || libraryInfo(module::Id::ClipboardLib,lib)!=Ok || lib.users<2 ||
       ipcOpen("clip.lib.probe")!=Ok || ipcSend(arg.parent,Ready,Magic)!=Ok ||
       api.waitChange(&arg.before,300,&changed)!=Ok ||
       changed.service!=arg.before.service || changed.info.generation==arg.before.info.generation ||
       api.readText(&changed,text,sizeof text,nullptr)!=Ok || strcmp(text,Changed)){
        log("CLIP LIB PROBE ERROR\r\n");exit(2);
    }
    log("CLIP LIB NOTIFY PEER PASS\r\n");exit();
}
struct Mailbox {
    bool owned=false;
    ~Mailbox(){if(owned)(void)ipcClose();}
};
inline bool largeTransfer(Api& api,Snapshot& state){
    constexpr uint32_t bytes=128*1024;
    auto* data=static_cast<char*>(allocate(bytes+1));
    if(!data)return false;
    for(uint32_t i=0;i<bytes;++i)data[i]=char('a'+i%26);
    bool ok=api.setText(data,bytes,&state,&state)==Ok && state.info.bytes==bytes;
    if(ok){
        memset(data,0,bytes+1);
        ok=api.readText(&state,data,bytes+1,nullptr)==Ok && !data[bytes];
        for(uint32_t i=0;ok && i<bytes;++i)ok=data[i]==char('a'+i%26);
    }
    release(data);
    if(ok)log("CLIP LIB LARGE TRANSFER PASS\r\n");
    return ok;
}
inline bool formatsAndHistory(Api& api,Snapshot& state){
    if(api.historyClear(&state,nullptr)!=Ok)return false;
    const uint8_t binary[]={0,255,17,0};const char html[]="<b>Clipboard</b>";
    Snapshot first{},second{},restored{};HistoryCatalog catalog{};uint8_t out[32]{};
    if(api.setData(Binary,binary,sizeof binary,&state,&first)!=Ok||api.readData(&first,out,sizeof out,nullptr)!=Ok||memcmp(out,binary,sizeof binary))return false;
    if(api.setData(Html,html,sizeof html-1,&first,&second)!=Ok||api.historyList(&catalog,&state)!=Ok||catalog.count!=1||catalog.rows[0].info.generation!=first.info.generation)return false;
    if(api.historyRestore(&first,first.info.generation,&restored)!=Stale||api.historyRestore(&second,first.info.generation,&restored)!=Ok||restored.info.format!=Binary||api.readData(&restored,out,sizeof out,nullptr)!=Ok||memcmp(out,binary,sizeof binary))return false;
    const char* paths[]={"C:\\hello.txt"};if(api.setPaths(paths,1,Cut,&restored,&state)!=Ok||api.setText("copy",4,&state,&state)!=Ok||api.historyList(&catalog,&state)!=Ok)return false;
    for(unsigned i=0;i<catalog.count;++i)if(catalog.rows[i].info.intent!=Copy)return false;
    if(api.historyClear(&state,nullptr)!=Ok||api.historyList(&catalog,&state)!=Ok||catalog.count)return false;
    if(api.clear(&state,&state)!=Ok)return false;
    log("CLIP HISTORY FORMATS PASS\r\n");return true;
}
inline bool run(bool(*waiting)(uint32_t)){
    Api api{},again{};
    LibraryView view{},second{};
    Snapshot initial{},text{},files{},latest{};
    if(openClipboard(api)!=Ok || libraryInfo(module::Id::ClipboardLib,view)!=Ok ||
       openClipboard(again)!=Ok || libraryInfo(module::Id::ClipboardLib,second)!=Ok ||
       view.entry!=second.entry || view.users!=second.users ||
       api.query(&initial)!=Ok || api.clear(nullptr,&initial)!=Ok)return false;
    // The library must not retain an anonymous endpoint when the caller
    // had none. It must preserve the caller's named mailbox and messages.
    Mailbox box;
    if(ipcOpen("clip.lib.client")!=Ok)return false;
    box.owned=true;
    for(unsigned i=0;i<IpcDepth;++i)if(ipcSend(current(),Other,i)!=Ok)return false;
    char result[sizeof Text]{};
    result[0]='x';
    if(api.setText(Text,sizeof Text-1,nullptr,&text)!=Ok ||
       api.readText(&text,result,1,nullptr)!=BufferTooSmall || result[0]!='x' ||
       api.readText(&text,result,sizeof result,nullptr)!=Ok || strcmp(result,Text))return false;
    for(unsigned i=0;i<IpcDepth;++i){
        IpcMessage m{};
        if(ipcReceive(m,0)!=Ok || m.sender!=current() || m.type!=Other || m.token!=i)return false;
    }
    log("CLIP LIB FIFO ISOLATION PASS\r\n");
    const char* paths[]={u8"c:/Folder/Привіт.txt","d:/Photos"};
    char packed[sizeof Packed]{};
    if(api.setPaths(paths,2,Cut,&text,&files)!=Ok || files.info.format!=Paths ||
       files.info.items!=2 || files.info.intent!=Cut ||
       api.readPaths(&files,packed,sizeof packed,nullptr)!=Ok || memcmp(packed,Packed,sizeof Packed-1) ||
       api.readText(&text,result,sizeof result,&latest)!=Stale || latest.info.generation!=files.info.generation ||
       api.clear(&text,&latest)!=Stale || api.waitChange(&text,0,&latest)!=Ok ||
       api.waitChange(&files,3,&latest)!=Timeout || latest.info.generation!=files.info.generation)return false;
    // Cancel the transport before the service-side wait expires. Its late
    // reply must not appear in the application's normal mailbox.
    const Request wait{Protocol,WaitChange,files.info.generation,0,0,20};
    IpcMessage m{};
    if(ipcCall(files.service,RpcRequestType,0x7fffffffu,&wait,sizeof wait,ReplyType,m,1)!=Timeout ||
       !sleep(25) || ipcReceive(m,0)!=Empty)return false;
    log("CLIP LIB LATE REPLY PASS\r\n");
    const Args arg{Magic,current(),files};
    const auto pid=appLaunch(module::Id::Ipc,&arg,sizeof arg);
    if(!pid || pid>=0x80000000u ||
       ipcReceive(m,300)!=Ok || m.type!=Ready || m.token!=Magic || m.sender!=pid)return false;
    for(unsigned i=0;i<100 && !waiting(pid);++i)if(!sleep(1))return false;
    if(!waiting(pid) || api.setText(Changed,sizeof Changed-1,&files,&latest)!=Ok)return false;
    AppRecord exited{};
    if(appWait(pid,exited,300)!=Ok || exited.exitKind!=AppNormal || exited.exitCode!=0 ||
       !largeTransfer(api,latest) ||
       api.clear(&latest,&initial)!=Ok || initial.info.format!=None)return false;
    return api.query(&initial)==Ok && initial.info.format==None && formatsAndHistory(api,initial);
}
}
