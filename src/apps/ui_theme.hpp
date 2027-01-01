#pragma once
#include "core/gdi_fx.h"

// Each image refreshes its selection at paint boundaries. Widgets need no
// system calls or palette allocations.
namespace os::app::theme {
inline bool lightTheme=false;
inline const GdiDecor* decor=nullptr;
// One relative call per lookup avoids a relocation per widget in IA-32 images.
#ifdef _MSC_VER
__declspec(noinline)
#endif
inline bool aurora(){return lightTheme;}
inline void select(unsigned id){lightTheme=id==1;}
struct Tone {
    unsigned dusk,light;
    operator unsigned() const {return aurora()?light:dusk;}
};
// Window frame & title bar
constexpr Tone WindowBorder{0x2a5368,0xb2b6c0};
constexpr Tone WindowBorderHi{0x7ba4b8,0xf4f6fa};
constexpr Tone WindowTitleTop{0x254b60,0xdbe0ea};
constexpr Tone WindowTitleMid{0x35647b,0xd8dce6};
constexpr Tone WindowTitleBot{0x457890,0xd6dae4};
constexpr Tone WindowTitleLine{0x5c8ea5,0xeef1f6};
constexpr Tone WindowTitleText{0xf4fafd,0x171c26};
constexpr unsigned WindowBtnBg       = 0x4c798e;
constexpr unsigned WindowBtnHi       = 0x80aabf;
constexpr unsigned WindowBtnBorder   = 0x214152;
constexpr unsigned CloseBtnBg        = 0xc35850;
constexpr unsigned CloseBtnHi        = 0xe0837b;
constexpr unsigned CloseBtnBorder    = 0x7a2d28;
constexpr Tone WindowBody{0xeef4f7,0xd6dae4};

// Surfaces & separators
constexpr Tone SidebarBg{0xdbe7ee,0xd6dae4};
constexpr Tone SidebarEdge{0x9ab5c4,0xd6dae4};
constexpr Tone PanelBg{0xe7f0f5,0xebedf2};
constexpr Tone HeaderBg{0xd5e4ec,0xe2e5ea};
constexpr Tone HeaderLine{0x9eb8c7,0xc9cdd5};
constexpr Tone ListBg{0xf6fafc,0xf2f3f7};
constexpr Tone RowEven{0xf4f8fb,0xf2f3f7};
constexpr Tone RowOdd{0xe9f1f6,0xf0f1f5};
constexpr unsigned InputBg           = 0xffffff;
constexpr Tone BorderSoft{0x98b3c2,0xc9cdd5};
constexpr Tone BorderDark{0x67879a,0x9fa7b3};

// Selection & text
constexpr Tone SelectedNavBg{0x4d93af,0x248682};
constexpr Tone SelectedNavHi{0x69afc8,0x329f99};
constexpr Tone SelectedNavBorder{0x31708a,0x278c89};
constexpr Tone SelectedRowBg{0xc5e1ec,0xd9dee6};
constexpr Tone SelectedRowBar{0x3681a0,0x29958e};
constexpr unsigned SelectedText      = 0xffffff;
constexpr Tone TextPrimary{0x1c3140,0x191e27};
constexpr Tone TextMuted{0x4e6b7d,0x424c5a};
constexpr Tone TextDisabled{0x8298a6,0x7e8791};

// Buttons
constexpr Tone BtnTop{0xf6fafd,0xfafafc};
constexpr Tone BtnBg{0xe2edf3,0xf8f9fb};
constexpr Tone BtnBot{0xcfdde6,0xeef0f5};
constexpr Tone BtnBorder{0x7d9cae,0xc7cbd3};
constexpr Tone BtnDisabledBg{0xecf2f6,0xe7e9ed};
constexpr Tone BtnDisabledBorder{0xb4c7d2,0xd5d8df};
constexpr Tone BtnActiveBg{0xd1e5ee,0xe0f2f0};

// Status pills
constexpr Tone PillOkBg{0xcdebd3,0xc5ede1};
constexpr Tone PillOkBorder{0x8ec399,0xc5ede1};
constexpr Tone PillOkText{0x1d6631,0x164840};
constexpr unsigned PillErrBg         = 0xf2d4d2;
constexpr unsigned PillErrBorder     = 0xd29a96;
constexpr unsigned PillErrText       = 0x8b2b27;
constexpr unsigned PillWarnBg        = 0xf5e9cb;
constexpr unsigned PillWarnBorder    = 0xd4be85;
constexpr unsigned PillWarnText      = 0x7a5718;
constexpr Tone PillNeutralBg{0xdfe9ef,0xdbe0e7};
constexpr Tone PillNeutralBorder{0xaebfc9,0xdbe0e7};
constexpr Tone PillNeutralText{0x4a6270,0x353e4a};

// Capacity / progress bars
constexpr Tone BarTrack{0xd4e2ea,0xd7dbe0};
constexpr Tone BarBorder{0x88a4b5,0xd7dbe0};
constexpr Tone BarFill{0x4b99b5,0x648680};
constexpr Tone BarFillHi{0x77b9d0,0x648680};

// Taskbar & tray
constexpr unsigned TaskbarHighlight  = 0x528098;
constexpr unsigned TaskbarTop        = 0x204256;
constexpr unsigned TaskbarMid        = 0x1b3849;
constexpr unsigned TaskbarBot        = 0x152d3c;
constexpr unsigned TaskbarLine       = 0x0e202b;
constexpr unsigned StartBtnBg        = 0x295268;
constexpr unsigned StartBtnHi        = 0x4d7d96;
constexpr unsigned StartBtnBorder    = 0x102532;
constexpr unsigned TaskInactiveBg    = 0x224357;
constexpr unsigned TaskInactiveHi    = 0x3b6379;
constexpr unsigned TaskInactiveEdge  = 0x122836;
constexpr unsigned TaskActiveBg      = 0x3c7d99;
constexpr unsigned TaskActiveHi      = 0x67a7c0;
constexpr unsigned TaskActiveEdge    = 0x84c2d7;
constexpr unsigned TrayText          = 0xddecf4;
constexpr unsigned TrayIcon          = 0xa8cadc;

// Desktop labels
constexpr unsigned DesktopSelBg      = 0x397691;
constexpr unsigned DesktopSelHi      = 0x6ca9c2;
constexpr unsigned DesktopShadow     = 0x0d1828;

// Reusable primitive helpers (work with any fill(x,y,w,h,rgb) callable)
template<class Fill>
inline void hline(Fill fill,int x,int y,int w,unsigned c) {
    if(w>0)fill(x,y,w,1,c);
}
template<class Fill>
inline void vline(Fill fill,int x,int y,int h,unsigned c) {
    if(h>0)fill(x,y,1,h,c);
}
template<class Fill>
inline void outline(Fill fill,int x,int y,int w,int h,unsigned c) {
    if(w<2||h<2)return;
    hline(fill,x,y,w,c);hline(fill,x,y+h-1,w,c);
    vline(fill,x,y,h,c);vline(fill,x+w-1,y,h,c);
}
inline unsigned gradientColor(unsigned top,unsigned bot,int j,int h){
    const int steps=h>1?h-1:1;
    unsigned rgb=0;
    for(int sh=0;sh<=16;sh+=8){
        const int a=int((top>>sh)&255),b=int((bot>>sh)&255);
        rgb|=unsigned(a+(b-a)*j/steps)<<sh;
    }
    return rgb;
}
template<class Fill>
inline void gradientV(Fill fill,int x,int y,int w,int h,unsigned top,unsigned bot) {
    if(w<=0||h<=0)return;
    for(int j=0;j<h;++j)fill(x,y+j,w,1,gradientColor(top,bot,j,h));
}
// Paint just the corner scanlines and a single rectangle for the center.
template<class Fill>
inline void rounded(Fill fill,int x,int y,int w,int h,int radius,unsigned c) {
    if(w<=0 || h<=0)return;
    if(decor && radius>=4 && decor->rounded(x,y,w,h,c))return;
    int r=radius;
    if(r>w/2)r=w/2;
    if(r>h/2)r=h/2;
    if(r<=0){fill(x,y,w,h,c);return;}
    int inset=r;
    for(int i=0;i<r;++i){
        const int dy=r-i-1;
        while(inset>0 && (r-inset+1)*(r-inset+1)+dy*dy<=r*r)--inset;
        if(w>2*inset){
            fill(x+inset,y+i,w-2*inset,1,c);
            fill(x+inset,y+h-1-i,w-2*inset,1,c);
        }
    }
    if(h>2*r)fill(x,y+r,w,h-2*r,c);
}
template<class Fill>
inline void panel(Fill fill,int x,int y,int w,int h,unsigned color) {
    rounded(fill,x,y+1,w,h,7,BorderSoft);
    rounded(fill,x,y,w,h-1,7,color);
}
template<class Fill>
inline void navigation(Fill fill,int x,int y,int w,int h){
    if(aurora())rounded(fill,x,y,w,h,6,SelectedNavBg);
    else{
        gradientV(fill,x,y,w,h,SelectedNavHi,SelectedNavBg);
        outline(fill,x,y,w,h,SelectedNavBorder);
    }
}
template<class Fill>
inline void buttonBox(Fill fill,int x,int y,int w,int h,bool enabled,bool active=false) {
    if(w<4||h<4)return;
    if(aurora() || decor){
        rounded(fill,x,y,w,h,5,!enabled?BtnDisabledBorder:active?SelectedNavBorder:BtnBorder);
        rounded(fill,x+1,y+1,w-2,h-2,4,!enabled?BtnDisabledBg:active?BtnActiveBg:BtnBg);
        return;
    }
    if(!enabled){
        fill(x+1,y+1,w-2,h-2,BtnDisabledBg);
        outline(fill,x,y,w,h,BtnDisabledBorder);
        hline(fill,x+1,y+1,w-2,BtnTop);
        return;
    }
    if(active){
        gradientV(fill,x+1,y+1,w-2,h-2,0xe1eef4,BtnActiveBg);
        outline(fill,x,y,w,h,SelectedNavBorder);
        hline(fill,x+1,y+1,w-2,0xffffff);
        return;
    }
    gradientV(fill,x+1,y+1,w-2,h-2,BtnTop,BtnBot);
    outline(fill,x,y,w,h,BtnBorder);
    hline(fill,x+1,y+1,w-2,0xffffff);
}
template<class Fill>
inline void pillBox(Fill fill,int x,int y,int w,int h,unsigned bg,unsigned border) {
    if(w<6||h<6)return;
    if(aurora()){
        rounded(fill,x,y,w,h,4,border);
        rounded(fill,x+1,y+1,w-2,h-2,3,bg);
        return;
    }
    fill(x+1,y,w-2,h,border);
    fill(x,y+1,w,h-2,border);
    fill(x+1,y+1,w-2,h-2,bg);
}
template<class Fill>
inline void capacityBar(Fill fill,int x,int y,int w,int h,unsigned filled) {
    if(w<4||h<4)return;
    fill(x,y,w,h,BarTrack);
    outline(fill,x,y,w,h,BarBorder);
    const int inner=w-2;
    int fw=int(filled);if(fw<0)fw=0;if(fw>inner)fw=inner;
    if(fw>0){
        fill(x+1,y+1,fw,h-2,BarFill);
        if(h>3)hline(fill,x+1,y+1,fw,BarFillHi);
    }
}
}
