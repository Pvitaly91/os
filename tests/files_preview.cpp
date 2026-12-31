#include "apps/files_preview.hpp"
#include "graphics/cyrillic_font.h"
#include <cstdio>
#include <cstdlib>

#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"files_preview.cpp:%d %s\n",__LINE__,#x);std::exit(1);}}while(0)
namespace {
constexpr unsigned pitch=357,height=280;
constexpr uint32_t guard=0xffffffff;
uint32_t surface[pitch*height];
os::preview::Result sample{};
GdiRect body{};
bool retained=true;
unsigned fills{},lines{};
char firstLine[48],secondLine[48];
void glyphs(int x,int y,unsigned,const char* value){
    const auto bytes=strlen(value);
    CHECK(body.contains(x,y) && body.contains(x+int(bytes)*GUI_FONT_W-1,y+GUI_FONT_H-1));
    CHECK(bytes<sizeof firstLine);
    if(lines<2)memcpy(lines?secondLine:firstLine,value,bytes+1);
    ++lines;
}
void pixel(int x,int y,int w,int h,unsigned color){
    CHECK(w==1 && h==1 && body.contains(x,y) && color<=0xffffffu);
    ++fills;
}
}
namespace os::app {
uint32_t* documentPixels(const GuiWindow&,GdiRect region,uint32_t& stride){
    CHECK(!memcmp(&region,&body,sizeof region));
    stride=pitch;
    return retained?surface+pitch+1:nullptr;
}
}
int main(){
    OsGdi g{};g.glyph=encode_cyrillic;g.text=glyphs;g.fill=pixel;
    os::app::files_preview::Panel panel{g,{107,82,196,198}};
    body=panel.content();
    // Exactly 19 glyphs fill the first row. CRLF should not add a blank
    // line after wrapping. A four-byte character occupies one fallback cell.
    const char text[]=u8"1234567890123Привіт\r\nЇєґ🙂";
    memcpy(sample.data,text,sizeof text);sample.bytes=sizeof text-1;
    CHECK(!panel.text(sample) && lines==2 && strlen(firstLine)==19 && strlen(secondLine)==4);
    CHECK(uint8_t(firstLine[13])==encode_cyrillic(0xd0,0x9f));
    CHECK(uint8_t(secondLine[0])==encode_cyrillic(0xd0,0x87) && secondLine[3]=='?');
    sample.truncated=1;CHECK(panel.text(sample));
    sample.truncated=0;sample.bytes=os::format::MaxText;
    memset(sample.data,'x',sample.bytes);CHECK(panel.text(sample));

    GuiWindow win{};
    sample.width=320;sample.height=240;sample.stride=320;
    memset(sample.data,255,sizeof sample.data);
    for(auto& c:surface)c=guard;
    panel.image(win,sample);
    // Fit a 4:3 thumbnail to the smaller body while preserving the padding
    // of a wider destination stride and every row outside the image.
    const int fit=body.h*4/3,left=1+(body.w-fit)/2;
    for(int y=0;y<int(height);++y)for(int x=0;x<int(pitch);++x){
        const bool in=y>0 && y<=body.h && x>=left && x<left+fit;
        CHECK(surface[y*pitch+x]==(in?0xffffffu:guard));
    }
    retained=false;
    panel.image(win,sample);CHECK(fills==80*60);
    sample.width=1;fills=0;
    panel.image(win,sample);CHECK(fills==60);
    sample.width=320;sample.height=1;fills=0;
    panel.image(win,sample);CHECK(fills==80);
    std::puts("PASS Files preview clipping, UTF-8, aspect ratio, XRGB, destination stride and direct mode");
}
