#include "apps/launcher_grid.hpp"
#include "apps/scroll_api.hpp"
#include <cstdio>
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"launcher_grid.cpp:%d %s\n",__LINE__,#x);return 1;}}while(0)
using os::app::launcher::Grid;
int main(){
    Grid normal(620,340,4,1);
    CHECK(normal.columns==4&&normal.rows==2&&normal.totalRows==2);
    CHECK(normal.index(1,0)==4&&normal.index(1,1)==5);
    CHECK(normal.vertical(3,1)==4&&normal.vertical(4,-1)==0);
    Grid many(620,340,5,70);
    CHECK(many.systemRows==2&&many.index(1,1)==75&&many.index(2,0)==5);
    CHECK(many.follow(74,0)==many.totalRows-many.rows);
    for(int w=218;w<=1600;w+=47)for(int h=181;h<=900;h+=59){
        Grid g(w,h,4,99);
        for(unsigned i=0;i<g.count();++i){
            const unsigned top=g.follow(i,0),r=g.row(i);
            const auto rect=g.tile(r,g.col(i),top);
            CHECK(r>=top&&r-top<g.rows);
            CHECK(rect.x>=0&&rect.x+rect.w<=w&&rect.y>=0&&rect.y+rect.h<=h-Grid::Footer);
            CHECK(g.hit(rect.x+rect.w/2,rect.y+rect.h/2,top)==i);
        }
        CHECK(g.hit(0,0,0)==g.count());
    }
    os::app::ScrollBar bar; GdiRect track{0,0,14,100};Pointer p{};unsigned offset=0;
    CHECK(bar.input(K_SCROLL_DOWN,p,track,100,10,offset)&&offset==3);
    CHECK(bar.input(K_SCROLL_UP,p,track,100,10,offset)&&offset==0);
    p.x=7;p.y=90;p.buttons=p.pressed=1;CHECK(bar.input(K_POINTER,p,track,100,10,offset)&&offset==10);
    auto thumb=bar.thumb(track,100,10,offset);p.y=thumb.y+2;CHECK(bar.input(K_POINTER,p,track,100,10,offset)&&bar.dragging);
    p.pressed=0;p.y=100;CHECK(bar.input(K_POINTER,p,track,100,10,offset)&&offset==90);
    p.buttons=0;CHECK(bar.input(K_POINTER,p,track,100,10,offset)&&!bar.dragging);
    CHECK(!bar.input(K_SCROLL_DOWN,p,track,5,10,offset)&&offset==0);
    CHECK(bar.scale(100,4000000000u,4000000000u)==100);
    std::puts("PASS launcher grid: responsive geometry, grouped rows, paging and hit testing");
    return 0;
}
