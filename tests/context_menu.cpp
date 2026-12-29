#include "core/user_gui.hpp"
#include "core/user_gdi.h"
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <vector>

#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"context_menu.cpp:%d %s\n",__LINE__,#x);std::exit(1);}}while(0)
using namespace os;
using namespace os::user;
namespace {
WindowEvent key(unsigned k){WindowEvent e{};e.kind=WinKey;e.key=k;return e;}
WindowEvent pointer(int x,int y,unsigned pressed=0,unsigned buttons=0){WindowEvent e{};e.kind=WinPointer;e.x=x;e.y=y;e.pressed=pressed;e.buttons=buttons;return e;}
}
void contextMenuTests(){
    UserGdi g{OS_USER_GDI_ABI,sizeof(UserGdi)};CHECK(gdi_main(nullptr,&g));
    UserGui gui{OS_USER_GUI_ABI,sizeof(UserGui)};CHECK(gui_main(&g.draw,nullptr,&gui) && userGuiValid(gui));
    const auto& api=*gui.contextMenu;
    // Old clients can still open GUI.LIB with exactly their previous table size.
    UserGui v1{},v2{};v1.abi=1;v1.bytes=offsetof(UserGui,fileDialog);
    v2.abi=2;v2.bytes=offsetof(UserGui,contextMenu);
    v1.fileDialog=gui.fileDialog;v1.contextMenu=gui.contextMenu;v2.contextMenu=gui.contextMenu;
    CHECK(gui_main(&g.draw,nullptr,&v1) && v1.abi==1 && v1.fileDialog==gui.fileDialog && v1.contextMenu==gui.contextMenu);
    CHECK(gui_main(&g.draw,nullptr,&v2) && v2.abi==2 && v2.fileDialog==gui.fileDialog && v2.contextMenu==gui.contextMenu);
    v2.bytes=sizeof(UserGui);CHECK(!gui_main(&g.draw,nullptr,&v2));
    constexpr GdiRect bounds{12,15,320,200};
    std::vector<uint32_t> pixels(352*240+2,0x112233);
    const GdiSurface surface{pixels.data()+1,340,240,352,352*240};
    CHECK(g.surface(&surface) && g.clip(bounds));
    menu::State s{},other{};
    menu::Item composed[menu::MaxItems]={menu::standard(menu::Copy)};unsigned used=1;
    const menu::Item extension[]={menu::submenu(menu::Root,"Extension"),{menu::Custom+98,0,0,menu::InfoIcon,"Provider action",nullptr}};
    CHECK(menu::appendSection(composed,menu::MaxItems,used,extension,2)&&used==3&&composed[2].parent==1);
    CHECK(!menu::appendSection(composed,menu::MaxItems,used,extension,2)&&used==3);
    CHECK(!menu::appendSection(composed,3,used,extension,2)&&used==3);
    CHECK(api.open(&s,bounds,20,20,composed,used));api.dismiss(&s);
    char title[]="Copy custom";
    const menu::Item rows[]={menu::standard(menu::Copy),menu::standard(menu::Cut,false),menu::separator(),
        menu::standard(menu::Paste),menu::submenu(menu::Root,"View"),
        {menu::Custom,4,0,menu::NoIcon,title,nullptr},menu::submenu(4,"More"),
        {menu::Custom+1,6,menu::Checked,menu::InfoIcon,"Test",nullptr}};
    auto send=[&](WindowEvent e){return api.step(&s,&e);};
    auto inside=[](GdiRect r,GdiRect b){return r.w>0 && r.h>0 && r.x>=b.x && r.y>=b.y && r.x+r.w<=b.x+b.w && r.y+r.h<=b.y+b.h;};
    CHECK(api.open(&s,bounds,99999,-500,rows,8)&&inside(s.panels[0].rect,bounds));
    CHECK(api.open(&other,bounds,12,15,rows,8));
    title[0]='X';CHECK(s.entries[5].label[0]=='C'); // independent label storage
    api.draw(&s);
    CHECK(pixels.front()==0x112233 && pixels.back()==0x112233);
    bool painted=false;
    for(int y=0;y<240;++y)for(int x=0;x<352;++x){
        const auto c=pixels[1+y*352+x];
        if(!s.panels[0].rect.contains(x,y))CHECK(c==0x112233);else painted|=c!=0x112233;
    }CHECK(painted);
    CHECK(send(key(K_DOWN)).flags&menu::Redraw);CHECK(s.panels[0].selected==0);
    CHECK(send(key(K_DOWN)).flags&menu::Redraw);CHECK(s.panels[0].selected==3); // skip disabled + separator
    CHECK(send(key(K_DOWN)).flags&menu::Redraw);CHECK(s.panels[0].selected==4);
    CHECK(send(key(K_RIGHT)).flags&menu::Redraw);CHECK(s.depth==2 && inside(s.panels[1].rect,bounds));
    CHECK(send(key(K_DOWN)).flags&menu::Redraw);CHECK(s.panels[1].selected==6);
    CHECK(send(key(K_RIGHT)).flags&menu::Redraw);CHECK(s.depth==3 && inside(s.panels[2].rect,bounds));
    CHECK(send(key(K_LEFT)).flags&menu::Redraw);CHECK(s.depth==2);
    CHECK(send(key(K_RIGHT)).flags&menu::Redraw);CHECK(s.depth==3);
    const auto chosen=send(key(K_ENTER));CHECK((chosen.flags&menu::Chosen) && chosen.command==menu::Custom+1 && !s.depth);
    CHECK(other.depth==1);
    CHECK(api.open(&s,bounds,12,15,rows,8));
    const auto p=s.panels[0].rect;
    CHECK(!(send(pointer(p.x+5,p.y+1+24+8,1,1)).flags&menu::Chosen) && s.depth==1);
    CHECK(!(send(pointer(p.x+5,p.y+1+48+3,1,1)).flags&menu::Chosen) && s.depth==1);
    const auto copied=send(pointer(p.x+5,p.y+10,1,1));CHECK(copied.command==menu::Copy && (copied.flags&menu::Chosen));
    CHECK(send(pointer(p.x+10,p.y+15,0,1)).flags==menu::Consumed);
    CHECK(send(pointer(p.x+10,p.y+15)).flags==menu::Consumed && !send(pointer(p.x+10,p.y+15)).flags);
    CHECK(api.open(&s,bounds,12,15,rows,8));
    CHECK((send(pointer(1,1,1,1)).flags&menu::Dismissed) && !s.depth);
    CHECK(send(pointer(1,1)).flags==menu::Consumed);
    for(auto kind:{WinFocus,WinMove,WinResize,WinInputReset,WinClose,WinDismissPopup}){
        CHECK(api.open(&s,bounds,12,15,rows,8));WindowEvent e{};e.kind=kind;e.info.focused=1;
        const auto r=send(e);CHECK(r.flags==(menu::Redraw|menu::Dismissed) && !r.command && !s.depth);
    }
    CHECK(api.open(&s,bounds,12,15,rows,8));CHECK(send(key(K_ESC)).flags==(menu::Consumed|menu::Redraw|menu::Dismissed));
    CHECK(api.open(&s,bounds,12,15,rows,8));WindowEvent esc{};esc.kind=WinClose;esc.key=K_ESC;
    CHECK(send(esc).flags==(menu::Consumed|menu::Redraw|menu::Dismissed) && !send(esc).flags);
    CHECK(api.open(&s,bounds,12,15,rows,8));CHECK(send(pointer(15,20,2,2)).flags&menu::Dismissed);
    CHECK(api.open(&s,bounds,12,15,rows,8));CHECK(api.dismiss(&s) && !api.dismiss(&s));
    // Large menus scroll without partially drawn or unselectable rows.
    menu::Item many[menu::MaxItems];
    for(unsigned i=0;i<menu::MaxItems;++i)many[i]={menu::Custom+i,menu::Root,i==30?uint32_t(menu::Disabled):0u,menu::NoIcon,"Item",""};
    CHECK(api.open(&s,{0,0,120,62},-1,1000,many,menu::MaxItems) && s.panels[0].scroll && s.panels[0].shown==1);
    CHECK(send(key(K_END)).flags&menu::Redraw);CHECK(s.panels[0].selected==31 && s.panels[0].first==31);
    CHECK(send(key(K_UP)).flags&menu::Redraw);CHECK(s.panels[0].selected==29);
    CHECK(send(key(K_HOME)).flags&menu::Redraw);CHECK(s.panels[0].first==0 && s.panels[0].selected==0);
    auto scroll=s.panels[0].rect;CHECK(send(pointer(scroll.x+50,scroll.y+scroll.h-5,1,1)).flags&menu::Redraw);
    CHECK(s.panels[0].first==1 && s.panels[0].selected==menu::None);
    CHECK(send(pointer(scroll.x+50,scroll.y+25,1,1)).command==menu::Custom+1);
    CHECK(!api.open(&s,bounds,0,0,many,menu::MaxItems+1) && !s.depth);
    CHECK(!api.open(&s,{0,0,-10,200},0,0,rows,8));
    CHECK(!api.open(&s,{16380,0,100,100},0,0,rows,8));
    menu::Item bad[]={menu::standard(menu::Copy),menu::standard(menu::Copy)};
    CHECK(!api.open(&s,bounds,0,0,bad,2));
    bad[1].parent=1;CHECK(!api.open(&s,bounds,0,0,bad,2));
    bad[0]=menu::submenu(menu::Root,"Empty");CHECK(!api.open(&s,bounds,0,0,bad,1));
    char overflow[65];std::fill_n(overflow,64,'a');overflow[64]=0;
    bad[0]={menu::Custom,menu::Root,0,0,overflow,nullptr};CHECK(!api.open(&s,bounds,0,0,bad,1));
    CHECK(menu::documentEvent(K_WINDOW_REFRESH,nullptr).kind==WinInputReset);
    std::puts("PASS Context Menu: ABI v1/v2/v3, independent state, bounded rendering, input routing, nested/scrollable menus, validation");
}
