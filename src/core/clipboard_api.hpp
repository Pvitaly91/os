#pragma once
#include "core/clipboard_protocol.hpp"
#include <stddef.h>

// Process-local ABI exported by CLIPBRD.LIB. Payloads are owned by the
// caller; no pointer to service memory is returned. Snapshot includes
// service identity so a restarted service cannot alias old generations.
namespace os::clipboard {
constexpr uint32_t LibraryAbi=2;
struct Snapshot { uint32_t service; Info info; };
struct Api {
    uint32_t abi,bytes;
    uint32_t (*query)(Snapshot*);
    uint32_t (*setText)(const char*,uint32_t,const Snapshot*,Snapshot*);
    uint32_t (*setPaths)(const char* const*,uint32_t,uint32_t,const Snapshot*,Snapshot*);
    uint32_t (*readText)(const Snapshot*,char*,uint32_t,Snapshot*);
    uint32_t (*readPaths)(const Snapshot*,char*,uint32_t,Snapshot*);
    uint32_t (*clear)(const Snapshot*,Snapshot*);
    uint32_t (*waitChange)(const Snapshot*,uint32_t,Snapshot*);
    uint32_t (*setData)(uint32_t,const void*,uint32_t,const Snapshot*,Snapshot*);
    uint32_t (*readData)(const Snapshot*,void*,uint32_t,Snapshot*);
    uint32_t (*historyList)(HistoryCatalog*,Snapshot*);
    uint32_t (*historyRestore)(const Snapshot*,uint32_t,Snapshot*);
    uint32_t (*historyClear)(const Snapshot*,Snapshot*);
};
constexpr uint32_t LegacyApiBytes=2*sizeof(uint32_t)+7*sizeof(void(*)());
using Start=int(*)(Api*);
static_assert(sizeof(Snapshot)==24,"snapshot ABI");
inline bool validApi(const Api& a){
    return a.abi==LibraryAbi && a.bytes==sizeof(Api) && a.query && a.setText && a.setPaths &&
        a.readText && a.readPaths && a.clear && a.waitChange && a.setData && a.readData && a.historyList && a.historyRestore && a.historyClear;
}
inline bool validInfo(const Info& i) {
    if(!i.generation || i.bytes>MaxBytes)return false;
    if(i.format==None)return !i.intent && !i.bytes && !i.items;
    if(!i.bytes)return false;
    if(dataFormat(i.format))return i.intent==Copy && !i.items;
    return i.format==Paths && (i.intent==Copy || i.intent==Cut) && i.items && i.items<=MaxItems;
}
}
