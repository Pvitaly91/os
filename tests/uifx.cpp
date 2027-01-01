#include "core/uifx.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define REQUIRE(expr) do { if(!(expr)){ std::fprintf(stderr,"uifx.cpp:%d %s\n",__LINE__,#expr); std::exit(1); } } while(0)

namespace {
constexpr unsigned Cell=9*14;

void coverage(const uint8_t* pixels,unsigned count){
    REQUIRE(pixels);
    bool clear=false,partial=false;
    for(unsigned i=0;i<count;++i){
        clear|=pixels[i]==0;
        partial|=pixels[i]!=0 && pixels[i]!=255;
    }
    REQUIRE(clear && partial);
}

void font(const UiFx& fx){
    const uint8_t blank[Cell]{};
    const auto fallback=fx.glyph('?');
    coverage(fallback,Cell);
    for(unsigned c=0;c<256;++c){
        const auto glyph=fx.glyph(c);
        REQUIRE(glyph);
        if(c==' ')REQUIRE(!std::memcmp(glyph,blank,Cell));
        else if((c>=33 && c<=126) || (c>=0x80 && c<=0xaf) || (c>=0xe0 && c<=0xfa)){
            coverage(glyph,Cell);
            REQUIRE(c=='?' || std::memcmp(glyph,fallback,Cell));
        }else REQUIRE(!std::memcmp(glyph,fallback,Cell));
    }
    REQUIRE(fx.glyph(256)==fallback && fx.glyph(UINT32_MAX)==fallback);
    // The dedicated slots for Ґ ґ Є є І і Ї ї must be distinguishable.
    for(unsigned c=0xf0;c<=0xf7;++c)
        for(unsigned other=0xf0;other<c;++other)
            REQUIRE(std::memcmp(fx.glyph(c),fx.glyph(other),Cell));
    // U+2019 must not retain ink from the fallback glyph below the apostrophe.
    REQUIRE(!std::memcmp(fx.glyph(0xfa)+7*9,blank,7*9));
}

void shapes(const UiFx& fx){
    for(unsigned size=22;size<=44;size+=22){
        REQUIRE(!fx.icon(UIFX_ICON_COUNT,size) && !fx.icon(UINT32_MAX,size));
        for(unsigned id=0;id<UIFX_ICON_COUNT;++id){
            const auto mask=fx.icon(id,size);
            coverage(mask,size*size);
            for(unsigned other=0;other<id;++other)
                REQUIRE(std::memcmp(mask,fx.icon(other,size),size*size));
        }
    }
    REQUIRE(!fx.icon(UIFX_FOLDER,0) && !fx.icon(UIFX_FOLDER,32));
    REQUIRE(fx.corner(0,0)==0 && fx.corner(4,4)==255);
    REQUIRE(fx.corner(5,4)==0 && fx.corner(4,5)==0);
    unsigned partial=0;
    for(unsigned y=0;y<5;++y)for(unsigned x=0;x<5;++x){
        const auto a=fx.corner(x,y);
        REQUIRE(a<=255 && a==fx.corner(y,x));
        if(x)REQUIRE(a>=fx.corner(x-1,y));
        partial+=a>0 && a<255;
    }
    REQUIRE(partial);
}

void easing(const UiFx& fx){
    REQUIRE(fx.ease(0,0)==255 && fx.ease(0,255)==0 && fx.ease(255,255)==255);
    REQUIRE(fx.ease(300,255)==255 && fx.ease(1,2)>128 && fx.ease(1,2)<255);
    for(unsigned i=1;i<=255;++i)
        REQUIRE(fx.ease(i,255)>=fx.ease(i-1,255) && fx.ease(i,255)<=255);
    REQUIRE(fx.ease(UINT32_MAX/2,UINT32_MAX)==fx.ease(1,2));
}
}

int main(){
    UiFx fx{OS_UIFX_ABI,sizeof(UiFx)};
    REQUIRE(!uifx_valid(&fx) && !uifx_main(nullptr));
    auto bad=fx;
    ++bad.abi;
    REQUIRE(!uifx_main(&bad));
    bad=fx;
    --bad.bytes;
    REQUIRE(!uifx_main(&bad));
    REQUIRE(uifx_main(&fx) && uifx_valid(&fx));
    bad=fx;
    bad.icon=nullptr;
    REQUIRE(!uifx_valid(&bad));
    font(fx);
    shapes(fx);
    easing(fx);
}
