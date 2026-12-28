#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void serial(const char* s);
void bind_ide(void);
int run_system(void);
void font_init(void);
uint8_t cyrillic(uint8_t lead, uint8_t tail);
#ifdef __cplusplus
}
#endif
