#pragma once
#include "apps/desktop.hpp"
#include "apps/ui_theme.hpp"
#ifdef OS_KERNEL_GUI
#pragma section(".data",read,write)
#endif

namespace os::app::desktop {
// Procedural twilight lake & pine silhouette wallpaper matching the dusk theme.
// Only fill() is needed, even on indexed VGA; zero intermediate allocations.
inline unsigned blend(unsigned a,unsigned b,int t,int length) {
    if(length<=0)return a;
    if(t<=0)return a;
    if(t>=length)return b;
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
// Share the same rasterizer between full paints and selection-only refreshes.
// The optional clip list contains the small strips underneath desktop labels.
struct WallpaperPaint {
    void (*draw)(int,int,int,int,unsigned);
    const Rect* clips;
    unsigned count;
    void operator()(int x,int y,int w,int h,unsigned rgb) const {
        if(!count){draw(x,y,w,h,rgb);return;}
        if(w<=0||h<=0)return;
        for(unsigned i=0;i<count;++i){
            const auto r=clips[i];
            const int left=x>r.x?x:r.x,top=y>r.y?y:r.y;
            const int right=x+w<r.x+r.w?x+w:r.x+r.w,bottom=y+h<r.y+r.h?y+h:r.y+r.h;
            if(right>left&&bottom>top)draw(left,top,right-left,bottom-top,rgb);
        }
    }
};

// A clear evening over the lake. All detail is seeded by screen coordinates
// so a partial repaint matches the original sky, shoreline and water exactly.
inline void auroraLake(const WallpaperPaint& fill,const Layout& l) {
    const int w=l.width,h=l.barY,shore=h*63/100,sun=w*68/100;
    const int dusk=h*35/100,rose=h/2,sunset=h*55/100;
    for(int y=0;y<shore;++y){
        unsigned c=y<dusk?blend(0x0f1c3c,0x6a739c,y,dusk):
                   y<rose?blend(0x6a739c,0xc294a3,y-dusk,rose-dusk):
                          blend(0xc294a3,0xffc39a,y-rose,shore-rose);
        fill(0,y,w,1,c);
        // A gentle amber halo, mostly hidden below the ridge at the horizon.
        const int dy=y<sunset?sunset-y:y-sunset,radius=h/7;
        if(dy<radius){
            const int strength=64-dy*dy*64/(radius*radius);
            const unsigned warm=blend(c,0xffc686,strength,96);
            for(int i=1;i<=32;++i){
                const int width=(w/4)*(33-i)/32;
                fill(sun-width,y,2*width,1,blend(c,warm,i*i*(96-2*i),32768));
            }
        }
    }
    const int radius=h/38;
    for(int dy=0,dx=radius;dy<=radius;++dy){
        while(dx*dx+dy*dy>radius*radius)--dx;
        fill(sun-dx,sunset-dy,dx*2+1,1,blend(0xffdfac,0xffedca,radius+dy,2*radius));
        if(dy)fill(sun-dx,sunset+dy,dx*2+1,1,blend(0xffdfac,0xffedca,radius-dy,2*radius));
    }
    for(int i=1;i<=w/5;++i){
        const unsigned seed=noise(unsigned(i)*1117u);
        const int x=int(seed%unsigned(w)),y=int((seed>>16)%unsigned(dusk));
        unsigned c=blend(0xf7fbff,blend(0x0f1c3c,0x6a739c,y,dusk),i%6+1,7);
        if(!l.compact && i%41==0){
            fill(x-1,y,3,1,c);fill(x,y-2,1,5,c);c=0xf8faff;
        }
        fill(x,y,1,1,c);
    }
    // Three layers recede towards an opening on the far shore. Sample the
    // profile in pixels so even the small VGA modes keep the narrow tree line.
#ifdef OS_KERNEL_GUI
    __declspec(allocate(".data"))
#endif
    static const uint8_t ridges[][17]={
        {82,85,75,90,93,98,95,100,105,101,112,118,114,98,103,91,76},
        {94,90,99,96,105,102,108,116,114,121,120,123,116,115,111,94,98},
        {101,106,104,114,112,119,116,122,123,126,125,127,124,118,113,101,103}
    };
    for(int x=0;x<w;++x){
        int bottom=shore;
        const int cell=x*16/w,local=x*16%w;
        for(int k=2;k>=0;--k){
            const auto a=ridges[k]+cell;
            const int base=(256*a[0]+256*(a[1]-a[0])*local/w)*h/(256*200);
            const int jitter=int(noise(unsigned(x/3+k*353))%9)+int(noise(unsigned(x+k*19))%5);
            int y=base-jitter*h/1000;
            if(y>=bottom)continue;
            fill(x,y,1,bottom-y,k==0?0x796988:k==1?0x504e78:0x353e65);
            bottom=y;
        }
    }
    // Fine, mostly low-contrast ripples over a continuous pink-to-ink gradient.
    // Broken copper strokes narrow as the reflection fades into the deep water.
    const int depth=h-shore;
    for(int t=0;t<depth;++t){
        const int y=shore+t,mid=depth*52/100;
        const unsigned c=t<mid?blend(0xc17f90,0x444466,t,mid):
                                blend(0x444466,0x102745,t-mid,depth-mid);
        fill(0,y,w,1,c);
        unsigned seed=noise(unsigned(y*931+27));
        for(int i=0;i<(l.compact?3:7);++i){
            seed=noise(seed+37);
            const int x=int(seed%unsigned(w)),span=w/100+int((seed>>16)%unsigned(w/13));
            const unsigned ripple=blend(c,(i&1)?0x151931:0xcbd0e9,1,9+int(seed%11));
            fill(x,y,span,1,ripple);
        }
        if(seed%7<2)continue;
        const int spread=w/12-t*(w/20)/depth;
        const unsigned glint=blend(0xffdb9c,c,t+int(seed%unsigned(depth/3)),depth);
        for(int i=0;i<3;++i){
            seed=noise(seed+11);
            const int x=sun-spread+int(seed%unsigned(spread*2));
            const int span=1+int((seed>>16)%unsigned(spread));
            fill(x-span/2,y,span,1,i==0?glint:blend(c,glint,1,2));
        }
    }
    // Sloped banks, each with a broken canopy of tapered, irregular firs.
    // Draw in short horizontal runs: no intermediate bitmap or per-pixel path.
    for(int side=0;side<2;++side){
        const int reach=w*(side?34:52)/100;
        const int step=h/64+1;
        const auto bank=[&](int t){return h*((side?555:570)+t/3+t*t/6200)/1000;};
        const unsigned ink=0x0b1b34;
        for(int i=0;i<reach;++i){
            const int y=bank(i*1000/reach)-int(noise(unsigned(i/2+side*337))%5);
            if(y<h)fill(side?w-1-i:i,y,1,h-y,ink);
        }
        for(int i=0;i<reach;i+=step){
            const unsigned seed=noise(unsigned(i+side*113+37));
            const int x=side?w-1-i:i,t=i*1000/reach;
            const int base=bank(t);
            const int size=h*(95+int(seed%105))/1000*(1100-t)/1000;
            const int start=base-size;
            for(int j=0;j<size;++j){
                const int y=start+j;
                if(y>=h)break;
                const int tier=(j*9)%size;
                const int branch=j<4?0:j/10+tier/22+int(noise(seed+unsigned(j/2))%3);
                fill(x-branch,y,2*branch+1,1,ink);
            }
        }
    }
}
inline void wallpaperScene(const WallpaperPaint& fill,const Layout& l) {
    if(theme::aurora()){auroraLake(fill,l);return;}
    const int w=l.width,h=l.barY;
    const int shore=h*62/100;
    const int midSky=h*27/100;
    const int lowSky=h*47/100;
    const int glowX=w*56/100;

    // 1. Seamless multi-stop dusk sky: deep slate indigo -> lavender -> dusty rose -> peach glow
    for (int y=0;y<shore;++y) {
        unsigned c;
        if (y<midSky) c=blend(0x1a2240,0x43446c,y,midSky);
        else if (y<lowSky) c=blend(0x43446c,0x91718e,y-midSky,lowSky-midSky);
        else c=blend(0x91718e,0xe8ab9a,y-lowSky,shore-lowSky);
        fill(0,y,w,1,c);
    }

    // 2. Soft feathered horizon afterglow (10 concentric bands -> no hard triangle seam)
    const int glowTop=midSky+h/14;
    const int glowH=shore-glowTop;
    for (int y=glowTop;y<shore;++y) {
        if (y<0) continue;
        const int t=y-glowTop;
        const unsigned base=y<lowSky ? blend(0x43446c,0x91718e,y-midSky,lowSky-midSky)
                                     : blend(0x91718e,0xe8ab9a,y-lowSky,shore-lowSky);
        const unsigned peak=blend(base,0xf5c8a4,t,glowH>0?glowH*2:1);
        const int maxHalf=w*48/100;
        for (int b=1;b<=8;++b) {
            const int half=maxHalf*(9-b)/8;
            fill(glowX-half,y,half*2,1,blend(base,peak,b,8));
        }
    }

    // 3. Crisp stars in the upper twilight sky
    for (int i=1;i<w/5;++i) {
        unsigned seed=noise(i*17+3);
        int x=int(seed%unsigned(w));
        int y=int((seed>>16)%unsigned(midSky>1?midSky:1));
        unsigned star=blend(0xf4f7ff,0x6e78a6,i%7,7);
        fill(x,y,1,1,star);
        if (i%29==0 && !l.compact) {
            fill(x-1,y,3,1,0xb9c6e6);
            fill(x,y-1,1,3,0xb9c6e6);
        }
    }

    // 4. Subtle pastel cloud wisps near the lower sky
    for (int i=0;i<22;++i) {
        unsigned seed=noise(911+i*31);
        int y=midSky+int(seed%unsigned(shore-midSky>1?shore-midSky:1));
        int length=w/16+int((seed>>8)%unsigned(w/6>1?w/6:1));
        int x=int((seed>>16)%unsigned(w))-length/3;
        unsigned base=y<lowSky ? blend(0x43446c,0x91718e,y-midSky,lowSky-midSky)
                               : blend(0x91718e,0xe8ab9a,y-lowSky,shore-lowSky);
        unsigned c=blend(base,0xf3c9ad,2,5);
        fill(x,y,length,1,c);
        if (!l.compact) fill(x+length/5,y+1,length*3/5,1,blend(base,c,1,2));
    }

    // 5. Distant hazy mountain/ridge lines across the horizon
    #ifdef OS_KERNEL_GUI
    __declspec(allocate(".data"))
    #endif
    static const uint8_t ridge[][21]={
        {125,162,140,110,152,144,104,78,96,124,158,136,142,166,184,152,128,144,114,90,126},
        {90,68,54,84,110,96,118,104,88,112,134,148,132,156,140,130,108,100,104,76,66},
        {34,62,74,86,68,98,92,86,112,98,108,120,116,124,112,100,88,80,66,50,42}
    };
    static const unsigned ridgeColors[]={0x6b567a,0x454167,0x293052};
    for (int x=0;x<w;++x) {
        int u=x*20/w,v=x*20%w;
        int bottom=shore;
        for (int layer=2;layer>=0;--layer) {
            const auto* a=ridge[layer]+u;
            int height=390+layer*48+a[0]+(a[1]-a[0])*v/w;
            int bump=int(noise(unsigned(x/4+117*layer))%7)-3;
            int y=(height+bump)*h/1000;
            if (y<bottom) {
                fill(x,y,1,bottom-y,ridgeColors[layer]);
                bottom=y;
            }
        }
    }

    // 6. Mirror lake with smooth feathered central peach reflection & horizontal ripples
    const int depth=h-shore;
    for (int y=shore;y<h;++y) {
        int t=y-shore;
        unsigned edge=t<depth/2 ? blend(0x4b426b,0x283156,t,depth/2)
                                : blend(0x283156,0x141d38,t-depth/2,depth-depth/2);
        unsigned center=t<depth*2/3 ? blend(0xf0b89d,0xad748d,t,depth*2/3)
                                    : blend(0xad748d,0x3f3e66,t-depth*2/3,depth-depth*2/3);
        fill(0,y,w,1,edge);
        // 12 soft feathered reflection bands -> smooth natural glow across the water
        int maxSpan=w*52/100-t*w*10/100/(depth>0?depth:1);
        if (maxSpan<w/4) maxSpan=w/4;
        for (int band=1;band<=12;++band) {
            int half=maxSpan*(13-band)/12;
            fill(glowX-half,y,half*2,1,blend(edge,center,band,12));
        }
        // Subtle horizontal lake ripples
        unsigned seed=noise(unsigned(y*13+7));
        const int ripples=l.compact?3:5;
        for (int j=0;j<ripples;++j) {
            seed=noise(seed);
            int rx=int(seed%unsigned(w));
            int rw=w/35+int((seed>>16)%unsigned(w/12>1?w/12:1));
            int dist=rx+rw/2-glowX;if(dist<0)dist=-dist;
            unsigned base=dist<maxSpan/3 ? center : dist<maxSpan ? blend(edge,center,1,2) : edge;
            unsigned rip=(j&1)?blend(base,0xf8d8be,1,3):blend(base,0x1d2544,1,3);
            fill(rx,y,rw,1,rip);
        }
    }

    // 7. Continuous shore silhouettes smoothly sloping off the bottom edge (no vertical cliff!)
    for (int side=0;side<2;++side) {
        const int reach=side ? w*42/100 : w*46/100;
        for (int x=0;x<reach;++x) {
            const int dx=side ? w-1-x : x;
            const int t=x*1000/(reach>0?reach:1);
            // Smooth curve from ~0.58*h at the screen edge down to 1.04*h at reach.
            const int slope=(side ? 595 : 575)+t*45/100+t*t/45000;
            int y=h*slope/1000;
            y-=int(noise(unsigned(x/7+side*99))%unsigned(h/65>1?h/65:1));
            if (y<h) fill(dx,y,1,h-y,0x10182d);
            if (y>=h-4 || x%(l.compact?6:9)!=0) continue;
            // Upright layered spruce silhouettes
            int treeH=(10+int(noise(unsigned(x+17+side*51))%16))*h/100*(reach-x+reach/5)/reach;
            if (!l.compact && x<reach/2) treeH+=int(noise(unsigned(x+9))%12);
            if (treeH<10) continue;
            const unsigned treeCol=(x%2==0)?0x15203b:0x0e162b;
            const int tiers=4;
            for (int j=0;j<treeH;++j) {
                int seg=j*tiers/treeH;
                int local=j-(seg*treeH/tiers);
                int maxSeg=treeH/tiers+1;
                int baseSpread=seg*(treeH/12+1);
                int spread=baseSpread/3+local*(treeH/7+4)/(maxSeg*2)+1;
                int top=y-treeH+j;
                if (top>=0 && top<h) fill(dx-spread,top,spread*2+1,1,treeCol);
            }
        }
    }
}
template<class Painter>
inline void wallpaper(const Painter& d,const Layout& l,const Rect* clips=nullptr,unsigned count=0) {
    wallpaperScene({d.fill,clips,count},l);
}
}
