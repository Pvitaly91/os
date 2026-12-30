#include "core/tui_api.h"
#include "edit_field.h"

// No video memory or input ports. All painting and input goes through CONIO.
static const OsConio* io;
enum {
    Paper=0x17, Text=0x1f, Accent=0x1b, Selected=0x70, Active=0x30,
    Panel=0x07, PanelText=0x0f, Border=0x0b, Notice=0x0e
};
static int fits(int x,int y,int w,int h) {
    return x>=0 && y>=0 && w>0 && h>0 && w<=CONIO_COLUMNS-x && h<=CONIO_ROWS-y;
}
// Convert a caption to console glyphs. Clip at cell boundaries, preserving
// ASCII and the installed two-byte Cyrillic set. Never modify the source.
static int caption(char* out,int width,const char* text) {
    const uint8_t* s=(const uint8_t*)(text ? text : "");
    int n=0;
    while (*s && n<width) {
        uint8_t c=*s++;
        if (c>=32 && c<127) out[n++]=(char)c;
        else {
            uint8_t glyph=io->glyph(c,*s);
            if (glyph && *s) { out[n++]=(char)glyph; ++s; }
            else {
                out[n++]='?';
                if (c>=0xc2) while ((*s&0xc0)==0x80) ++s;
            }
        }
    }
    if (*s && n) out[n-1]='>';
    out[n]=0;
    return n;
}
static void label(int x,int y,int width,unsigned attr,const char* text) {
    if (!fits(x,y,1,1) || width<1) return;
    if (width>CONIO_COLUMNS-x) width=CONIO_COLUMNS-x;
    char line[CONIO_COLUMNS+1];
    caption(line,width,text);
    io->field(x,y,width,attr,line);
}
static void frame(int x,int y,int w,int h,const char* title) {
    if (w<4 || h<3 || !fits(x,y,w,h)) return;
    char line[CONIO_COLUMNS+1];
    // Standard VGA single lines, outside the custom Cyrillic slots.
    for (int i=1;i<w-1;++i) line[i]=(char)0xc4;
    line[0]=(char)0xda; line[w-1]=(char)0xbf; line[w]=0;
    io->field(x,y,w,Border,line);
    line[0]=(char)0xc0; line[w-1]=(char)0xd9;
    io->field(x,y+h-1,w,Border,line);
    if (title && *title && w>=7) {
        char heading[CONIO_COLUMNS+1];
        heading[0]=' ';
        int n=caption(heading+1,w-6,title);
        heading[n+1]=' '; heading[n+2]=0;
        io->field(x+2,y,n+2,Border,heading);
    }
    for (int i=1;i<h-1;++i) {
        io->field(x,y+i,1,Border,"\xb3");
        io->field(x+1,y+i,w-2,Panel,"");
        io->field(x+w-1,y+i,1,Border,"\xb3");
    }
}
static void button(int x,int y,int w,const char* text,int focused) {
    if (w<5 || !fits(x,y,w,1)) return;
    char buf[CONIO_COLUMNS+1];
    const int n=caption(buf,w-4,text);
    unsigned attr=focused ? Active : Paper;
    io->field(x,y,w,attr,"[");
    if (n) io->field(x+(w-n)/2,y,n,attr,buf);
    io->field(x+w-1,y,1,attr,"]");
}
static void progress(int x,int y,int w,uint64_t value,uint64_t total) {
    if (!fits(x,y,w,1)) return;
    if (value>total) value=total;
    // floor(width * value / total), without overflow or a 64-bit multiply.
    uint64_t rem=0;
    int filled=0;
    if (total) for (int i=0;i<w;++i) {
        if (rem>=total-value) { rem-=total-value; ++filled; }
        else rem+=value;
    }
    if (filled) io->field(x,y,filled,Active,"");
    if (filled<w) io->field(x+filled,y,w-filled,Panel,"");
}
static int navigate(TuiList* l,int first,int rows,int key,const Pointer* p) {
    if (!l || !fits(0,first,1,rows)) return 0;
    int hit=p && (p->pressed&1) && p->column>=0 && p->column<CONIO_COLUMNS && p->row>=first ? p->row-first : -1;
    return ui_navigate(l,rows,key,hit);
}
static unsigned list_row(int y,int selected) {
    unsigned attr=selected ? Selected : Paper;
    if (fits(0,y,CONIO_COLUMNS,1)) io->field(0,y,CONIO_COLUMNS,attr,"");
    return attr;
}
enum { MenuLeft=4, MenuWidth=72 };
static void menu(const TuiOption* opts,unsigned count,unsigned selected) {
    if (!opts || count>CONIO_ROWS) return;
    for (unsigned i=0;i<count;++i) {
        const TuiOption* o=&opts[i];
        if (!fits(MenuLeft,o->row,MenuWidth,1)) continue;
        int focused=o->enabled && i==selected;
        unsigned color=focused ? Selected : o->enabled ? Paper : 0x13;
        char hotkey[2]={(char)o->key,0};
        io->field(MenuLeft,o->row,4,focused ? Active : Accent,hotkey);
        label(MenuLeft+4,o->row,42,color,o->caption);
        label(MenuLeft+46,o->row,MenuWidth-46,focused ? Selected : 0x1e,o->value);
    }
}
static int menu_key(const TuiOption* opts,unsigned count,unsigned* selected,int key,const Pointer* p) {
    if (!opts || !count || count>CONIO_ROWS || !selected) return 0;
    if (*selected>=count) *selected=0;
    if (key==K_DOWN || key==K_UP || key==K_TAB || key==K_HOME || key==K_END) {
        const unsigned delta=(key==K_UP || key==K_END) ? count-1 : 1;
        unsigned i=key==K_HOME ? count-1 : key==K_END ? 0 : *selected;
        for (unsigned n=0;n<count;++n) {
            i=(i+delta)%count;
            if (opts[i].enabled) { *selected=i; break; }
        }
        return 0;
    }
    for (unsigned i=0;i<count;++i) {
        if (!opts[i].enabled) continue;
        if (key==opts[i].key || (key==K_ENTER && i==*selected) ||
            (key==K_POINTER && p && (p->pressed&1) && p->column>=MenuLeft &&
             p->column<MenuLeft+MenuWidth && p->row==opts[i].row)) {
            *selected=i;
            return opts[i].key;
        }
    }
    return 0;
}
static void input(int x,int y,int width,const TuiEdit* e) {
    unsigned n;
    if (!fits(x,y,width,1) || !edit_length(e,&n)) return;
    unsigned start=first_cell(e,(unsigned)width);
    io->field(x,y,width,Selected,e->data+start);
    io->field(x+(int)(e->cursor-start),y,1,Active,e->cursor==n ? "_" : e->data+e->cursor);
}
// Dialog positions are shared with pointer hit testing. The caller redraws
// its screen after closing, so no saved screen or heap is required.
enum { X=10, Y=8, W=60, H=9, Inside=X+3, InnerW=W-6,
       EditY=Y+3, ButtonY=Y+6, ButtonW=14, AcceptX=Inside, CancelX=Inside+ButtonW+2 };
