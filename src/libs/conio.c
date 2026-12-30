#include "core/conio_api.h"
#include <stdarg.h>

static ConioHost host;
static uint16_t cells[CONIO_ROWS][CONIO_COLUMNS];
static int left, top, right, bottom, x, y, pending;
static unsigned attr;

static void reset(void) {
    left=top=x=y=pending=0;
    right=CONIO_COLUMNS-1; bottom=CONIO_ROWS-1; attr=7;
    for (int row=0;row<CONIO_ROWS;++row)
        for (int col=0;col<CONIO_COLUMNS;++col) cells[row][col]=0x0720;
}
static void field(int col,int row,int width,unsigned color,const char* s) {
    if (col<0 || col>=CONIO_COLUMNS || row<0 || row>=CONIO_ROWS || width<=0) return;
    if (width>CONIO_COLUMNS-col) width=CONIO_COLUMNS-col;
    color&=255u;
    const char* p=s ? s : "";
    for (int i=0;i<width;++i) {
        const unsigned ch=*p ? (uint8_t)*p++ : ' ';
        cells[row][col+i]=(uint16_t)((color<<8)|ch);
    }
    host.screen(col,row,width,color,s ? s : "");
}
static void window(int l,int t,int r,int b) {
    if (l<1 || t<1 || r<l || b<t || r>CONIO_COLUMNS || b>CONIO_ROWS) return;
    left=l-1; top=t-1; right=r-1; bottom=b-1; x=left; y=top;
}
static void gotoxy(int col,int row) {
    if (col>=1 && col<=right-left+1 && row>=1 && row<=bottom-top+1) {
        x=left+col-1; y=top+row-1;
    }
}
static int wherex(void) { return x-left+1; }
static int wherey(void) { return y-top+1; }
static void textcolor(int c) { attr=(attr&0xf0u)|((unsigned)c&15u); }
static void textbackground(int c) { attr=(attr&15u)|(((unsigned)c&15u)<<4); }
static void textattr(int c) { attr=(unsigned)c&255u; }
static void clrscr(void) {
    for (int row=top;row<=bottom;++row) field(left,row,right-left+1,attr,"");
    x=left; y=top;
}
static void clreol(void) { field(x,y,right-x+1,attr,""); }
static void redraw(int row) {
    char buf[CONIO_COLUMNS+1];
    for (int col=left;col<=right;) {
        unsigned c=cells[row][col]>>8;
        int n=0;
        while (col+n<=right && (cells[row][col+n]>>8)==c) {
            buf[n]=(char)cells[row][col+n]; ++n;
        }
        buf[n]=0;
        host.screen(col,row,n,c,buf);
        col+=n;
    }
}
static void advance_row(void) {
    if (y<bottom) {++y; return;}
    for (int row=top;row<bottom;++row) {
        for (int col=left;col<=right;++col) cells[row][col]=cells[row+1][col];
        redraw(row);
    }
    field(left,bottom,right-left+1,attr,"");
}
static int putch(int value) {
    const int c=(uint8_t)value;
    if (c=='\r') x=left;
    else if (c=='\n') advance_row();
    else if (c=='\b') { if (x>left) --x; }
    else if (c=='\t') {
        int count=8-(x-left)%8;
        while (count--) putch(' ');
    } else if (c>=32 && c!=127) {
        char s[2]={(char)c,0}; field(x,y,1,attr,s);
        if (x==right) {x=left; advance_row();} else ++x;
    }
    return c;
}
static int cputs(const char* s) {
    int last=0;
    if (!s) return -1;
    while (*s) last=putch((uint8_t)*s++);
    return last;
}
static int emit(const char* s,int n) {
    for (int i=0;i<n;++i) putch((uint8_t)s[i]);
    return n;
}
static int cprintf(const char* fmt,...) {
    if (!fmt) return -1;
    va_list args;
    va_start(args,fmt);
    int total=0;
    while (*fmt) {
        if (*fmt!='%') { putch((uint8_t)*fmt++); ++total; continue; }
        ++fmt;
        if (*fmt=='%') {putch('%'); ++fmt; ++total; continue;}
        int align=0,zero=0,width=0,negative=0,n=0;
        char number[34];
        const char* s=number;
        if (*fmt=='-') {align=1; ++fmt;}
        if (*fmt=='0') {zero=1; ++fmt;}
        while (*fmt>='0' && *fmt<='9') {
            if (width>1000) goto unsupported;
            width=width*10+*fmt++-'0';
        }
        const char kind=*fmt;
        if (!kind) goto unsupported;
        ++fmt;
        if (kind=='s') {
            s=va_arg(args,const char*);
            if (!s) s="(null)";
            while (s[n]) ++n;
            zero=0;
        } else if (kind=='c') {
            number[0]=(char)va_arg(args,int); n=1; zero=0;
        } else if (kind=='d' || kind=='i' || kind=='u' || kind=='x' || kind=='X' || kind=='o') {
            unsigned value;
            if (kind=='d' || kind=='i') {
                int v=va_arg(args,int); negative=v<0; value=negative ? 0u-(unsigned)v : (unsigned)v;
            } else value=va_arg(args,unsigned);
            const unsigned base=kind=='o' ? 8u : (kind=='x' || kind=='X') ? 16u : 10u;
            const char* digits=kind=='X' ? "0123456789ABCDEF" : "0123456789abcdef";
            char* end=number+sizeof(number);
            char* p=end;
            do { *--p=digits[value%base]; value/=base; } while (value);
            s=p; n=(int)(end-p);
        } else goto unsupported;
        int pad=width-n-negative;
        if (!align && !zero) while (pad>0) {putch(' '); ++total; --pad;}
        if (negative) {putch('-'); ++total;}
        if (!align && zero) while (pad>0) {putch('0'); ++total; --pad;}
        total+=emit(s,n);
        if (align) while (pad>0) {putch(' '); ++total; --pad;}
    }
    va_end(args);
    return total;
unsupported:
    va_end(args);
    return -1; // already emitted prefix is retained
}
static int event(Pointer* p) { pending=0; return host.event(p); }
static int key(int echo) {
    if (pending) {int k=pending; pending=0; return k;}
    for (;;) {
        int k=host.event(0);
        switch (k) {
        case K_UP: pending=72; break; case K_DOWN: pending=80; break;
        case K_LEFT: pending=75; break; case K_RIGHT: pending=77; break;
        case K_F1: pending=59; break;
        case K_HOME: pending=71; break; case K_END: pending=79; break;
        case K_PAGEUP: pending=73; break; case K_PAGEDOWN: pending=81; break;
        case K_INSERT: pending=82; break; case K_DELETE: pending=83; break;
        case K_F2: pending=60; break; case K_F3: pending=61; break;
        case K_F4: pending=62; break; case K_F5: pending=63; break;
        case K_F6: pending=64; break; case K_F7: pending=65; break;
        case K_F8: pending=66; break; case K_F9: pending=67; break;
        case K_F10: pending=68; break; case K_F11: pending=133; break;
        case K_F12: pending=134; break;
        case K_ESC: return 27; case K_ENTER: return 13;
        case K_TAB: return 9; case K_BACK: return 8;
        default:
            if (k>0 && k<256) { if (echo && k>=32 && k!=127) putch(k); return k;}
            continue;
        }
        return 0;
    }
}
static int getch(void) { return key(0); }
static int getche(void) { return key(1); }
int conio_main(const ConioHost* h,OsConio* api) {
    if (!api || !h || h->abi!=OS_CONIO_ABI || h->bytes!=sizeof(ConioHost) ||
        !h->screen || !h->glyph || !h->event) return 0;
    host=*h;
    reset();
    const OsConio table={OS_CONIO_ABI,sizeof(OsConio),reset,field,host.glyph,event,
        window,gotoxy,wherex,wherey,textcolor,textbackground,textattr,clrscr,clreol,
        putch,cputs,cprintf,getch,getche};
    *api=table;
    return 1;
}

