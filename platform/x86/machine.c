#include "machine.h"
#include "io.h"
#include "core/hal_clock.h"
#include "core/boot_info.h"
#include "storage/trace.h"

#define COM 0x3f8
static void serial_init(void) {
    out8(COM+1, 0);
    out8(COM+3, 0x80);
    out8(COM, 1);
    out8(COM+1, 0);
    out8(COM+3, 3);
    out8(COM+2, 0xc7);
    out8(COM+4, 3);
}
void serial(const char* s) {
    while (*s) {
        unsigned wait = 100000;
        while (!(in8(COM+5) & 0x20)) if (!--wait) return;
        out8(COM, (uint8_t)*s++);
    }
}

__declspec(noreturn) int _purecall(void) {
    __asm cli
    serial("PANIC pure virtual call\r\n");
    for (;;) { __asm { hlt } }
}

extern int set_boot_info(const BootInfo*);
static void kernel_main(const BootInfo* info) {
    serial_init();
    if(!set_boot_info(info)){serial("BOOT ERROR invalid handoff\r\n");for(;;){__asm hlt}}
    serial(info?"BOOT x86 UEFI protected mode\r\n":"BOOT x86 BIOS protected mode\r\n");
    if (!run_system()) {
        static const char reason[]="Boot failed - see COM1 for diagnostics";
        if(!info){volatile uint16_t* text=(volatile uint16_t*)0xb8000;
        for (unsigned i=0;i<80*25;++i) text[i]=0x4f20;
        for (unsigned i=0;reason[i];++i) text[80+i]=0x4f00|reason[i];}
        trace_dump();
        serial("PANIC system startup\r\n");
        for (;;) { __asm { hlt } }
    }
    trace_dump();
    serial("HALT clean\r\n");
    hal_finish_power();
    for (;;) { __asm { hlt } }
}
__declspec(naked) void start(void) {
    __asm {
        cmp eax,055454649h
        je uefi_entry
        xor ebx,ebx
        mov esp,90000h
uefi_entry:
        mov ax, 10h
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov fs, ax
        mov gs, ax
        cld
        push ebx
        call kernel_main
    }
}
