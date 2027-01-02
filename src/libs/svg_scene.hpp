// Freestanding static SVG image profile. Inputs are bounded spans; no XML
// entities, external references, scripts, recursion or floating-point runtime.
#pragma once
#include "core/svg_probe.hpp"
#include "core/format_api.hpp"
#include "user/photo_decode.hpp"
namespace os::svg {
using format::Status;
constexpr int Unit=256, CoordLimit=32768*Unit;
constexpr unsigned FileLimit=256*1024, EdgeLimit=384, StrokeLimit=7680, Depth=12, ShapeLimit=256;
struct Point {int x,y;};
inline int absolute(int x){return x<0?-x:x;}
inline int bounded(int64_t x){return x>CoordLimit?CoordLimit:x<-CoordLimit?-CoordLimit:int(x);}
inline int product(int a,int b,int divisor){
    if(!divisor)return 0;
    const bool negative=(a<0)^(b<0)^(divisor<0);
    const uint64_t v=uint64_t(absolute(a))*unsigned(absolute(b))/unsigned(absolute(divisor));
    const int n=v>uint64_t(CoordLimit)?CoordLimit:int(v);
    return negative?-n:n;
}
inline bool digit(char c){return c>='0'&&c<='9';}
inline void comma(Span& s){s.ws();if(s.peek()==','){++s.p;s.ws();}}
inline bool number(Span& s,int& value){
    comma(s);bool neg=false;
    if(s.peek()=='+'||s.peek()=='-'){neg=s.peek()=='-';++s.p;}
    unsigned whole=0,fraction=0,div=1;bool any=false;
    while(digit(s.peek())){any=true;whole=whole*10+unsigned(*s.p++-'0');if(whole>32768)return false;}
    if(s.peek()=='.'){++s.p;while(digit(s.peek())){any=true;if(div<1000000){div*=10;fraction=fraction*10+unsigned(s.peek()-'0');}++s.p;}}
    if(!any)return false;
    unsigned q=whole*Unit+fraction*Unit/div;
    if(s.peek()=='e'||s.peek()=='E'){
        ++s.p;bool down=false;if(s.peek()=='+'||s.peek()=='-'){down=s.peek()=='-';++s.p;}
        if(!digit(s.peek()))return false;unsigned exp=0;
        while(digit(s.peek())){exp=exp*10+unsigned(*s.p++-'0');if(exp>6)return false;}
        while(exp--){if(!down&&q>CoordLimit/10)return false;q=down?q/10:q*10;}
    }
    if(q>CoordLimit)return false;value=neg?-int(q):int(q);return true;
}
inline bool length(Span s,int& v){if(!number(s,v))return false;s.ws();s.take("px");s.ws();return s.empty();}
inline bool list(Span s,int* values,unsigned n){for(unsigned i=0;i<n;++i)if(!number(s,values[i]))return false;s.ws();return s.empty();}
struct Attribute {Span name,value;};
struct Tag {
    Span name;Attribute attrs[32];unsigned count=0;bool close=false,empty=false;
    const Span* get(const char* name)const{for(unsigned i=0;i<count;++i)if(attrs[i].name.is(name))return &attrs[i].value;return nullptr;}
};
inline Span identifier(Span& s){Span n{s.p,s.p};while(!s.empty()&&nameChar(s.peek()))++s.p;n.end=s.p;return n;}
inline bool tag(Span& s,Tag& t){
    t={};if(!s.take("<"))return false;
    t.close=s.take("/");t.name=identifier(s);if(t.name.empty())return false;
    while(!s.empty()){
        const char* before=s.p;s.ws();
        if(s.take(">"))return true;
        if(!t.close&&s.take("/>")){t.empty=true;return true;}
        if(t.close||t.count==32||before==s.p)return false;
        auto key=identifier(s);if(key.empty())return false;
        for(unsigned i=0;i<t.count;++i)if(key.size()==t.attrs[i].name.size()&&!memcmp(key.p,t.attrs[i].name.p,key.size()))return false;
        s.ws();if(!s.take("="))return false;s.ws();
        const char quote=s.peek();if(quote!='"'&&quote!='\'')return false;++s.p;
        Span value{s.p,s.p};while(!s.empty()&&s.peek()!=quote){
            if(!s.peek()||s.peek()=='<'||s.peek()=='&')return false;++s.p;
        }
        if(s.empty())return false;value.end=s.p++;t.attrs[t.count++]={key,value};
    }
    return false;
}
struct View {int x=0,y=0,w=0,h=0;unsigned width=0,height=0;bool stretch=false;};
inline Status root(Span& s,Tag& t,View& v){
    if(!prologue(s)||!tag(s,t)||!t.name.is("svg")||t.close)return Status::Corrupt;
    if(const auto* ns=t.get("xmlns"))if(!ns->is("http://www.w3.org/2000/svg"))return Status::Unsupported;
    int w=0,h=0;
    if(const auto* box=t.get("viewBox")){
        int a[4];if(!list(*box,a,4)||a[2]<=0||a[3]<=0)return Status::Corrupt;
        v.x=a[0];v.y=a[1];v.w=a[2];v.h=a[3];w=v.w;h=v.h;
    }
    if(const auto* width=t.get("width")){if(!(v.w&&width->is("100%"))&&!length(*width,w))return Status::Unsupported;}
    if(const auto* height=t.get("height")){if(!(v.h&&height->is("100%"))&&!length(*height,h))return Status::Unsupported;}
    if(!v.w){if(!t.get("width"))w=300*Unit;if(!t.get("height"))h=150*Unit;}
    if(w<=0||h<=0)return Status::Corrupt;
    if(!v.w){v.w=w;v.h=h;}
    if(const auto* ar=t.get("preserveAspectRatio")){
        if(ar->is("none"))v.stretch=true;else if(!ar->is("xMidYMid")&&!ar->is("xMidYMid meet"))return Status::Unsupported;
    }
    v.width=unsigned(w+Unit-1)/Unit;v.height=unsigned(h+Unit-1)/Unit;
    return photo::dimensions(v.width,v.height)?Status::Ok:Status::Limit;
}
struct Paint {uint32_t fill=0,stroke=0x1000000u;int strokeWidth=Unit;unsigned fillAlpha=255,strokeAlpha=255,alpha=255;bool even=false;unsigned cap=0;};
constexpr uint32_t NoPaint=0x1000000u;
inline int hex(char c){return digit(c)?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
inline Span trim(Span s){s.ws();while(!s.empty()&&space(s.end[-1]))--s.end;return s;}
inline bool color(Span s,uint32_t& c){
    s=trim(s);if(s.take("#")){
        unsigned n=s.size();if(n!=3&&n!=6)return false;uint32_t v=0;
        while(!s.empty()){int x=hex(*s.p++);if(x<0)return false;v=(v<<4)|unsigned(x);}
        c=n==6?v:((v&0xf00)*17<<8)|((v&0xf0)*17<<4)|((v&15)*17);return true;
    }
    if(s.take("rgb(")){
        int a[3];for(int& x:a)if(!number(s,x)||x<0||x>255*Unit)return false;
        s.ws();if(!s.take(")")||!s.empty())return false;
        c=(uint32_t(a[0]/Unit)<<16)|(uint32_t(a[1]/Unit)<<8)|uint32_t(a[2]/Unit);return true;
    }
    struct Named{const char* name;uint32_t rgb;};
    static constexpr Named names[]={{"none",NoPaint},{"black",0},{"white",0xffffff},{"red",0xff0000},
        {"green",0x008000},{"blue",0x0000ff},{"yellow",0xffff00},{"orange",0xffa500},{"purple",0x800080},
        {"gray",0x808080},{"grey",0x808080},{"silver",0xc0c0c0},{"lime",0x00ff00},{"navy",0x000080},
        {"aqua",0x00ffff},{"cyan",0x00ffff},{"magenta",0xff00ff},{"fuchsia",0xff00ff},{"teal",0x008080},
        {"maroon",0x800000},{"olive",0x808000},{"currentColor",0},{"transparent",NoPaint}};
    for(auto n:names)if(s.is(n.name)){c=n.rgb;return true;}return false;
}
inline bool opacity(Span s,unsigned& out){
    int v;if(!number(s,v)||v<0||v>Unit)return false;s.ws();if(!s.empty())return false;out=unsigned(v)*255/Unit;return true;
}
inline int paintAttribute(Span k,Span v,Paint& p){
    if(k.is("fill"))return color(v,p.fill)?1:-1;
    if(k.is("stroke"))return color(v,p.stroke)?1:-1;
    if(k.is("stroke-width"))return length(v,p.strokeWidth)&&p.strokeWidth>=0?1:-1;
    if(k.is("fill-rule")){if(v.is("evenodd"))p.even=true;else if(v.is("nonzero"))p.even=false;else return -1;return 1;}
    if(k.is("opacity"))return opacity(v,p.alpha)?1:-1;
    if(k.is("fill-opacity"))return opacity(v,p.fillAlpha)?1:-1;
    if(k.is("stroke-opacity"))return opacity(v,p.strokeAlpha)?1:-1;
    // Round joins/caps are rendered by the compact stroke tessellator.
    if(k.is("stroke-linecap")){if(v.is("round"))p.cap=1;else if(v.is("square"))p.cap=2;else if(v.is("butt"))p.cap=0;else return -1;return 1;}
    if(k.is("stroke-linejoin"))return v.is("round")||v.is("bevel")||v.is("miter")?1:-1;
    return 0;
}
inline bool inlineStyle(Span s,Paint& p){
    while(!s.empty()){
        s.ws();if(s.empty())break;if(s.take(";"))continue;
        Span k{s.p,s.p};while(!s.empty()&&s.peek()!=':'&&s.peek()!=';')++s.p;k.end=s.p;
        if(!s.take(":"))return false;Span v{s.p,s.p};while(!s.empty()&&s.peek()!=';')++s.p;v.end=s.p;
        if(paintAttribute(trim(k),trim(v),p)!=1)return false;
    }
    return true;
}
struct Transform {int sx=Unit,sy=Unit,x=0,y=0;};
inline Point apply(Transform m,Point p){return {bounded(int64_t(product(p.x,m.sx,Unit))+m.x),bounded(int64_t(product(p.y,m.sy,Unit))+m.y)};}
inline bool transform(Span s,Transform& m){
    while(!s.empty()){
        comma(s);if(s.empty())break;
        bool translation=s.take("translate"),scale=false;if(!translation)scale=s.take("scale");
        if(!translation&&!scale)return false;s.ws();if(!s.take("("))return false;
        int a,b;if(!number(s,a))return false;s.ws();if(s.peek()==')')b=translation?0:a;else if(!number(s,b))return false;
        s.ws();if(!s.take(")"))return false;
        if(translation){const auto p=apply(m,{a,b});m.x=p.x;m.y=p.y;}
        else {m.sx=product(m.sx,a,Unit);m.sy=product(m.sy,b,Unit);if(!m.sx||!m.sy)return false;}
    }
    return true;
}
inline bool metadata(Span k){return k.is("id")||k.is("class")||k.is("version")||k.is("xmlns")||k.starts("xmlns:")||
    k.is("role")||k.starts("aria-")||k.starts("data-");}
inline bool presentation(const Tag& t,Paint& p,Transform& m){
    for(unsigned i=0;i<t.count;++i){auto a=t.attrs[i];if(paintAttribute(a.name,trim(a.value),p)<0)return false;}
    if(const auto* s=t.get("style"))if(!inlineStyle(*s,p))return false;
    if(const auto* v=t.get("transform"))if(!transform(*v,m))return false;
    return true;
}
inline bool attr(const Tag& t,const char* name,int& v,int def=0){
    const auto* p=t.get(name);if(!p){v=def;return true;}return length(*p,v);
}
}