static void dialog(const TuiDialog* d) {
    if (!d) return;
    frame(X,Y,W,H,d->title);
    label(Inside,Y+1,InnerW,PanelText,d->message);
    if (d->edit) input(Inside,EditY,InnerW,d->edit);
    else label(Inside,EditY,InnerW,Notice,d->detail);
    button(AcceptX,ButtonY,ButtonW,d->action,d->acceptFocused);
    button(CancelX,ButtonY,ButtonW,"Cancel",!d->acceptFocused);
    const char* hint=d->edit ? "Enter OK   Esc Cancel   Left/Right Move" :
        d->flags&TUI_INSPECT_PATH ? "Y Yes   N / Esc Cancel   F2 Full path" : "Y Yes   N / Esc Cancel";
    label(Inside,Y+5,InnerW,Border,hint);
}
static int read_dialog(TuiDialog* d,int mouse) {
    unsigned n;
    if (!d || (d->edit && !edit_length(d->edit,&n))) return TUI_CANCEL;
    for (;;) {
        Pointer p={0};
        const int k=io->event(mouse ? &p : 0);
        if (k==K_ESC) return TUI_CANCEL;
        if (k==K_F10 && (d->flags&TUI_ALLOW_POWER)) return TUI_POWER;
        if (k==K_F2 && (d->flags&TUI_INSPECT_PATH)) return TUI_INSPECT;
        if (k==K_ENTER) return d->acceptFocused ? TUI_ACCEPT : TUI_CANCEL;
        if (!d->edit) {
            if (k=='y' || k=='Y') return TUI_ACCEPT;
            if (k=='n' || k=='N') return TUI_CANCEL;
        }
        if (k==K_POINTER) {
            if (!mouse || !(p.pressed&1)) continue;
            if (p.row==ButtonY) {
                if (p.column>=AcceptX && p.column<AcceptX+ButtonW) return TUI_ACCEPT;
                if (p.column>=CancelX && p.column<CancelX+ButtonW) return TUI_CANCEL;
            }
            if (!d->edit || p.row!=EditY || p.column<Inside || p.column>=Inside+InnerW) continue;
            if (!edit_length(d->edit,&n)) return TUI_CANCEL;
            unsigned pos=first_cell(d->edit,InnerW)+(unsigned)(p.column-Inside);
            d->edit->cursor=pos>n ? n : pos;
            d->acceptFocused=1;
        } else if (k==K_TAB) d->acceptFocused=!d->acceptFocused;
        else if (!d->edit && (k==K_LEFT || k==K_RIGHT)) d->acceptFocused=(k==K_LEFT);
        else if (d->edit && edit_key(d->edit,k)) {
            input(Inside,EditY,InnerW,d->edit);
            continue;
        } else continue;
        dialog(d);
    }
}
int tui_main(const OsConio* conio,OsTui* out) {
    if (!conio_valid(conio) || !out || out->abi!=OS_TUI_ABI || out->bytes!=sizeof(OsTui)) return 0;
    io=conio;
    const OsTui api={OS_TUI_ABI,sizeof(OsTui),label,frame,button,progress,
                     navigate,list_row,menu,menu_key,input,edit_key,dialog,read_dialog};
    *out=api;
    return 1;
}
