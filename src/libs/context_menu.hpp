#pragma once
#include "core/context_menu.hpp"

namespace os::menu::impl {
constexpr int Row=24, Space=8, Scroll=18, Border=1, MinWidth=112;
inline int min(int a,int b){return a<b?a:b;}
inline int max(int a,int b){return a>b?a:b;}
inline int clamp(int a,int lo,int hi){return max(lo,min(a,hi));}
inline bool box(GdiRect r){
    return r.x>=0 && r.y>=0 && r.x<=16384 && r.y<=16384 &&
        r.w>=MinWidth && r.h>=Row+2*Scroll+2*Border && r.w<=16384-r.x && r.h<=16384-r.y;
}
inline bool copy(char* out,uint32_t cap,const char* in,bool required){
    uint32_t i=0;if(in)for(;i<cap && in[i];++i){
        if(uint8_t(in[i])<32 || uint8_t(in[i])==127)return false;
        out[i]=in[i];
    }
    if(i==cap || (required && !i))return false;out[i]=0;return true;
}
inline uint32_t length(const char* s){uint32_t n=0;while(s[n])++n;return n;}
inline bool enabled(const Entry& e){return !(e.flags&(Disabled|Separator));}
inline int height(const Entry& e){return e.flags&Separator?Space:Row;}
inline uint32_t nth(const State& s,uint32_t parent,uint32_t ordinal) {
    for(uint32_t i=0;i<s.count;++i)if(s.entries[i].parent==parent && !ordinal--)return i;
    return None;
}
inline uint32_t count(const State& s,uint32_t parent){
    uint32_t n=0;for(uint32_t i=0;i<s.count;++i)if(s.entries[i].parent==parent)++n;return n;
}
inline uint32_t ordinal(const State& s,uint32_t parent,uint32_t item){
    uint32_t n=0;for(uint32_t i=0;i<s.count;++i)if(s.entries[i].parent==parent){
        if(i==item)return n;++n;
    }return None;
}
inline uint32_t nextEnabled(const State& s,uint32_t parent,uint32_t current,int direction){
    const uint32_t n=count(s,parent);if(!n)return None;
    uint32_t pos=ordinal(s,parent,current);
    if(pos==None)pos=direction>0?n-1:0;
    for(uint32_t i=0;i<n;++i){
        pos=direction>0?(pos+1)%n:(pos+n-1)%n;
        const uint32_t k=nth(s,parent,pos);if(enabled(s.entries[k]))return k;
    }return None;
}
inline int contentTop(const Panel& p){return p.rect.y+Border+(p.scroll?Scroll:0);}
inline int contentBottom(const Panel& p){return p.rect.y+p.rect.h-Border-(p.scroll?Scroll:0);}
inline void visible(const State& s,Panel& p){
    const uint32_t n=count(s,p.parent);
    p.first=p.first<n?p.first:n-1;
    p.shown=0;int y=contentTop(p);
    for(uint32_t j=p.first;j<n;++j){
        const int h=height(s.entries[nth(s,p.parent,j)]);
        if(y+h>contentBottom(p))break;
        y+=h;++p.shown;
    }
}
inline bool row(const State& s,const Panel& p,uint32_t index,GdiRect& r){
    int y=contentTop(p);
    for(uint32_t j=0;j<p.shown;++j){
        const uint32_t k=nth(s,p.parent,p.first+j);const int h=height(s.entries[k]);
        if(index==k){r={p.rect.x+Border,y,p.rect.w-2*Border,h};return true;}y+=h;
    }return false;
}
inline void reveal(const State& s,Panel& p){
    const uint32_t j=ordinal(s,p.parent,p.selected);
    if(j==None)return;
    if(j<p.first)p.first=j;
    visible(s,p);
    while(j>=p.first+p.shown && p.first<j){++p.first;visible(s,p);}
}
inline Panel panel(const State& s,uint32_t parent,int x,int y){
    Panel p{};p.parent=parent;p.selected=None;
    int w=184,h=2*Border;
    for(uint32_t i=0;i<s.count;++i)if(s.entries[i].parent==parent){
        const auto& e=s.entries[i];
        h+=height(e);w=max(w,42+int(length(e.label)+length(e.shortcut))*GUI_FONT_W);
    }
    w=min(w,s.bounds.w);p.scroll=h>s.bounds.h;h=min(h,s.bounds.h);
    p.rect={clamp(x,s.bounds.x,s.bounds.x+s.bounds.w-w),clamp(y,s.bounds.y,s.bounds.y+s.bounds.h-h),w,h};
    visible(s,p);return p;
}
inline bool sane(const State* s){
    return s && s->count && s->count<=MaxItems && s->depth && s->depth<=MaxDepth && box(s->bounds);
}
inline int dismiss(State* s){
    if(!s)return 0;const bool active=s->depth!=0;s->depth=0;s->swallow=0;return active;
}
inline int open(State* s,GdiRect bounds,int x,int y,const Item* items,uint32_t n){
    if(!s)return 0;
    *s={};
    if(!items || !n || n>MaxItems || !box(bounds))return 0;
    uint32_t depths[MaxItems]{};
    s->bounds=bounds;
    for(uint32_t i=0;i<n;++i){
        const auto& item=items[i];auto& e=s->entries[i];
        const bool sep=(item.flags&Separator)!=0,branch=(item.flags&Submenu)!=0;
        if((item.flags&~uint32_t(Disabled|Separator|Submenu|Checked)) || item.icon>InfoIcon ||
           (sep && item.flags!=Separator) || (branch && (item.flags&Checked)) ||
           (sep && item.icon) || ((sep||branch)?item.command!=0:
               !item.command || (item.command> SelectAll && item.command<Custom)))return 0;
        if(item.parent!=Root){
            if(item.parent>=i || !(s->entries[item.parent].flags&Submenu))return 0;
            depths[i]=depths[item.parent]+1;if(depths[i]>=MaxDepth)return 0;
        }
        if(!sep && !branch)for(uint32_t j=0;j<i;++j)if(s->entries[j].command==item.command)return 0;
        e.command=item.command;e.parent=item.parent;e.flags=item.flags;e.icon=item.icon;
        if(!copy(e.label,sizeof e.label,item.label,!sep) || !copy(e.shortcut,sizeof e.shortcut,item.shortcut,false))return 0;
    }
    s->count=n;
    for(uint32_t i=0;i<n;++i)if((s->entries[i].flags&Submenu) && !count(*s,i)){s->count=0;return 0;}
    s->panels[0]=panel(*s,Root,x,y);s->depth=1;return 1;
}
inline bool child(State& s,uint32_t level,uint32_t index){
    if(level+1>=MaxDepth || !(s.entries[index].flags&Submenu) || !enabled(s.entries[index]))return false;
    auto& parent=s.panels[level];GdiRect anchor{};
    if(!row(s,parent,index,anchor))return false;
    auto p=panel(s,index,parent.rect.x+parent.rect.w,anchor.y);
    if(parent.rect.x+parent.rect.w+p.rect.w>s.bounds.x+s.bounds.w)
        p.rect.x=clamp(parent.rect.x-p.rect.w,s.bounds.x,s.bounds.x+s.bounds.w-p.rect.w);
    s.panels[level+1]=p;s.depth=level+2;return true;
}
inline Result choose(State& s,uint32_t level,uint32_t i,uint32_t buttons){
    if(i==None || !enabled(s.entries[i]))return {Consumed,0};
    if(s.entries[i].flags&Submenu){
        if(child(s,level,i)){
            auto& p=s.panels[level+1];p.selected=nextEnabled(s,p.parent,None,1);reveal(s,p);
            return {Consumed|Redraw,0};
        }return {Consumed,0};
    }
    const auto command=s.entries[i].command;dismiss(&s);s.swallow=buttons;
    return {Consumed|Redraw|Chosen,command};
}
inline Result step(State* state,const user::WindowEvent* event){
    using namespace user;
    if(!state || !event)return {};
    auto& s=*state;const auto& e=*event;
    // The native broker represents Escape as a close request. It is
    // advisory until WindowClose is called; an open menu gets first refusal.
    if(s.depth && e.kind==WinClose && e.key==K_ESC){
        dismiss(&s);return {Consumed|Redraw|Dismissed,0};
    }
    // Never consume lifecycle events. Even a queue reset cannot leave a
    // popup or a pressed-button latch alive across focus/geometry changes.
    if(e.kind==WinClose || e.kind==WinResize || e.kind==WinMove || e.kind==WinInputReset || e.kind==WinFocus || e.kind==WinDismissPopup)
        return {dismiss(&s)?uint32_t(Redraw|Dismissed):0u,0};
    if(!s.depth){
        if(e.kind==WinPointer && s.swallow){s.swallow&=e.buttons;return {Consumed,0};}
        return {};
    }
    if(!sane(&s))return {dismiss(&s)?uint32_t(Redraw|Dismissed):0u,0};
    if(e.kind==WinKey){
        auto& p=s.panels[s.depth-1];
        switch(e.key){
        case K_ESC:dismiss(&s);return {Consumed|Redraw|Dismissed,0};
        case K_LEFT:
            if(s.depth>1){--s.depth;return {Consumed|Redraw,0};}return {Consumed,0};
        case K_RIGHT:
            if(p.selected!=None && (s.entries[p.selected].flags&Submenu))return choose(s,s.depth-1,p.selected,0);
            return {Consumed,0};
        case K_ENTER:return choose(s,s.depth-1,p.selected,0);
        case K_UP:case K_DOWN:case K_HOME:case K_END:case K_PAGEUP:case K_PAGEDOWN:{
            const int dir=e.key==K_UP || e.key==K_END || e.key==K_PAGEUP?-1:1;
            uint32_t pos=e.key==K_HOME || e.key==K_END?None:p.selected;
            unsigned times=e.key==K_PAGEUP || e.key==K_PAGEDOWN?p.shown:1;
            while(times--)pos=nextEnabled(s,p.parent,pos,dir);
            p.selected=pos;reveal(s,p);return {Consumed|Redraw,0};
        }
        default:return {Consumed,0};
        }
    }
    if(e.kind!=WinPointer)return {};
    if(e.pressed&2){dismiss(&s);s.swallow=e.buttons;return {Consumed|Redraw|Dismissed,0};}
    for(uint32_t level=s.depth;level;){
        --level;auto& p=s.panels[level];
        if(!p.rect.contains(e.x,e.y))continue;
        if(p.scroll && (e.y<contentTop(p) || e.y>=contentBottom(p))){
            if(!(e.pressed&1))return {Consumed,0};
            if(e.y<contentTop(p) && p.first)--p.first;
            else if(e.y>=contentBottom(p) && p.first+p.shown<count(s,p.parent))++p.first;
            else return {Consumed,0};
            visible(s,p);p.selected=None;s.depth=level+1;return {Consumed|Redraw,0};
        }
        for(uint32_t j=0;j<p.shown;++j){
            const uint32_t i=nth(s,p.parent,p.first+j);GdiRect r{};
            if(!row(s,p,i,r) || !r.contains(e.x,e.y))continue;
            const uint32_t sel=enabled(s.entries[i])?i:None;
            uint32_t flags=Consumed;
            if(p.selected!=sel){p.selected=sel;s.depth=level+1;flags|=Redraw;}
            if(e.pressed&1){auto result=choose(s,level,sel,e.buttons);result.flags|=flags;return result;}
            return {flags,0};
        }
        return {Consumed,0};
    }
    if(e.pressed){dismiss(&s);s.swallow=e.buttons;return {Consumed|Redraw|Dismissed,0};}
    return {Consumed,0};
}
inline void arrow(const OsGdi& g,int x,int y,int direction,unsigned ink){
    if(direction==0){g.line(x-2,y-4,x+2,y,ink);g.line(x+2,y,x-2,y+4,ink);}
    else {g.line(x-4,y+2*direction,x,y-2*direction,ink);g.line(x,y-2*direction,x+4,y+2*direction,ink);}
}
inline void icon(const OsGdi& g,int x,int y,uint32_t art,unsigned ink){
    switch(art){
    case CopyIcon:g.fill(x+2,y+1,9,11,ink);g.fill(x+4,y+3,5,7,0xf3f6f8);
        g.fill(x+6,y+5,9,11,ink);g.fill(x+8,y+7,5,7,0xf3f6f8);break;
    case CutIcon:g.line(x+3,y+3,x+13,y+13,ink);g.line(x+13,y+3,x+3,y+13,ink);
        g.fill(x+1,y+11,5,5,ink);g.fill(x+11,y+11,5,5,ink);break;
    case PasteIcon:g.fill(x+3,y+3,11,13,ink);g.fill(x+5,y+5,7,9,0xf3f6f8);g.fill(x+6,y+1,5,4,ink);break;
    case OpenIcon:g.fill(x+1,y+4,14,10,ink);g.fill(x+2,y+2,6,3,ink);g.fill(x+3,y+7,11,5,0xf3f6f8);break;
    case RenameIcon:g.line(x+3,y+13,x+13,y+3,ink);g.line(x+4,y+14,x+14,y+4,ink);break;
    case DeleteIcon:g.fill(x+4,y+5,9,10,ink);g.fill(x+3,y+3,11,2,ink);g.fill(x+6,y+1,5,2,ink);break;
    case InfoIcon:g.fill(x+7,y+2,3,3,ink);g.fill(x+7,y+7,3,8,ink);break;
    }
}
inline void draw(const State* state,const OsGdi& g){
    if(!sane(state))return;const auto& s=*state;
    for(uint32_t level=0;level<s.depth;++level){
        const auto& p=s.panels[level];const auto r=p.rect;
        g.paint(r,0x2a5368);g.paint({r.x+1,r.y+1,r.w-2,r.h-2},0xeef4f7);
        if(p.scroll){
            arrow(g,r.x+r.w/2,r.y+Border+Scroll/2,1,p.first?0x1c3140:0xa5b7c2);
            arrow(g,r.x+r.w/2,r.y+r.h-Border-Scroll/2,-1,p.first+p.shown<count(s,p.parent)?0x1c3140:0xa5b7c2);
        }
        for(uint32_t j=0;j<p.shown;++j){
            const auto i=nth(s,p.parent,p.first+j);const auto& e=s.entries[i];GdiRect b{};
            if(!row(s,p,i,b))continue;
            if(e.flags&Separator){g.fill(b.x+7,b.y+b.h/2,b.w-14,1,0xb7cad5);continue;}
            const bool sel=(i==p.selected && enabled(e));
            const auto ink=sel?0xffffff:enabled(e)?0x1c3140:0x8298a6;
            if(sel)g.paint(b,0x4d93af);
            if(e.flags&Checked){g.line(b.x+5,b.y+12,b.x+8,b.y+15,ink);g.line(b.x+8,b.y+15,b.x+16,b.y+7,ink);}
            else icon(g,b.x+4,b.y+(b.h-16)/2,e.icon,ink);
            const int shortcut=(e.flags&Submenu)?0:min(int(length(e.shortcut))*GUI_FONT_W,max(0,b.w-110));
            const int textWidth=b.w-30-shortcut-(shortcut?8:0);
            g.label(b.x+24,b.y+(b.h-GUI_FONT_H)/2,textWidth,ink,e.label);
            if(shortcut)g.label(b.x+b.w-shortcut-6,b.y+(b.h-GUI_FONT_H)/2,shortcut,ink,e.shortcut);
            if(e.flags&Submenu)arrow(g,b.x+b.w-9,b.y+b.h/2,0,ink);
        }
    }
}
}
