#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <climits>
#include "sdk/conio.h"

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"conio.cpp:%d %s\n",__LINE__,#x); std::exit(1); } } while (0)
namespace {
uint16_t actual[25][80];
unsigned draws;
int keys[]={K_POINTER,K_UP,K_F1,K_F5,K_END,'x',K_ENTER,K_DOWN,K_F10};
unsigned at;
void screen(int x,int y,int width,unsigned attr,const char* s) {
    CHECK(x>=0 && y>=0 && y<25 && width>0 && x+width<=80 && attr<=255);
    ++draws;
    for (int i=0;i<width;++i) actual[y][x+i]=uint16_t((attr<<8)|(*s?(uint8_t)*s++:' '));
}
uint8_t glyph(uint8_t a,uint8_t b) {return a==0xd0 && b==0x90 ? 0x80 : 0;}
int event(Pointer* p) {
    CHECK(at<sizeof(keys)/sizeof(*keys));
    int k=keys[at++];
    if (p) p->x=17;
    return k;
}
void row(int x,int y,const char* s,unsigned attr) {
    while (*s) CHECK(actual[y][x++]==uint16_t((attr<<8)|(uint8_t)*s++));
}
}
void conioTest() {
    OsConio api{};
    ConioHost host{OS_CONIO_ABI,sizeof(ConioHost),screen,glyph,event};
    ConioHost bad=host; ++bad.abi;
    CHECK(!conio_main(&bad,&api)); CHECK(!conio_bind(&api));
    CHECK(conio_main(&host,&api) && conio_bind(&api));
    CHECK(draws==0); // reset has no graphics side effect
    textcolor(LIGHTCYAN); textbackground(BLUE); clrscr();
    CHECK(wherex()==1 && wherey()==1);
    row(0,0,"    ",0x1b);
    window(3,2,8,4);
    textattr(0x70); clrscr();
    row(2,1,"      ",0x70); row(1,1," ",0x1b); row(8,1," ",0x1b);
    gotoxy(1,2); cputs("AB");
    CHECK(wherex()==3 && wherey()==2);
    textcolor(YELLOW); clreol();
    row(2,2,"AB",0x70); row(4,2,"    ",0x7e);
    gotoxy(7,2); window(0,0,80,25);
    CHECK(wherex()==3 && wherey()==2);
    gotoxy(1,3); cputs("CDEFGH"); // wraps and scrolls only the window
    row(2,1,"AB",0x70); row(4,1,"    ",0x7e);
    row(2,2,"CDEFGH",0x7e); row(2,3,"      ",0x7e);
    row(1,2," ",0x1b); row(8,2," ",0x1b);
    CHECK(wherex()==1 && wherey()==3);
    window(1,1,80,25); textattr(0x30); clrscr();
    const int n=cprintf("%s %d %04X %-4u %c %o %%","OS",INT_MIN,0xabu,7u,'!',9u);
    const char* expected="OS -2147483648 00AB 7    ! 11 %";
    CHECK(n==(int)std::strlen(expected)); row(0,0,expected,0x30);
    CHECK(cprintf("%f")==-1);
    putch('\r'); putch('\n'); cputs("abcd"); putch('\b'); putch('Z');
    row(0,1,"abcZ",0x30);
    CHECK(wherex()==5 && wherey()==2);
    api.field(79,5,9,0x44,"xy"); row(79,5,"x",0x44);
    api.field(80,5,9,0,"invalid"); api.field(-1,0,2,0,"invalid");
    CHECK(wherex()==5 && wherey()==2);
    CHECK(api.glyph(0xd0,0x90)==0x80);
    CHECK(getch()==0 && getch()==72);
    CHECK(getch()==0 && getch()==59);
    CHECK(getch()==0 && getch()==63);
    CHECK(getch()==0 && getch()==79);
    CHECK(getche()=='x'); row(4,1,"x",0x30);
    CHECK(getche()==13 && wherex()==6);
    CHECK(getch()==0); // unread extended scan code is cleared at app switch
    api.reset();
    Pointer p{}; CHECK(api.event(&p)==K_F10 && p.x==17);
    CHECK(wherex()==1 && wherey()==1);
    OsConio wrong=api; ++wrong.bytes; CHECK(!conio_valid(&wrong));
}
