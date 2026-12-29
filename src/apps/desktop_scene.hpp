#pragma once
#include "apps/desktop_items.hpp"
#include "apps/wallpaper.hpp"
#include "apps/app_icons.hpp"
#include "apps/file_icons.hpp"

namespace os::app::desktop {
inline unsigned vertical(const Layout& l){return unsigned((l.barY-(l.compact?6:16))/(l.compact?55:78));}
inline unsigned pageSize(const Layout& l){
    unsigned n=vertical(l)*unsigned((l.width-(l.compact?6:16))/(l.compact?84:96));
    return n>16?16:n?n:1;
}
inline Rect itemRect(const Layout& l,unsigned i){
    const unsigned rows=vertical(l)?vertical(l):1;
    Rect b=l.icon(int(i%rows));b.x+=int(i/rows)*(l.compact?84:96);return b;
}
inline int appIcon(os::module::Id id){
    return icons::index(id);
}
inline void picture(const Display& d,Rect b,const Item& item){
    const bool large=b.h>=66;
    const int size=large?44:28,x=b.x+(b.w-size)/2,y=b.y+1;
    icons::drawFileIcon(d.fill,x,y,item.icon,size,item.link);
}
inline void itemLabel(const Item& a,char (&out)[32],unsigned cap){
    if(a.id!=os::module::Id{} && (same(a.name,"FILES.LNK") || same(a.name,"EDITOR.LNK") || same(a.name,"SETTINGS.LNK"))){
        const int i=appIcon(a.id);if(i>=0){memcpy(out,label(i),strlen(label(i))+1);return;}
    }
    size_t len=strlen(a.name);if(a.link)len-=4;
    // Preserve complete UTF-8 characters at the clipping boundary.
    unsigned i=0,glyphs=0;
    while(i<len && glyphs<cap && i+4<sizeof out){
        const unsigned char ch=a.name[i];unsigned n=ch<128?1:ch<224?2:ch<240?3:4;
        if(i+n>len)break;
        memcpy(out+i,a.name+i,n);i+=n;++glyphs;
    }
    out[i]=0;
}
inline void itemLabels(const Display& d,const Layout& l,unsigned accent,const Items& list){
    for(unsigned i=0;i<pageSize(l) && list.top+i<list.count;++i){
        const auto& item=list.rows[i];Rect b=itemRect(l,i);
        const bool focus=list.explicitSelection?(list.selectionMask&(1u<<i))!=0:list.top+i==list.cursor;
        int y=b.y+(l.compact?30:46);
        char label[32];itemLabel(item,label,unsigned((b.w-4)/GUI_FONT_W));
        int width=0;for(const unsigned char* p=reinterpret_cast<const unsigned char*>(label);*p;++p)if((*p&0xc0)!=0x80)width+=GUI_FONT_W;
        d.fill(b.x+1,y,b.w-2,18,focus?color(accent):0x11213b);
        d.text(b.x+(b.w-width)/2,y+2,focus?0x071a2c:0xffffff,label);
    }
}
inline void scene(const Display& d,const Layout& l,unsigned accent,const Items& list){
    wallpaper(d,l);
    if(list.error==Error::ok){
        for(unsigned i=0;i<pageSize(l) && list.top+i<list.count;++i)picture(d,itemRect(l,i),list.rows[i]);
    }
    if(list.error!=Error::ok || !list.count)d.text(8,8,0xffffff,list.error!=Error::ok?"Desktop unavailable":"Empty desktop - F7 Folder");
    itemLabels(d,l,accent,list);
}
}
