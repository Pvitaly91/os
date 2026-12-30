#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
// Monotonic modulo-2^32 clock in 10 ns units. Interval comparisons must
// use unsigned subtraction; callers must sample within one wrap period.
uint32_t hal_clock_now(void);
void hal_finish_power(void);
#ifdef __cplusplus
}
#endif
