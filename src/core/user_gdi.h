#pragma once
#include "core/gdi_api.h"
#include "core/gdi_fx.h"

// Ring 3 ABI: host callbacks are addresses in the calling process. No Display,
// driver object, screen plane, video memory or supervisor pointer is exposed.
#define OS_USER_GDI_ABI 3u
typedef struct {
    uint32_t abi,bytes;
    void (*fill)(int,int,int,int,unsigned);
    void (*text)(int,int,unsigned,const char*); // already encoded, GUI_FONT_W advance
} GdiHost;
// Request only. Existing callers still receive the exact v3 UserGdi layout.
#define OS_GDI_FX_HOST 4u
typedef struct {
    GdiHost base;
    const UiFx* effects;
    GdiDecor* decor;
} GdiHostFx;
typedef struct {
    uint32_t* pixels;
    uint32_t width,height,stride,capacity; // stride and capacity in pixels
} GdiSurface;
typedef struct {
    uint32_t abi,bytes;
    OsGdi draw;
    int (*clip)(GdiRect); // host/client coordinates; no effect on kernel permissions
    int (*surface)(const GdiSurface*); // private/shared XRGB8888 mapping, NULL unbinds
    int (*surfaceAt)(const GdiSurface*,int,int); // logical origin of compact canvas
    int (*damage)(GdiRect*); // local dirty bounding rectangle; consumes it
    int (*fontRows)(const uint8_t*,uint32_t); // caller-owned GUI_FONT_ATLAS_BYTES coverage atlas; NULL clears
} UserGdi;
typedef int (*UserGdiStart)(const GdiHost*,UserGdi*);
static inline int user_gdi_valid(const UserGdi* g) {
    return g && g->abi==OS_USER_GDI_ABI && g->bytes==sizeof(*g) &&
           gdi_valid(&g->draw) && g->clip && g->surface && g->surfaceAt && g->damage && g->fontRows;
}
#ifdef __cplusplus
extern "C"
#endif
int gdi_main(const GdiHost*,UserGdi*);
