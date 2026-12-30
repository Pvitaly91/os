#pragma once
#include <stdint.h>
#include "storage/block.h"
#ifdef __cplusplus
extern "C" {
#endif
void serial(const char* s);
BlockDevice* ide_device(unsigned unit);
int ide_info(unsigned unit,BlockInfo* out);
int run_system(void);

void font_init(void);
uint8_t cyrillic(uint8_t lead, uint8_t tail);
#ifdef __cplusplus
}
#endif
