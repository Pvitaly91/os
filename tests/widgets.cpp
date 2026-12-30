#include "core/program.hpp"
#include "x86/modules.hpp"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <initializer_list>
#include <cstddef>

#define REQUIRE(x) do { if (!(x)) {std::fprintf(stderr,"widgets.cpp:%d %s\n",__LINE__,#x);std::exit(1);} } while (0)

namespace {
// Pin CONIO 1.0 independently of the version of the application service table.
static_assert(OS_CONIO_ABI==1 && sizeof(OsConio)==8+18*sizeof(void*));
static_assert(sizeof(ConioHost)==8+3*sizeof(void*));
#define SLOT(name,index) static_assert(offsetof(OsConio,name)==8+index*sizeof(void*))
SLOT(reset,0); SLOT(field,1); SLOT(glyph,2); SLOT(event,3);
SLOT(window,4); SLOT(gotoxy,5); SLOT(wherex,6); SLOT(wherey,7);
SLOT(textcolor,8); SLOT(textbackground,9); SLOT(textattr,10); SLOT(clrscr,11);
SLOT(clreol,12); SLOT(putch,13); SLOT(cputs,14); SLOT(cprintf,15);
SLOT(getch,16); SLOT(getche,17);
#undef SLOT

unsigned writes;
char cells[25][81];
unsigned colors[25][80];
std::vector<int> keys;
size_t at;
Pointer click;
void screen(int x,int y,int w,unsigned color,const char* text) {
    REQUIRE(x>=0 && x<80 && y>=0 && y<25 && w>0 && w<=80-x);
    ++writes;
    for (int i=x;i<x+w;++i) {
        cells[y][i]=*text ? *text++ : ' ';
        colors[y][i]=color;
    }
}
int event(Pointer* p) {
    REQUIRE(at<keys.size());
    int k=keys[at++];
    if (k==K_POINTER) { REQUIRE(p); *p=click; }
    return k;
}
uint8_t glyph(uint8_t a,uint8_t b) { return a==0xd0 && b==0x90 ? 0x80 : 0; }
int answer(const OsTui& ui,TuiDialog& d,std::initializer_list<int> input) {
    keys=input; at=0;
    ui.dialog(&d);
    int result=ui.readDialog(&d,1);
    REQUIRE(at==keys.size());
    return result;
}
}
void tuiTest() {
    const ConioHost host{OS_CONIO_ABI,sizeof host,screen,glyph,event};
    OsConio console{};
    REQUIRE(conio_main(&host,&console));
    OsTui ui{OS_TUI_ABI,sizeof ui};
    auto bad=console;
    bad.glyph=nullptr;
    REQUIRE(!tui_main(&bad,&ui) && !tui_valid(&ui));
    ++ui.abi;
    REQUIRE(!tui_main(&console,&ui));
    --ui.abi; --ui.bytes;
    REQUIRE(!tui_main(&console,&ui));
    ++ui.bytes;
    REQUIRE(tui_main(&console,&ui) && tui_valid(&ui) && !writes);
    os::app::Services services{};
    services.abi=OS_MODULE_ABI; services.bytes=sizeof services; services.conio=&console;
    REQUIRE(!os::app::acceptsText(&services));
    auto wrong=ui; wrong.readDialog=nullptr; services.tui=&wrong;
    REQUIRE(!os::app::acceptsText(&services));
    services.tui=&ui;
    REQUIRE(os::app::acceptsText(&services));
    namespace m=os::module;
    REQUIRE(m::layout() && !m::foregroundProgram(m::Id::Tui));
    auto tui=m::find(m::Id::Tui),speaker=m::find(m::Id::Audio);
    REQUIRE(tui && speaker && tui->base==speaker->base && tui->base==m::find(m::Id::Manager)->base); // shared link preference, not a RAM slot
    // Invalid geometry must not touch the screen. All widgets preserve the
    // caller's CONIO window, logical cursor and current colors.
    console.window(4,5,60,20); console.gotoxy(3,2); console.textattr(0x2f);
    ui.frame(-1,0,80,25,"bad"); ui.frame(78,24,40,4,"bad");
    ui.button(75,24,6,"bad",0); ui.progress(80,0,1,1,1);
    REQUIRE(!writes);
    ui.frame(0,0,80,25,"Window");
    REQUIRE((uint8_t)cells[0][0]==0xda && (uint8_t)cells[24][79]==0xd9);
    ui.label(77,2,16,0x1f,u8"АBCD");
    REQUIRE((uint8_t)cells[2][77]==0x80 && cells[2][78]=='B' && cells[2][79]=='>');
    ui.button(2,8,10,"OK",1);
    REQUIRE(colors[8][2]==0x30 && cells[8][2]=='[' && cells[8][11]==']');
    ui.progress(1,1,10,0,0);
    REQUIRE(colors[1][1]==0x07 && colors[1][10]==0x07);
    ui.progress(1,1,10,(uint64_t(1)<<63),UINT64_MAX);
    REQUIRE(colors[1][5]==0x30 && colors[1][6]==0x07);
    ui.progress(1,1,10,90,50);
    REQUIRE(colors[1][10]==0x30);
    REQUIRE(console.wherex()==3 && console.wherey()==2);
    console.putch('!'); REQUIRE(colors[5][5]==0x2f && cells[5][5]=='!');

    TuiList list{31,16,0};
    REQUIRE(!ui.navigate(&list,4,16,K_UP,nullptr) && !list.top && !list.cursor);
    list.count=35;
    REQUIRE(ui.navigate(&list,4,16,K_PAGEDOWN,nullptr) && list.cursor==16 && list.top==16);
    REQUIRE(ui.navigate(&list,4,16,K_END,nullptr) && list.cursor==34 && list.top==32);
    click.pressed=1; click.column=40; click.row=7;
    REQUIRE(!ui.navigate(&list,4,16,K_POINTER,&click) && list.cursor==34);
    click.row=4; REQUIRE(ui.navigate(&list,4,16,K_POINTER,&click) && list.cursor==32);
    REQUIRE(ui.navigate(&list,4,16,K_PAGEUP,nullptr) && list.cursor==16);
    list.count=3; ui.navigate(&list,4,16,0,nullptr);
    REQUIRE(list.cursor==2 && !list.top);
    REQUIRE(ui.navigate(&list,4,16,K_HOME,nullptr) && list.cursor==0);
    REQUIRE(ui.listRow(4,1)==0x70 && colors[4][79]==0x70);
    const TuiOption opts[]={{3,'1',"First","One",1},{5,'2',"Disabled","Two",0},{7,'3',"Third","Three",1}};
    unsigned focus=0; ui.menu(opts,3,focus);
    REQUIRE(colors[3][4]==0x30 && colors[3][8]==0x70);
    REQUIRE(!ui.menuKey(opts,3,&focus,K_DOWN,nullptr) && focus==2);
    REQUIRE(ui.menuKey(opts,3,&focus,K_ENTER,nullptr)=='3');
    REQUIRE(!ui.menuKey(opts,3,&focus,'2',nullptr) && focus==2);
    click.row=3; REQUIRE(ui.menuKey(opts,3,&focus,K_POINTER,&click)=='1' && !focus);
    click.column=76; REQUIRE(!ui.menuKey(opts,3,&focus,K_POINTER,&click));
    char name[7]="abc";
    TuiEdit e{name,sizeof name,3,1};
    REQUIRE(!ui.editKey(&e,'/') && !ui.editKey(&e,'\\'));
    REQUIRE(ui.editKey(&e,K_LEFT) && ui.editKey(&e,'x') && !std::strcmp(name,"abxc"));
    REQUIRE(ui.editKey(&e,K_DELETE) && !std::strcmp(name,"abx"));
    REQUIRE(ui.editKey(&e,K_BACK) && !std::strcmp(name,"ab"));
    REQUIRE(ui.editKey(&e,K_HOME) && ui.editKey(&e,'q') && !std::strcmp(name,"qab"));
    REQUIRE(ui.editKey(&e,K_END) && ui.editKey(&e,'d') && ui.editKey(&e,'e') && ui.editKey(&e,'f'));
    REQUIRE(!ui.editKey(&e,'g') && !std::strcmp(name,"qabdef"));
    ui.input(1,1,4,&e);
    REQUIRE(!std::strncmp(cells[1]+1,"def_",4));
    TuiDialog edit{"Test","Input",nullptr,"Open",&e,TUI_ALLOW_POWER,1};
    REQUIRE(answer(ui,edit,{K_F10})==TUI_POWER);
    REQUIRE(answer(ui,edit,{K_BACK,'y',K_ENTER})==TUI_ACCEPT && !std::strcmp(name,"qabdey"));
    REQUIRE(answer(ui,edit,{K_ESC})==TUI_CANCEL);
    char invalid[2]={'a','b'}; e={invalid,2,0,0};
    REQUIRE(!ui.editKey(&e,K_BACK) && answer(ui,edit,{})==TUI_CANCEL);
    TuiDialog confirm{"Copy file","Replace the file?","D:\\test.txt","Replace",nullptr,TUI_INSPECT_PATH,0};
    REQUIRE(answer(ui,confirm,{K_ENTER})==TUI_CANCEL);
    REQUIRE(answer(ui,confirm,{K_F2})==TUI_INSPECT);
    REQUIRE(answer(ui,confirm,{'n'})==TUI_CANCEL && answer(ui,confirm,{'Y'})==TUI_ACCEPT);
    REQUIRE(answer(ui,confirm,{K_LEFT,K_ENTER})==TUI_ACCEPT);
    REQUIRE(answer(ui,confirm,{K_TAB,K_ENTER})==TUI_CANCEL);
    click.column=26; click.row=14;
    REQUIRE(answer(ui,confirm,{K_POINTER})==TUI_ACCEPT);
    click.column=27; REQUIRE(answer(ui,confirm,{K_POINTER,K_ESC})==TUI_CANCEL);
    click.column=29; REQUIRE(answer(ui,confirm,{K_POINTER})==TUI_CANCEL);
}
