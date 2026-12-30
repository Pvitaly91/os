; Common 386 BIOS high-memory loader. Disk transfers use the conventional
; bounce buffer; no BIOS request crosses the 1 MiB boundary.
kernel_base EQU 100000h
kernel_ceiling EQU 0c0000000h
kernel_bytes EQU 06c00h
kernel_entry EQU 06c04h
kernel_dest EQU 06c08h
kernel_sum EQU 06c0ch
kernel_end EQU 06c10h

; Verify the complete destination against enabled E820 descriptors BEFORE
; any write. Allow adjoining usable ranges, reject any reserved overlap.
check_destination:
    cmp dword ptr [mapinfo], 0534d4150h
    jne near ptr failed
    mov eax, dword ptr [kernel_bytes]
    cmp eax, 4096
    jbe near ptr failed
    test eax, 4095
    jnz near ptr failed
    add eax, kernel_base
    jc near ptr failed
    cmp eax, kernel_ceiling
    jae near ptr failed
    mov dword ptr [kernel_end], eax
    mov ebx, kernel_base
range_step:
    mov edi, ebx
    mov si, mapinfo+8
    mov cx, word ptr [mapinfo+4]
range_scan:
    test dword ptr [si+20], 1
    jz range_next
    cmp dword ptr [si+4], 0
    jne range_next
    mov eax, dword ptr [si]
    cmp eax, dword ptr [kernel_end]
    jae range_next
    mov edx, dword ptr [si+8]
    cmp dword ptr [si+12], 0
    jne range_top
    test edx, edx
    jz range_next
    add edx, eax
    jnc range_end
range_top:
    mov edx, 0ffffffffh
range_end:
    cmp edx, kernel_base
    jbe range_next
    cmp dword ptr [si+16], 1
    jne near ptr failed
    cmp dword ptr [si+20], 1
    jne near ptr failed
    cmp eax, ebx
    ja range_next
    cmp edx, edi
    jbe range_next
    mov edi, edx
range_next:
    add si, 24
    loop range_scan
    cmp edi, dword ptr [kernel_end]
    jae range_ok
    cmp edi, ebx
    jbe near ptr failed
    mov ebx, edi
    jmp range_step
range_ok:
    ; Standard BIOS A20 request, followed by a verified fast-gate fallback.
    call a20_test
    jnc a20_ready
    push ds
    push es
    mov ax, 2401h
    int 15h
    pop es
    pop ds
    call a20_test
    jnc a20_ready
    in al, 92h
    and al, 0feh
    or al, 2
    out 92h, al
    call a20_test
    jc near ptr failed
a20_ready:
    mov dword ptr [kernel_dest], kernel_base
    mov dword ptr [kernel_sum], 0
    ret

; CF set if aliasing; preserve the scratch byte and never write high RAM.
a20_test:
    pushf
    cli
    push es
    mov ax, 0ffffh
    mov es, ax
    mov bl, byte ptr [500h]
    mov byte ptr [500h], 0
    mov al, byte ptr es:[510h]
    mov byte ptr [500h], 0ffh
    mov ah, byte ptr es:[510h]
    mov byte ptr [500h], bl
    pop es
    popf
    cmp ax, 0ff00h
    je a20_off
    clc
    ret
a20_off:
    stc
    ret

; First bounce buffer contains the complete header.
check_header:
    cmp dword ptr [6000h], 3233534fh
    jne near ptr failed
    mov eax, dword ptr [kernel_bytes]
    cmp dword ptr [6004h], eax
    jne near ptr failed
    mov edx, dword ptr [6008h]
    cmp edx, kernel_base+4096
    jb near ptr failed
    mov ecx, dword ptr [6010h]
    cmp ecx, 8192
    jb near ptr failed
    cmp ecx, eax
    ja near ptr failed
    test ecx, 4095
    jnz near ptr failed
    add ecx, kernel_base
    cmp edx, ecx
    jae near ptr failed
    mov dword ptr [kernel_entry], edx
    ret

; CX dwords in DS:6000. Enter protected mode briefly to copy using a flat
; 32-bit data descriptor. Return with normal real-mode segments and flags.
copy_high:
    pushad
    pushf
    cli
    lgdt fword ptr [base+(gdtr-start)]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    db 0eah
    dw base+(copy_pm-start),18h
copy_pm:
    mov ax, 20h
    mov ds, ax
    mov ax, 10h
    mov fs, ax
    mov esi, 6000h
    mov edi, dword ptr [kernel_dest]
    mov edx, dword ptr [kernel_sum]
copy_dword:
    mov eax, dword ptr [esi]
    mov dword ptr fs:[edi], eax
    add edx, eax
    add esi, 4
    add edi, 4
    loop copy_dword
    mov dword ptr [kernel_dest], edi
    mov dword ptr [kernel_sum], edx
    mov ax, 20h
    mov fs, ax
    mov eax, cr0
    and al, 0feh
    mov cr0, eax
    db 0eah
    dw base+(copy_real-start),0
copy_real:
    xor ax, ax
    mov ds, ax
    xor ax, ax
    mov fs, ax
    popf
    popad
    ret

finish_kernel:
    mov eax, dword ptr [kernel_dest]
    cmp eax, dword ptr [kernel_end]
    jne near ptr failed
    cmp dword ptr [kernel_sum], 0
    jne near ptr failed
    ret

