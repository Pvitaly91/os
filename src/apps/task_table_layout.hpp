#pragma once
#include "core/gdi_api.h"

namespace os::app::settings {
// The same rectangles are used for the header, data and hit-testing.
struct TaskColumns {
    static constexpr int RowHeight=24, IconSize=20;
    GdiRect id,name,state,cpu,ram,ring;
    int headerY,firstY,iconX;
    unsigned per;
    bool compact;
    explicit TaskColumns(GdiRect b) {
        compact=b.w<500;
        const int ringX=b.x+b.w-43;
        const int cpuX=b.x+b.w-(compact?118:166),ramX=b.x+b.w-(compact?70:115);
        iconX=b.x+(compact?38:48);
        id={b.x+4,0,iconX-b.x-7,0};
        const int stateX=compact?b.x+174:b.x+200+(b.w>740?100:0);
        name={iconX+IconSize+4,0,stateX-iconX-IconSize-8,0};
        state={stateX,0,cpuX-stateX-4,0};
        cpu={cpuX,0,ramX-cpuX-4,0};
        ram={ramX,0,(compact?b.x+b.w:ringX)-ramX-4,0};
        ring={ringX,0,compact?0:39,0};
        headerY=b.y+97;firstY=headerY+24;
        const int rows=(b.h-179)/RowHeight;per=rows>0?unsigned(rows):1;
    }
};
}
