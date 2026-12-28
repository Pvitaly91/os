; El Torito, no emulation. SeaBIOS loads 4 x 512 B at 0000:7c00.
; mkiso writes the sector count, first LBA and protected-mode entry in
; the parameter area at the end of the first 512 bytes.
.386p
BOOT SEGMENT PARA PUBLIC USE16 'CODE'
base EQU 07c00h
params EQU base + 496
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
    mov eax, dword ptr [params+2]
    mov dword ptr [base+(packet-start)+8], eax
load_sector:
    mov dl, byte ptr [params+12]
    mov si, base + (packet-start)
    mov ah, 42h
    int 13h
    jc failed
    add word ptr [base+(packet-start)+6], 80h
    inc dword ptr [base+(packet-start)+8]
    dec word ptr [params]
    jnz load_sector
    include e820.inc
    cli
    lgdt fword ptr [base+(gdtr-start)]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    ; Far jump using 32-bit offset and selector 8.
    db 66h, 0ffh, 02eh
    dw params+6
failed:
    mov ax, 0e45h
    xor bx, bx
    int 10h
    cli
stop:
    hlt
    jmp stop
    align 4
packet:
    db 16,0
    dw 1,0,1000h
    dq 0
gdt:
    dq 0
    dq 00cf9a000000ffffh
    dq 00cf92000000ffffh
gdtr:
    dw 23
    dd base+(gdt-start)
    db (496-($-start)) dup(0)
    dw 0
    dd 0,0
    dw 8
    dw 0,0aa55h
BOOT ENDS
END
