#pragma once

// Unified visual theme matching the dusk glass-teal desktop design.
// Header-only, freestanding C++17, zero allocations and no ABI impact.
namespace os::app::theme {
// Window frame & title bar
constexpr unsigned WindowBorder      = 0x2a5368;
constexpr unsigned WindowBorderHi    = 0x7ba4b8;
constexpr unsigned WindowTitleTop    = 0x254b60;
constexpr unsigned WindowTitleMid    = 0x35647b;
constexpr unsigned WindowTitleBot    = 0x457890;
constexpr unsigned WindowTitleLine   = 0x5c8ea5;
constexpr unsigned WindowTitleText   = 0xf4fafd;
constexpr unsigned WindowBtnBg       = 0x4c798e;
constexpr unsigned WindowBtnHi       = 0x80aabf;
constexpr unsigned WindowBtnBorder   = 0x214152;
constexpr unsigned CloseBtnBg        = 0xc35850;
constexpr unsigned CloseBtnHi        = 0xe0837b;
constexpr unsigned CloseBtnBorder    = 0x7a2d28;
constexpr unsigned WindowBody        = 0xeef4f7;

// Surfaces & separators
constexpr unsigned SidebarBg         = 0xdbe7ee;
constexpr unsigned SidebarEdge       = 0x9ab5c4;
constexpr unsigned PanelBg           = 0xe7f0f5;
constexpr unsigned HeaderBg          = 0xd5e4ec;
constexpr unsigned HeaderLine        = 0x9eb8c7;
constexpr unsigned ListBg            = 0xf6fafc;
constexpr unsigned RowEven           = 0xf4f8fb;
constexpr unsigned RowOdd            = 0xe9f1f6;
constexpr unsigned InputBg           = 0xffffff;
constexpr unsigned BorderSoft        = 0x98b3c2;
constexpr unsigned BorderDark        = 0x67879a;

// Selection & text
constexpr unsigned SelectedNavBg     = 0x4d93af;
constexpr unsigned SelectedNavHi     = 0x69afc8;
constexpr unsigned SelectedNavBorder = 0x31708a;
constexpr unsigned SelectedRowBg     = 0xc5e1ec;
constexpr unsigned SelectedRowBar    = 0x3681a0;
constexpr unsigned SelectedText      = 0xffffff;
constexpr unsigned TextPrimary       = 0x1c3140;
constexpr unsigned TextMuted         = 0x4e6b7d;
constexpr unsigned TextDisabled      = 0x8298a6;

// Buttons
constexpr unsigned BtnTop            = 0xf6fafd;
constexpr unsigned BtnBg             = 0xe2edf3;
constexpr unsigned BtnBot            = 0xcfdde6;
constexpr unsigned BtnBorder         = 0x7d9cae;
constexpr unsigned BtnDisabledBg     = 0xecf2f6;
constexpr unsigned BtnDisabledBorder = 0xb4c7d2;
constexpr unsigned BtnActiveBg       = 0xd1e5ee;

// Status pills
constexpr unsigned PillOkBg          = 0xcdebd3;
constexpr unsigned PillOkBorder      = 0x8ec399;
constexpr unsigned PillOkText        = 0x1d6631;
constexpr unsigned PillErrBg         = 0xf2d4d2;
constexpr unsigned PillErrBorder     = 0xd29a96;
constexpr unsigned PillErrText       = 0x8b2b27;
constexpr unsigned PillWarnBg        = 0xf5e9cb;
constexpr unsigned PillWarnBorder    = 0xd4be85;
constexpr unsigned PillWarnText      = 0x7a5718;
constexpr unsigned PillNeutralBg     = 0xdfe9ef;
constexpr unsigned PillNeutralBorder = 0xaebfc9;
constexpr unsigned PillNeutralText   = 0x4a6270;

// Capacity / progress bars
constexpr unsigned BarTrack          = 0xd4e2ea;
constexpr unsigned BarBorder         = 0x88a4b5;
constexpr unsigned BarFill           = 0x4b99b5;
constexpr unsigned BarFillHi         = 0x77b9d0;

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
template<class Fill>
inline void gradientV(Fill fill,int x,int y,int w,int h,unsigned top,unsigned bot) {
    if(w<=0||h<=0)return;
    const int steps=h>1?h-1:1;
    for(int j=0;j<h;++j){
        unsigned rgb=0;
        for(int sh=0;sh<=16;sh+=8){
            const int a=int((top>>sh)&255),b=int((bot>>sh)&255);
            rgb|=unsigned(a+(b-a)*j/steps)<<sh;
        }
        fill(x,y+j,w,1,rgb);
    }
}
template<class Fill>
inline void buttonBox(Fill fill,int x,int y,int w,int h,bool enabled,bool active=false) {
    if(w<4||h<4)return;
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
