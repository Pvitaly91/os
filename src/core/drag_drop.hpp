#pragma once
#include "core/user_calls.hpp"
#include "core/clipboard_protocol.hpp"
#include "core/devices.h"

namespace os::drag {
constexpr uint32_t Desktop=0xffffffffu;
enum Operation:uint32_t { Register=1, Begin, Query, Take, Cancel };
enum Effect:uint32_t { Default=0, Copy=1, Move=2, Link=3 };
struct Info {uint32_t items,bytes,effect,revision;int32_t x,y;};
struct Request {uint32_t op,data,bytes,items,out;int32_t x,y;};
static_assert(sizeof(Info)==24 && sizeof(Request)==28,"drag ABI");
inline unsigned effect(unsigned buttons){
    const bool c=(buttons&PointerCtrl)!=0,s=(buttons&PointerShift)!=0;
    return c&&s?Link:c?Copy:s?Move:Default;
}
inline bool moved(int x,int y,int originX,int originY){
    return x-originX>=5 || originX-x>=5 || y-originY>=5 || originY-y>=5;
}
}
#ifdef OS_KERNEL_GUI
namespace os::drag {
uint32_t begin(uint32_t,const char*,uint32_t,uint32_t,int,int);
uint32_t control(uint32_t,const Request&,bool desktopClient);
void clear();
void detach(uint32_t);
int input(int,const Pointer&,bool managed);
}
#endif
