#pragma once
#include "core/conio_api.h"
#include "core/ui_models.h"

// TUI 1.0: zero-based character cells. The application owns every string,
// input buffer and selection. The library retains only the console table.
#define OS_TUI_ABI 1u
typedef struct {
    uint32_t abi, bytes;
    void (*label)(int x,int y,int width,unsigned attr,const char* utf8);
    void (*frame)(int x,int y,int width,int height,const char* title);
    void (*button)(int x,int y,int width,const char* caption,int focused);
    void (*progress)(int x,int y,int width,uint64_t value,uint64_t total);
    // key=0 normalizes cursor/top after reload. Returns 1 for handled input.
    int (*navigate)(TuiList*,int firstRow,int rows,int key,const Pointer*);
    unsigned (*listRow)(int row,int selected);
    void (*menu)(const TuiOption*,unsigned count,unsigned selected);
    int (*menuKey)(const TuiOption*,unsigned count,unsigned* selected,int key,const Pointer*);
    void (*input)(int x,int y,int width,const TuiEdit*);
    int (*editKey)(TuiEdit*,int key);
    // Draw before announcing readiness. readDialog handles subsequent redraws.
    void (*dialog)(const TuiDialog*);
    int (*readDialog)(TuiDialog*,int mouse);
} OsTui;
typedef int (*TuiStart)(const OsConio*,OsTui*);
static inline int tui_valid(const OsTui* t) {
    return t && t->abi==OS_TUI_ABI && t->bytes==sizeof(OsTui) &&
        t->label && t->frame && t->button && t->progress && t->navigate &&
        t->listRow && t->menu && t->menuKey && t->input && t->editKey &&
        t->dialog && t->readDialog;
}
#ifdef __cplusplus
extern "C" {
#endif
int tui_main(const OsConio*,OsTui*);
#ifdef __cplusplus
}
#endif
