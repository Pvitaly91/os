#pragma once
#include "apps/desktop.hpp"
#ifdef OS_KERNEL_GUI
#pragma section(".data",read,write)
#endif

namespace os::app::desktop {
// A small procedural wallpaper. Only fill() is needed, even on indexed VGA.
// No screen-sized intermediate allocation or per-frame background work.
inline unsigned blend(unsigned a,unsigned b,int t,int length) {
    unsigned result=0;
    for (int shift=0;shift<=16;shift+=8) {
        int first=(a>>shift)&255, last=(b>>shift)&255;
        result|=unsigned(first+(last-first)*t/length)<<shift;
    }
    return result;
}
#ifdef _MSC_VER
__declspec(noinline)
#endif
inline unsigned noise(unsigned n) {
    n=(n^(n>>13))*0x45d9f3bu;
    return n^(n>>16);
}
template<class Painter>
inline void wallpaper(const Painter& d,const Layout& l) {
    auto fill=d.fill;
    const int w=l.width,h=l.barY,shore=h*63/100,light=w*68/100,r=h/14;
    const int sky=h*36/100;
    for (int y=0;y<shore;++y)
        fill(0,y,w,1,y<sky ? blend(0x0c1b3d,0x686997,y,sky) :
                             blend(0x686997,0xffb08a,y-sky,shore-sky));
    for (int i=1;i<w/6;++i) {
        unsigned seed=noise(i);
        int x=seed%w,y=(seed>>16)%(sky*4/5);
        fill(x,y,1,1,blend(0xf5f5ff,0x5a6499,i%8,8));
        if (i%27==0) {
            fill(x-1,y,3,1,0xb6c3ea);
            fill(x,y-2,1,5,0xb6c3ea);
        }
    }
    int span=0;
    for (int j=-r;j<=r;++j) {
        while ((span+1)*(span+1)+j*j<=r*r) ++span;
        while (span*span+j*j>r*r) --span;
        fill(light-span,h*43/100+j,span*2+1,1,blend(0xfff7d2,0xffcb97,j+r,2*r));
    }
    for (int i=0;i<18;++i) {
        unsigned seed=noise(812+i);
        int y=sky+int(seed%unsigned(shore-sky));
        int tip=(seed>>12)%w,length=w/30+int(seed%unsigned(w/6));
        if (tip<=light+r && tip+length>=light-r && y<h/2) continue;
        fill(tip,y,length,1,
             blend(0x9883aa,0xffc89b,y-sky,shore-sky));
    }
    // Ridgelines across the lake, in thousandths of the usable screen height.
    #ifdef OS_KERNEL_GUI
    __declspec(allocate(".data"))
    #endif
    static const uint8_t ridge[][21]={
        {120,188,150,97,180,161,102,34,126,155,217,165,201,230,239,190,149,177,95,61,130},
        {124,68,42,124,165,130,175,154,133,171,200,222,195,236,211,203,164,144,155,105,88},
        {45,100,120,139,120,174,160,172,203,181,194,209,216,212,206,187,174,161,133,92,80}
    };
    static const unsigned colors[]={0x956e89,0x5b527b,0x373f69};
    for (int x=0;x<w;++x) {
        int u=x*20/w,v=x*20%w;
        int bottom=shore;
        for (int layer=2;layer>=0;--layer) {
            const auto* a=ridge[layer]+u;
            int height=300+layer*50+a[0]+(a[1]-a[0])*v/w;
            int stone=int(noise(x/3+117*layer)%7)-3;
            int y=(height+stone+int(noise(x/9+47*layer)%13)-6)*h/1000;
            if (y<bottom) {
                fill(x,y,1,bottom-y,colors[layer]);
                bottom=y;
            }
        }
    }
    for (int y=shore;y<h;++y) {
        int depth=h-shore,t=y-shore;
        unsigned water=t<=depth*3/4 ? blend(0xc18291,0x162e55,t,depth*3/4) :
                                        blend(0x162e55,0x0a1b37,t-depth*3/4,depth-depth*3/4);
        fill(0,y,w,1,water);
        unsigned seed=noise(y);
        for (int j=0;j<4;++j) {
            seed=noise(seed);
            fill(seed%w,y,1+int((seed>>16)%(w/12)),1,blend(water,0xa1a7cf,1,5));
        }
        if (seed%5 && t<depth*4/5) {
            int half=r*(depth-t)/depth;
            int offset=int(seed%(2*r))-r;
            fill(light+offset-half,y,half*2,1,blend(0xffdc9a,water,t,depth*4/5));
        }
    }
    // Near slopes and a fringe of spruce trees.
    for (int side=0;side<2;++side) {
        int reach=side ? w*32/100 : w*57/100;
        for (int x=0;x<reach;++x) {
            int dx=side ? w-1-x : x;
            int t=x*1000/reach;
            int slope=(side ? 540 : 586)+t/3+t*t/7000;
            int y=h*slope/1000;
            y-=int(noise(x/7)%unsigned(h/60));
            fill(dx,y,1,h-y,0x0b1b35);
            if (x%4) continue;
            int size=(4+int(noise(x+12)%16))*h/100*(reach-x)/reach;
            if (!l.compact) size+=int(noise(x+9)%9);
            for (int j=0;j<size;++j) {
                int branches=j/8+(j%(size/4+1))/4;
                fill(dx-branches,y-size+j,branches*2+1,1,0x0b1b35);
            }
        }
    }
}
}
