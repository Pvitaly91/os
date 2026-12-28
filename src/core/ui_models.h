#pragma once
#include "core/devices.h"

typedef struct { unsigned cursor, top, count; } TuiList;
typedef struct {
    int row, key;
    const char *caption, *value;
    int enabled;
} TuiOption;
typedef struct {
    char* data;
    unsigned capacity, cursor; // US ASCII, capacity includes the final NUL
    int singleName;             // reject slash and backslash
} TuiEdit;
enum { TUI_INSPECT_PATH=1, TUI_ALLOW_POWER=2 };
enum { TUI_CANCEL, TUI_ACCEPT, TUI_INSPECT, TUI_POWER };
typedef struct {
    const char *title, *message, *detail, *action;
    TuiEdit* edit;             // null for a confirmation
    unsigned flags;
    int acceptFocused;         // zero is the safe default for confirmations
} TuiDialog;


// A hit is the zero-based row on the current page, or -1 outside the list.
static inline int ui_navigate(TuiList* l,int rows,int key,int hit) {
    if (!l || rows<1) return 0;
    if (!l->count) { l->top=l->cursor=0; return 0; }
    unsigned last=l->count-1, step=(unsigned)rows;
    if (l->cursor>last) l->cursor=last;
    l->top=l->cursor/step*step;
    switch (key) {
    case K_UP: if (l->cursor) --l->cursor; break;
    case K_DOWN: if (l->cursor<last) ++l->cursor; break;
    case K_HOME: l->cursor=0; break;
    case K_END: l->cursor=last; break;
    case K_PAGEUP: l->cursor=l->cursor>step ? l->cursor-step : 0; break;
    case K_PAGEDOWN: l->cursor=last-l->cursor>step ? l->cursor+step : last; break;
    case K_POINTER:
        if (hit<0 || hit>=rows || (unsigned)hit>last-l->top) return 0;
        l->cursor=l->top+(unsigned)hit;
        break;
    default: return 0;
    }
    l->top=l->cursor/step*step;
    return 1;
}
