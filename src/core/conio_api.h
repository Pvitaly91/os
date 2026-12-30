#pragma once
#include "core/devices.h"

// Source-level DOS conio subset. Independent table ABI, same-target C calling convention.
// The library owns one console context for the active foreground application.
#define OS_CONIO_ABI 1u
enum { CONIO_COLUMNS=80, CONIO_ROWS=25 };
typedef struct {
    uint32_t abi, bytes;
    void (*screen)(int,int,int,unsigned,const char*);
    uint8_t (*glyph)(uint8_t,uint8_t);
    int (*event)(Pointer*);
} ConioHost;
typedef struct {
    uint32_t abi, bytes;
    void (*reset)(void);
    // OS extensions: zero-based padded/clipped field, UTF-8 glyph conversion, native events.
    void (*field)(int,int,int,unsigned,const char*);
    uint8_t (*glyph)(uint8_t,uint8_t);
    int (*event)(Pointer*);
    // Classic window/cursor coordinates are one-based.
    void (*window)(int,int,int,int);
    void (*gotoxy)(int,int);
    int (*wherex)(void);
    int (*wherey)(void);
    void (*textcolor)(int);
    void (*textbackground)(int);
    void (*textattr)(int);
    void (*clrscr)(void);
    void (*clreol)(void);
    int (*putch)(int);
    int (*cputs)(const char*);
    int (*cprintf)(const char*,...);
    int (*getch)(void);
    int (*getche)(void);
} OsConio;
typedef int (*ConioStart)(const ConioHost*,OsConio*);
static inline int conio_valid(const OsConio* c) {
    return c && c->abi==OS_CONIO_ABI && c->bytes==sizeof(OsConio) &&
        c->reset && c->field && c->glyph && c->event && c->window && c->gotoxy &&
        c->wherex && c->wherey && c->textcolor && c->textbackground && c->textattr &&
        c->clrscr && c->clreol && c->putch && c->cputs && c->cprintf && c->getch && c->getche;
}
#ifdef __cplusplus
extern "C" {
#endif
int conio_main(const ConioHost*,OsConio*);
#ifdef __cplusplus
}
#endif
