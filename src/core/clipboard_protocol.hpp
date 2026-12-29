#pragma once
#include "core/user_calls.hpp"

namespace os::clipboard {
// Session-wide volatile clipboard. IPC transports fixed records; SHM transports
// bytes. No raw address or filesystem operation crosses this protocol.
constexpr char Endpoint[]="os.clipboard";
constexpr uint32_t Protocol=1, MaxBytes=1024*1024, MaxItems=4096;
constexpr uint32_t Stale=0xffffffeeu;
constexpr uint32_t BufferTooSmall=0xffffffedu, MaxWaitTicks=6000;
enum Operation : uint32_t { Query=1, Set=2, Get=3, Clear=4, WaitChange=5, HistoryList=6, HistoryRestore=7, HistoryClear=8 };
enum Format : uint32_t { None=0, Utf8=1, Paths=2, Html=3, Rtf=4, Png=5, Jpeg=6, Bmp=7, Binary=8 };
constexpr uint32_t HistoryLimit=8, HistoryBytes=256*1024;
inline bool dataFormat(uint32_t f){return f==Utf8 || (f>=Html && f<=Binary);}
inline const char* formatName(uint32_t f){switch(f){case Utf8:return "Text";case Paths:return "Files";case Html:return "HTML";case Rtf:return "RTF";case Png:return "PNG image";case Jpeg:return "JPEG image";case Bmp:return "BMP image";case Binary:return "Binary data";default:return "Empty";}}
enum Intent : uint32_t { Copy=1, Cut=2 };
constexpr uint32_t RequestType=0x434c5001, ReplyType=0x434c5002;
constexpr uint32_t RpcRequestType=0x434c5003;
struct Info {
    uint32_t generation,format,intent,bytes,items;
};
struct HistoryEntry {Info info;char preview[48];};
struct HistoryCatalog {uint32_t count;HistoryEntry rows[HistoryLimit];};
struct Request {
    uint32_t version,operation,expected,format,intent,bytes,items,shared;
};
struct Reply { uint32_t version,result; Info info; };
static_assert(sizeof(Request)==32 && sizeof(Info)==20 && sizeof(Reply)==28,"clipboard wire ABI");
static_assert(sizeof(Request)<=user::IpcPayload && sizeof(Reply)<=user::IpcPayload,"IPC size");
inline bool validRequest(const Request& r) {
    if(r.version!=Protocol)return false;
    if(r.operation==WaitChange)
        return !r.format && !r.intent && !r.items && !r.shared && r.expected && r.bytes && r.bytes<=MaxWaitTicks;
    if(r.operation==Query || r.operation==Clear)
        return !r.format && !r.intent && !r.bytes && !r.items && !r.shared && (r.operation==Clear || !r.expected);
    if(r.operation==HistoryList)return !r.expected&&!r.format&&!r.intent&&!r.items&&r.shared&&r.bytes==sizeof(HistoryCatalog);
    if(r.operation==HistoryRestore)return r.expected&&r.items&&!r.format&&!r.intent&&!r.bytes&&!r.shared;
    if(r.operation==HistoryClear)return r.expected&&!r.format&&!r.intent&&!r.items&&!r.bytes&&!r.shared;
    if(r.operation==Get)
        return !r.format && !r.intent && !r.items && r.expected && r.shared && r.bytes && r.bytes<=MaxBytes;
    return r.operation==Set && r.shared && r.bytes && r.bytes<=MaxBytes &&
        ((dataFormat(r.format) && r.intent==Copy && !r.items) ||
         (r.format==Paths && (r.intent==Copy || r.intent==Cut) && r.items && r.items<=MaxItems));
}
}
