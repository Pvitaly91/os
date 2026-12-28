#pragma once
#include "core/display.h"
#ifdef __cplusplus
extern "C" {
#endif
void console_view(const ConsoleView* view,int reset);
void console_write(int x,int y,int n,unsigned attr,const char* data);
void console_present(const uint8_t* font);
#ifdef __cplusplus
}
#endif
