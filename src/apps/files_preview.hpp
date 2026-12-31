#pragma once
#include "apps/document_api.hpp"
#include "apps/ui_theme.hpp"
#include "core/preview_protocol.hpp"

namespace os::app::files_preview {
inline const char* explain(format::Status s){
    using format::Status;
    switch(s){
    case Status::Ok:return "Ready";
    case Status::Unknown:return "Unknown format";
    case Status::Unsupported:return "Unsupported variant";
    case Status::Corrupt:return "Damaged file";
    case Status::Limit:return "Preview limit";
    case Status::NoMemory:return "Not enough memory";
    case Status::Stale:return "File changed";
    case Status::Cancelled:return "Preview cancelled";
    case Status::Io:return "Cannot read file";
    case Status::Missing:return "Service unavailable";
    case Status::Incompatible:return "Incompatible format";
    default:return "Invalid preview";
    }
}

// Render only validated, client-owned data. No file access, associations,
// launching or decoder calls are needed for a repaint or resize.
struct Panel {
    const OsGdi& g;
    GdiRect r;
    int bottom()const{return r.y+r.h;}
    GdiRect content()const{return {r.x+9,r.y+54,r.w-18,r.h-104};}
    void line(int y,const char* s,unsigned ink=theme::TextMuted)const{
        g.label(r.x+9,y,r.w-18,ink,s);
    }
    void begin(const char* title,const char* kind)const{
        g.paint(r,theme::InputBg);
        theme::gradientV(g.fill,r.x,r.y,r.w,22,theme::PanelBg,theme::HeaderBg);
        theme::outline(g.fill,r.x,r.y,r.w,r.h,theme::HeaderLine);
        theme::hline(g.fill,r.x+1,r.y+21,r.w-2,theme::HeaderLine);
        g.text(r.x+9,r.y+4,theme::TextPrimary,"Preview");
        if(kind){
            int x=r.x+r.w-9-int(strlen(kind))*GUI_FONT_W;
            if(x<r.x+86)x=r.x+86;
            g.caption(x,r.y+4,r.x+r.w-9-x,theme::SelectedNavBorder,kind);
        }
        if(title)line(r.y+30,title,theme::TextPrimary);
        theme::hline(g.fill,r.x+9,r.y+48,r.w-18,theme::PanelBg);
    }
    void message(const char* s,unsigned ink=theme::TextMuted)const{
        const auto body=content();
        line(body.y+(body.h-GUI_FONT_H)/2,s,ink);
    }
    // The fixed font supports ASCII and Cyrillic. Unsupported code points
    // occupy one fallback cell. CRLF and a hard wrap at EOL advance once.
    bool text(const preview::Result& result)const{
        const auto body=content();
        const auto* data=result.data;
        uint32_t pos=0;
        for(int y=body.y;y+GUI_FONT_H<=body.y+body.h && pos<result.bytes;y+=GUI_FONT_H+3){
            char row[48];
            int n=0;
            while(pos<result.bytes && n<body.w/GUI_FONT_W && n<int(sizeof row)-1){
                const uint8_t c=data[pos];
                if(c=='\r' || c=='\n')break;
                ++pos;
                if(c<128){row[n++]=c>=32 && c<127?char(c):' ';continue;}
                const auto glyph=pos<result.bytes?g.glyph(c,data[pos]):0;
                row[n++]=glyph?char(glyph):'?';
                while(pos<result.bytes && (data[pos]&0xc0)==0x80)++pos;
            }
            if(pos<result.bytes && data[pos]=='\r')++pos;
            if(pos<result.bytes && data[pos]=='\n')++pos;
            row[n]=0;g.text(body.x,y,theme::TextPrimary,row);
        }
        return pos<result.bytes || result.truncated;
    }
    void image(const GuiWindow& w,const preview::Result& result)const{
        const auto body=content();
        uint32_t stride=0;
        auto* surface=documentPixels(w,body,stride);
        // Bound the number of legacy DocFill calls if a retained surface
        // could not be acquired. A normal redraw writes the local lease.
        const int maxW=!surface && body.w>80?80:body.w;
        const int maxH=!surface && body.h>60?60:body.h;
        const int sw=int(result.width),sh=int(result.height);
        int width=sw,height=sh;
        if(width>maxW){width=maxW;height=sh*width/sw;}
        if(height>maxH){height=maxH;width=sw*height/sh;}
        if(!width)width=1;
        if(!height)height=1;
        const int left=(body.w-width)/2,top=(body.h-height)/2;
        const auto* src=reinterpret_cast<const uint32_t*>(result.data);
        for(int y=0;y<height;++y){
            const auto* row=src+(y*sh/height)*result.stride;
            for(int x=0;x<width;++x){
                const auto color=row[x*sw/width]&0xffffffu;
                if(surface)surface[(top+y)*stride+left+x]=color;
                else g.fill(body.x+left+x,body.y+top+y,1,1,color);
            }
        }
    }
};
}
