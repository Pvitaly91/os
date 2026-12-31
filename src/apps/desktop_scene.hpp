#pragma once
#include "apps/desktop_items.hpp"
#include "apps/wallpaper.hpp"
#include "apps/app_icons.hpp"
#include "apps/file_icons.hpp"
#include "apps/ui_theme.hpp"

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
        const int tx=b.x+(b.w-width)/2,ty=y+2;
        if(focus){
            theme::pillBox(d.fill,b.x+1,y,b.w-2,18,theme::DesktopSelBg,theme::DesktopSelHi);
            d.text(tx,ty,theme::SelectedText,label);
        }else{
            // Clean shadowed white label directly over the twilight wallpaper.
            d.text(tx+1,ty+1,theme::DesktopShadow,label);
            d.text(tx,ty,0xf6fafd,label);
        }
    }
}
// Transparent labels cannot erase an old selection by drawing new text alone.
// Restore the wallpaper only in the label rectangles before repainting them;
// the compositor keeps all client windows and the taskbar unchanged.
inline void refreshLabels(const Display& d,const Layout& l,unsigned accent,const Items& list){
    Rect regions[16]{};unsigned count=0;
    for(unsigned i=0;i<pageSize(l)&&list.top+i<list.count;++i){
        const auto b=itemRect(l,i);const int y=b.y+(l.compact?30:46);
        regions[count++]={b.x,y,b.w,20};
    }
    if(!count)return;
    auto clip=[&](int x,int y,int w,int h,unsigned rgb){
        if(w<=0||h<=0)return;
        for(unsigned i=0;i<count;++i){
            const auto r=regions[i];
            const int left=x>r.x?x:r.x,top=y>r.y?y:r.y;
            const int right=x+w<r.x+r.w?x+w:r.x+r.w,bottom=y+h<r.y+r.h?y+h:r.y+r.h;
            if(right>left&&bottom>top)d.fill(left,top,right-left,bottom-top,rgb);
        }
    };
    struct ClippedPainter {decltype(clip)& fill;};
    wallpaper(ClippedPainter{clip},l);
    itemLabels(d,l,accent,list);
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
