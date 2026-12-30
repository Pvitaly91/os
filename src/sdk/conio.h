#pragma once
#include "core/conio_api.h"

// Include this header instead of the host CRT's conio.h in native OS apps.
// Bind once per translation unit before using the classic names.
// This facade contains no drawing implementation and no DOS interrupts.
static const OsConio* os_conio;
static inline int conio_bind(const OsConio* api) {
    os_conio=conio_valid(api) ? api : 0; return os_conio!=0;
}
enum { BLACK=0, BLUE, GREEN, CYAN, RED, MAGENTA, BROWN, LIGHTGRAY,
       DARKGRAY, LIGHTBLUE, LIGHTGREEN, LIGHTCYAN, LIGHTRED, LIGHTMAGENTA, YELLOW, WHITE };
#define window       (os_conio->window)
#define gotoxy       (os_conio->gotoxy)
#define wherex       (os_conio->wherex)
#define wherey       (os_conio->wherey)
#define textcolor    (os_conio->textcolor)
#define textbackground (os_conio->textbackground)
#define textattr     (os_conio->textattr)
#define clrscr       (os_conio->clrscr)
#define clreol       (os_conio->clreol)
#define putch        (os_conio->putch)
#define cputs        (os_conio->cputs)
#define cprintf      (os_conio->cprintf)
#define getch        (os_conio->getch)
#define getche       (os_conio->getche)
