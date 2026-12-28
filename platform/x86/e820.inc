; Inline real-mode fragment shared by the HDD and El Torito loaders.
; 5000..5c07: signature, count, up to 128 entries of 24 bytes. Leave the
; signature clear on errors or truncation. DS=ES=0 on entry and exit.
mapinfo EQU 05000h
    xor ebx, ebx
    mov dword ptr [mapinfo], ebx
    mov dword ptr [mapinfo+4], ebx
    mov di, mapinfo+8
mem_next:
    mov eax, 0e820h
    mov edx, 0534d4150h              ; 'SMAP'
    mov ecx, 24
    mov dword ptr [di+20], 1         ; default attributes for 20-byte replies
    push ds
    push es
    push di
    stc
    int 15h
    pop di
    pop es
    pop ds
    jc mem_end                       ; also legal after the final descriptor
    cmp eax, 0534d4150h
    jne mem_bad
    cmp ecx, 24
    je mem_record
    cmp ecx, 20
    jne mem_bad
    mov dword ptr [di+20], 1
mem_record:
    inc dword ptr [mapinfo+4]
    test ebx, ebx
    jz mem_end
    add di, 24
    cmp di, mapinfo+8+128*24
    jb mem_next
    jmp short mem_bad
mem_end:
    cmp dword ptr [mapinfo+4], 0
    je mem_bad
    mov dword ptr [mapinfo], 0534d4150h
mem_bad:
    cld
