#pragma once
#include <stdint.h>
#define OS_UIFX_ABI 1u
#define OS_UIFX_SVG_ABI 2u
#define UIFX_SVG_LIMIT 2048u
#define UIFX_ICON_MIN 16u
#define UIFX_ICON_MAX 64u
enum {
#define UI_ICON(id,name) UIFX_##id,
#include "core/ui_icons.def"
#undef UI_ICON
    UIFX_RESOURCE_COUNT, UIFX_ICON_COUNT=5
};
// Glyphs live for the process. An icon mask is valid until the next icon call.
typedef struct UiFx {
    uint32_t abi,bytes;
    const uint8_t* (*glyph)(unsigned byteCode);
    const uint8_t* (*icon)(unsigned id,unsigned size);
    unsigned (*corner)(unsigned x,unsigned y);
    unsigned (*ease)(unsigned elapsed,unsigned duration);
} UiFx;
typedef unsigned (*UiIconRead)(unsigned id,char* buffer,unsigned capacity);
typedef struct UiIconStats {
    unsigned hits,misses,evictions,custom,fallback,invalid,bytes;
} UiIconStats;
typedef struct UiFx2 {
    UiFx base;
    void (*configure)(UiIconRead);
    void (*stats)(UiIconStats*);
} UiFx2;
typedef int (*UiFxStart)(UiFx*);
static inline int uifx_valid(const UiFx* f){
    return f && f->abi==OS_UIFX_ABI && f->bytes==sizeof(*f) &&
        f->glyph && f->icon && f->corner && f->ease;
}
#ifdef __cplusplus
extern "C"
#endif
int uifx_main(UiFx*);
