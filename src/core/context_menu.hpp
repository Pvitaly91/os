#pragma once
#include "core/gdi_api.h"
#include "core/devices.h"
#include "core/user_calls.hpp"

// GUI.LIB process-local, caller-owned popup. No window handles, IPC or
// privileged callbacks are retained. Menu command IDs are not syscalls.
namespace os::menu {
constexpr uint32_t Abi=1, Root=0xffffffffu, None=Root, MaxItems=32, MaxDepth=3;
constexpr uint32_t Custom=0x10000u;
enum Command : uint32_t { Copy=1, Cut, Paste, Open, Rename, Delete, Properties, SelectAll };
enum ItemFlag : uint32_t { Disabled=1, Separator=2, Submenu=4, Checked=8 };
enum Icon : uint32_t { NoIcon, CopyIcon, CutIcon, PasteIcon, OpenIcon, RenameIcon, DeleteIcon, InfoIcon };
struct Item {
    uint32_t command,parent,flags,icon; // parent is an earlier submenu index, or Root
    const char* label;
    const char* shortcut;
};
struct Entry {
    uint32_t command,parent,flags,icon;
    char label[64],shortcut[24]; // copied, UTF-8, no borrowed pointers
};
struct Panel {
    GdiRect rect;
    uint32_t parent,selected,first,shown,scroll;
};
struct State {
    GdiRect bounds;
    uint32_t count,depth,swallow;
    Entry entries[MaxItems];
    Panel panels[MaxDepth];
};
enum ResultFlag : uint32_t { Consumed=1, Redraw=2, Chosen=4, Dismissed=8 };
struct Result { uint32_t flags,command; };
struct Api {
    uint32_t abi,bytes;
    int (*open)(State*,GdiRect,int,int,const Item*,uint32_t);
    void (*draw)(const State*);
    Result (*step)(State*,const user::WindowEvent*);
    int (*dismiss)(State*);
};
inline bool valid(const Api* a) {
    return a && a->abi==Abi && a->bytes==sizeof(Api) && a->open && a->draw && a->step && a->dismiss;
}
inline Item standard(uint32_t command,bool enabled=true,uint32_t parent=Root) {
    const uint32_t f=enabled?0u:uint32_t(Disabled);
    switch(command) {
    case Copy:return {Copy,parent,f,CopyIcon,"Copy","Ctrl+C"};
    case Cut:return {Cut,parent,f,CutIcon,"Cut","Ctrl+X"};
    case Paste:return {Paste,parent,f,PasteIcon,"Paste","Ctrl+V"};
    case Open:return {Open,parent,f,OpenIcon,"Open","Enter"};
    case Rename:return {Rename,parent,f,RenameIcon,"Rename","F2"};
    case Delete:return {Delete,parent,f,DeleteIcon,"Delete","Del"};
    case Properties:return {Properties,parent,f,InfoIcon,"Properties",nullptr};
    case SelectAll:return {SelectAll,parent,f,NoIcon,"Select all","Ctrl+A"};
    default:return {};
    }
}
inline Item separator(uint32_t parent=Root){return {0,parent,Separator,NoIcon,nullptr,nullptr};}
inline Item submenu(uint32_t parent,const char* label,bool enabled=true){
    return {0,parent,uint32_t(Submenu)|(enabled?0u:uint32_t(Disabled)),NoIcon,label,nullptr};
}
// Compose independent command providers into one popup. A provider uses its
// own local parent indices; append atomically rebases them and rejects ID
// collisions. The GUI still validates and copies the final descriptors.
inline bool appendSection(Item* destination,unsigned capacity,unsigned& used,const Item* section,unsigned count){
    if(!destination||!section||capacity>MaxItems||used>capacity||count>capacity-used)return false;
    for(unsigned i=0;i<count;++i){const auto& v=section[i];
        if(v.parent!=Root&&(v.parent>=i||!(section[v.parent].flags&Submenu)))return false;
        if(v.flags&~uint32_t(Disabled|Separator|Submenu|Checked))return false;
        if(v.flags&(Separator|Submenu)){if(v.command||(v.flags&Separator&&v.flags&Submenu))return false;}
        else {if(!v.command||!v.label)return false;for(unsigned j=0;j<used;++j)if(destination[j].command==v.command)return false;for(unsigned j=0;j<i;++j)if(section[j].command==v.command)return false;}
    }
    for(unsigned i=0;i<count;++i){auto v=section[i];if(v.parent!=Root)v.parent+=used;destination[used+i]=v;}used+=count;return true;
}
// Adapter for document clients. They must explicitly dismiss on broker
// focus/geometry changes (including K_WINDOW_REFRESH) before repainting.
inline user::WindowEvent documentEvent(int key,const Pointer* p){
    user::WindowEvent e{};
    if(key==K_WINDOW_REFRESH)e.kind=user::WinInputReset;
    else if(key==K_POINTER && p){e.kind=user::WinPointer;e.x=p->x;e.y=p->y;e.buttons=p->buttons;e.pressed=p->pressed;}
    else if(key>=0){e.kind=user::WinKey;e.key=uint32_t(key);}
    else e.kind=user::WinClose;
    return e;
}
}
