#pragma once
#include <stdint.h>

// Client-local callbacks. All returned coverage bytes are read-only and live
// until the owning process exits. No structure here is passed to the kernel.
#define OS_UIFX_ABI 1u
enum { UIFX_DRIVE, UIFX_FOLDER, UIFX_FILE, UIFX_SETTINGS, UIFX_PHOTO, UIFX_ICON_COUNT };
typedef struct UiFx {
    uint32_t abi,bytes;
    const uint8_t* (*glyph)(unsigned byteCode);       // 9 x 14
    const uint8_t* (*icon)(unsigned id,unsigned size); // 22 or 44, square
    unsigned (*corner)(unsigned x,unsigned y);        // 5 x 5 upper left
    unsigned (*ease)(unsigned elapsed,unsigned duration);
} UiFx;
typedef int (*UiFxStart)(UiFx*);
static inline int uifx_valid(const UiFx* f){
    return f && f->abi==OS_UIFX_ABI && f->bytes==sizeof(*f) &&
        f->glyph && f->icon && f->corner && f->ease;
}
#ifdef __cplusplus
extern "C"
#endif
int uifx_main(UiFx*);
