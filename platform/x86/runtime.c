#include <string.h>
#include <stdint.h>

// x86 MSVC emits this callee-clean helper for FatFs's unsigned 64-bit seek.
static uint64_t __stdcall divide64(uint64_t n, uint64_t d) {
    if (!d) return 0;
    uint64_t bit = 1, q = 0;
    while (d <= (n >> 1)) {
        d <<= 1;
        bit <<= 1;
    }
    while (bit) {
        if (n >= d) { n -= d; q |= bit; }
        bit >>= 1;
        d >>= 1;
    }
    return q;
}
__declspec(naked) void _aulldiv(void) {
    __asm { jmp divide64 }
}

void* memcpy(void* dest, const void* src, size_t n) {
    unsigned char* d = dest;
    const unsigned char* s = src;
    while (n--) *d++ = *s++;
    return dest;
}
void* memset(void* dest, int c, size_t n) {
    unsigned char* d = dest;
    while (n--) *d++ = (unsigned char)c;
    return dest;
}
int memcmp(const void* a, const void* b, size_t n) {
    const unsigned char *p = a, *q = b;
    while (n--) {
        if (*p != *q) return *p - *q;
        ++p; ++q;
    }
    return 0;
}
size_t strlen(const char* s) {
    const char* end = s;
    while (*end) ++end;
    return end - s;
}
int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return (unsigned char)*a - (unsigned char)*b;
}
char* strchr(const char* s, int c) {
    do { if (*s == (char)c) return (char*)s; } while (*s++);
    return NULL;
}
