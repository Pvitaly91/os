; El Torito no emulation: all four 512-byte sectors are preloaded.
.386p
BOOT SEGMENT PARA PUBLIC USE16 'CODE'
base EQU 07c00h
params EQU base + 2032
start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, base
    cld
    mov byte ptr [params+12], dl
    sti
    include e820.inc
    mov eax, dword ptr [params]
    mov dword ptr [kernel_bytes], eax
    call check_destination
    mov eax, dword ptr [params+4]
    mov dword ptr [base+(packet-start)+8], eax
load_sector:
    push ds
    push es
    mov dl, byte ptr [params+12]
    mov si, base + (packet-start)
    mov word ptr [si+2], 1
    mov ah, 42h
    int 13h
    pop es
    pop ds
    jc failed
    cmp dword ptr [kernel_dest], kernel_base
    jne copy_sector
    call check_header
copy_sector:
    mov cx, 512
    call copy_high
    inc dword ptr [base+(packet-start)+8]
    mov eax, dword ptr [kernel_dest]
    cmp eax, dword ptr [kernel_end]
    jb load_sector
    call finish_kernel
    mov eax, dword ptr [kernel_entry]
    mov dword ptr [base+(jump_pm-start)], eax
    cli
    lgdt fword ptr [base+(gdtr-start)]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    db 66h, 0ffh, 02eh
    dw base+(jump_pm-start)
failed:
    mov ax, 0e45h
    xor bx, bx
    int 10h
    cli
stop:
    hlt
    jmp stop
    db (510-($-start)) dup(0)
    dw 0aa55h
    include highload.inc
    align 4
packet:
    db 16,0
    dw 1,0,600h
    dq 0
jump_pm:
    dd 0
    dw 8
gdt:
    dq 0
    dq 00cf9a000000ffffh
    dq 00cf92000000ffffh
    dq 00009a000000ffffh
    dq 000092000000ffffh
gdtr:
    dw 39
    dd base+(gdt-start)
    db (2032-($-start)) dup(0)
    dd 0,0,0
    dw 0,0aa55h
BOOT ENDS
END


