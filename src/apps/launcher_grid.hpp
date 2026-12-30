#pragma once
#include "core/gdi_api.h"

namespace os::app::launcher {
// Both sections start at a row boundary. Unused cells never select a
// different program; scrolling is by rows, not by a fixed tile count.
struct Grid {
    unsigned system,user,columns,rows,systemRows,totalRows;
    int width,height;
    static constexpr int RowHeight=104, Margin=12, Footer=42;
    Grid(int w,int h,unsigned builtins,unsigned portable):system(builtins),user(portable),width(w),height(h){
        columns=w>2*Margin?unsigned(w-2*Margin)/126:0;if(!columns)columns=1;
        rows=h>Footer+Margin?unsigned(h-Footer-Margin)/RowHeight:0;if(!rows)rows=1;
        systemRows=(system+columns-1)/columns;
        totalRows=systemRows+(user+columns-1)/columns;
    }
    unsigned count()const{return system+user;}
    unsigned row(unsigned index)const{return index<system?index/columns:systemRows+(index-system)/columns;}
    unsigned col(unsigned index)const{return index<system?index%columns:(index-system)%columns;}
    unsigned index(unsigned r,unsigned c)const{
        if(c>=columns||r>=totalRows)return count();
        const unsigned i=r<systemRows?r*columns+c:system+(r-systemRows)*columns+c;
        return i<(r<systemRows?system:count())?i:count();
    }
    unsigned follow(unsigned selected,unsigned top)const{
        const unsigned target=row(selected);
        if(target<top)top=target;
        if(target>=top+rows)top=target-rows+1;
        const unsigned max=totalRows>rows?totalRows-rows:0;
        return top>max?max:top;
    }
    unsigned vertical(unsigned selected,int delta)const{
        int r=int(row(selected))+delta;
        if(r<0)r=0;if(unsigned(r)>=totalRows)r=int(totalRows)-1;
        unsigned c=col(selected),i=index(unsigned(r),c);
        while(i==count()&&c)i=index(unsigned(r),--c);
        return i<count()?i:selected;
    }
    GdiRect tile(unsigned r,unsigned c,unsigned top)const{
        const int span=width-2*Margin;
        const int x=Margin+int(c)*span/int(columns);
        const int end=Margin+int(c+1)*span/int(columns);
        return {x,Margin+18+int(r-top)*RowHeight,end-x-7,RowHeight-23};
    }
    unsigned hit(int x,int y,unsigned top)const{
        for(unsigned r=top;r<totalRows&&r-top<rows;++r)for(unsigned c=0;c<columns;++c){
            const unsigned i=index(r,c);
            if(i<count()&&tile(r,c,top).contains(x,y))return i;
        }
        return count();
    }
};
}
