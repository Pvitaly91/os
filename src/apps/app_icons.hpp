#pragma once
#include "core/identity.hpp"
#include "apps/ui_theme.hpp"

namespace os::app::icons {
using namespace module;
inline int index(module::Id id){
    const uint32_t value=uint32_t(id);
    if((value&0xffff0000u)==module::AppPresentationTag && (value&0xffffu)<ArtCount)return int(value&0xffffu);
    return module::metadata(id).art;
}
// Original native vector-style sprites. Geometry is stored on a 44px grid,
// rendered directly at 44, 28 or 22px, never enlarged from a small bitmap.
struct Shape {uint32_t box,color;};
constexpr Shape shape(unsigned x,unsigned y,unsigned w,unsigned h,unsigned c){
    return {x|(y<<6)|(w<<12)|(h<<18),c};
}
inline void art(void (*fill)(int,int,int,int,unsigned),int x,int y,int kind,int size) {
    static constexpr Shape shapes[]={
        shape(2,7,19,8,0xc77d2b),shape(3,6,17,3,0xffdc88),
        shape(2,12,40,28,0xb66b29),shape(4,13,36,10,0xf4b44e),
        shape(6,15,33,7,0xfff0dc),shape(1,20,42,20,0xc77731),
        shape(2,21,40,18,0xffbb47),shape(2,21,40,6,0xffca67),
        shape(2,27,40,6,0xffba55),shape(2,33,40,6,0xffae43),
        shape(3,21,38,2,0xffe39a),shape(3,39,38,1,0x985329),
        shape(5,3,26,36,0x8eacc7),shape(6,2,24,36,0xf5faff),
        shape(30,13,7,25,0xe2effa),shape(30,3,3,10,0x86b4e5),
        shape(33,6,3,7,0x86b4e5),shape(36,9,4,4,0x86b4e5),
        shape(10,15,20,2,0x7294b7),shape(10,20,18,2,0x7294b7),
        shape(10,25,16,2,0x7294b7),shape(10,30,14,2,0x7294b7),
        shape(17,36,4,3,0x354d85),shape(38,15,4,2,0xf4c3a1),
        shape(3,3,38,38,0x164e67),shape(4,2,36,37,0x2791a3),
        shape(6,4,32,11,0x41b7c1),shape(6,15,32,11,0x3aa5b0),
        shape(6,26,32,11,0x34929f),shape(9,10,26,4,0x104663),
        shape(12,7,7,10,0xffffff),shape(9,21,26,4,0x104663),
        shape(27,18,7,10,0xffffff),shape(9,32,26,4,0x104663),
        shape(12,29,7,10,0xffffff),
        shape(0,25,19,19,0x274d76),shape(2,27,15,15,0xe5f3ff),
        shape(9,29,7,3,0x315f99),shape(13,29,3,7,0x315f99),
        shape(8,33,4,4,0x315f99),shape(5,36,4,4,0x315f99)
    };
    static constexpr uint8_t start[]={0,12,24,35,41};
    // Settings providers use the same 44-unit grid as the core applications.
    // Broad silhouettes and contrasting details remain readable in 22px rows.
    static constexpr Shape monitor[]={
        shape(1,5,42,29,0x294b69),shape(3,7,38,25,0x76aac9),shape(5,9,34,20,0x216d91),
        shape(5,9,34,8,0x66c9e2),shape(7,11,12,2,0xbceaf3),shape(18,33,8,6,0x395773),
        shape(12,39,20,3,0x607f96),shape(34,30,4,2,0xd3f5db)
    };
    static constexpr Shape mouse[]={
        shape(19,0,6,7,0x5e7d9c),shape(10,6,24,4,0x456783),shape(7,10,30,27,0x456783),
        shape(10,37,24,5,0x456783),shape(11,9,22,5,0xe8f3f9),shape(9,14,26,21,0xc1d9e8),
        shape(12,35,20,5,0xe8f3f9),shape(11,13,10,9,0xf5faff),shape(23,13,10,9,0xf5faff),
        shape(21,10,2,14,0x456783),shape(19,13,6,8,0x397fa9),shape(20,14,4,4,0x80d9ee)
    };
    static constexpr Shape keyboard[]={
        shape(1,9,42,27,0x394e78),shape(3,11,38,23,0x778ac2),
        shape(5,13,34,19,0x4f629a),shape(5,14,34,4,0xdbe6f9),
        shape(5,20,34,4,0xdbe6f9),shape(5,26,34,4,0xdbe6f9),
        shape(10,14,2,10,0x4f629a),shape(16,14,2,10,0x4f629a),shape(22,14,2,10,0x4f629a),
        shape(28,14,2,10,0x4f629a),shape(34,14,2,10,0x4f629a),shape(11,26,2,4,0x4f629a),shape(31,26,2,4,0x4f629a)
    };
    static constexpr Shape info[]={
        shape(9,2,26,3,0x3167ab),shape(5,5,34,5,0x3167ab),shape(2,10,40,24,0x3167ab),
        shape(5,34,34,5,0x3167ab),shape(9,39,26,3,0x3167ab),shape(8,9,28,26,0x5f9bd8),
        shape(21,10,6,6,0xf4fbff),shape(17,20,10,4,0xf4fbff),shape(21,24,6,10,0xf4fbff),
        shape(17,34,14,3,0xf4fbff)
    };
    static constexpr Shape other[]={
        shape(4,4,36,36,0x8c5a32),shape(6,6,32,32,0xe1a34c),shape(8,8,28,28,0xffd58a),
        shape(11,12,22,4,0x936137),shape(11,21,22,4,0x936137),shape(11,30,22,4,0x936137),
        shape(15,9,7,10,0x975c33),shape(16,10,5,8,0xfff1d1),
        shape(25,18,7,10,0x975c33),shape(26,19,5,8,0xfff1d1),
        shape(18,27,7,10,0x975c33),shape(19,28,5,8,0xfff1d1)
    };
    static constexpr Shape tasks[]={
        shape(2,4,40,36,0x285849),shape(4,6,36,32,0x3b9678),shape(6,8,32,6,0xa0dfc7),
        shape(7,16,30,20,0xe0f4e8),shape(9,28,6,6,0x38a982),shape(17,23,6,11,0x277d64),
        shape(25,18,6,16,0x165d4d),shape(7,34,30,2,0x45947d),shape(10,10,8,2,0x3b9678)
    };
    static constexpr Shape assoc[]={
        shape(3,3,25,34,0x719aaf),shape(5,5,21,30,0xf0f7fb),
        shape(8,12,15,3,0x4b7896),shape(8,18,15,3,0x4b7896),shape(8,24,12,3,0x4b7896),
        shape(24,19,17,22,0x306b78),shape(26,21,13,18,0x70d5be),
        shape(28,26,9,3,0xf3fffe),shape(28,32,9,3,0xf3fffe),
        shape(17,28,12,4,0x285a75),shape(20,25,4,10,0x285a75)
    };
    auto f=[&](Shape s) {
        unsigned a=s.box&63,b=(s.box>>6)&63,w=(s.box>>12)&63,h=(s.box>>18)&63;
        const int l=int(a)*size/44,t=int(b)*size/44,r=int(a+w)*size/44,bot=int(b+h)*size/44;
        if(r>l && bot>t)fill(x+l,y+t,r-l,bot-t,s.color);
    };
    if(kind<0 || kind>=ArtCount || size<=0)return;
    if(theme::decor){
        static constexpr unsigned ids[]={UIFX_FOLDER,UIFX_FILE,UIFX_SETTINGS,UIFX_SHORTCUT,
            UIFX_DISPLAY,UIFX_MOUSE,UIFX_KEYBOARD,UIFX_INFO,UIFX_OTHER,UIFX_TASKS,
            UIFX_ASSOC,UIFX_PHOTO,UIFX_DEVICES,UIFX_POWER};
        static_assert(sizeof(ids)/sizeof(*ids)==ArtCount,"app icon registry");
        const unsigned id=ids[kind];
        const unsigned ink=kind==FilesArt?0xe49b2b:kind==EditorArt?0x547eb4:
                           kind==PhotoArt?0x378b79:unsigned(theme::SelectedNavBorder);
        if(theme::decor->icon(x,y,id,size,ink))return;
    }
    if(kind==SettingsArt && theme::aurora()){
        // Eight steel teeth and a recessed blue hub. Only filled runs are drawn.
        for(int j=0;j<size;++j){
            const int v=(2*j+1-size)*22/size;
            int from=0;
            unsigned last=0;
            for(int i=0;i<=size;++i){
                const int u=(2*i+1-size)*22/size;
                const int a=u<0?-u:u,b=v<0?-v:v;
                const int radius=u*u+v*v;
                const bool tooth=a<=4 || b<=4 || (a-b<=5 && b-a<=5);
                const unsigned c=i==size?0:radius<=43?0x205673:radius<=56?0x3e7d9a:
                    radius<=98?0xe3e9ec:radius<=126?0x465d6b:radius<=288 || (tooth && radius<=441)?
                    (v<0?0x637d8c:0x546b79):0;
                if(c!=last){
                    if(last)fill(x+from,y+j,i-from,1,last);
                    from=i;last=c;
                }
            }
        }
        return;
    }
    if(kind==FilesArt && theme::aurora() && size>=20){
        const int h=size*7/10,top=y+size/5;
        theme::rounded(fill,x+2,top-3,size*2/5,8,3,0xf4a02a);
        theme::rounded(fill,x+1,top,size-2,h,3,0xe49b2b);
        fill(x+3,top+3,size-6,5,0xfff3d6);
        theme::gradientV(fill,x+1,top+6,size-2,h-7,0xffda7b,0xffb537);
        return;
    }
    if(kind==PhotoArt){
        fill(x+1,y+2,size-2,size-4,0x335d76);fill(x+3,y+4,size-6,size-8,0x9fd9eb);
        fill(x+size*2/3,y+size/4,size/5,size/5,0xffd56b);
        for(int i=0;i<size/3;++i)fill(x+size/2-i,y+size/2+i,2*i+1,1,0x398e75);
        fill(x+3,y+size-6,size-6,2,0x286653);return;
    }
    if(kind>=DisplayArt){
        switch(kind){
        case DisplayArt:for(auto s:monitor)f(s);break;
        case MouseArt:for(auto s:mouse)f(s);break;
        case KeyboardArt:for(auto s:keyboard)f(s);break;
        case InfoArt:for(auto s:info)f(s);break;
        case OtherArt:for(auto s:other)f(s);break;
        case TasksArt:for(auto s:tasks)f(s);break;case AssociationArt:for(auto s:assoc)f(s);break;
        case PowerArt:
            f(shape(3,10,35,25,0x325969));f(shape(38,17,4,11,0x325969));
            f(shape(6,13,29,19,0x9cddc2));f(shape(8,15,21,15,0x40a881));
            f(shape(15,16,7,5,0xffdf8b));f(shape(12,21,10,4,0xffdf8b));f(shape(12,25,6,4,0xffdf8b));break;
        case DevicesArt:
            f(shape(3,3,38,38,0x285e55));f(shape(6,6,32,32,0x5fbba2));
            f(shape(13,13,18,18,0x254d65));f(shape(16,16,12,12,0xc1e5df));
            for(unsigned i=0;i<3;++i){f(shape(8+10*i,8,3,5,0xe8c86e));f(shape(8+10*i,31,3,5,0xe8c86e));}
            break;
        }
        return;
    }
    for(unsigned n=start[kind];n<start[kind+1];++n)f(shapes[n]);
    if(kind==1)for(unsigned j=0;j<20;++j){
        f(shape(37-j,16+j,5,3,0xb3662f));f(shape(38-j,16+j,3,2,0xf6b64e));
    }
}
// Application identity is independent of the window title.
inline void application(void (*fill)(int,int,int,int,unsigned),int x,int y,module::Id id,int size) {
    const int kind=index(id);
    if(kind>=0){art(fill,x,y,kind,size);return;}
    if(theme::decor && theme::decor->icon(x,y,UIFX_APP,size,theme::SelectedNavBorder))return;
    fill(x+1,y+2,size-2,size-4,0x456784);
    fill(x+2,y+3,size-4,size/4,0x8ab9d9);
    fill(x+2,y+3+size/4,size-4,size-6-size/4,0xe5eff8);
    fill(x+4,y+5+size/4,size-8,2,0x7594b2);
}
template<unsigned Size> inline void detailed(void (*fill)(int,int,int,int,unsigned),int x,int y,int kind){art(fill,x,y,kind,Size);}
template<unsigned Size> inline void detailedShortcut(void (*fill)(int,int,int,int,unsigned),int x,int y){art(fill,x,y,3,Size);}
template<unsigned Scale> inline void program(void (*fill)(int,int,int,int,unsigned),int x,int y,int kind){art(fill,x,y,kind,28/Scale);}
template<unsigned Scale> inline void shortcut(void (*fill)(int,int,int,int,unsigned),int x,int y){art(fill,x,y,3,28/Scale);}
}
