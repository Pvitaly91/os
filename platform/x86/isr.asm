; IA-32, Ring 0 and Ring 3. CPU pushes user ESP/SS on a privilege change.
.386p
.model flat, C
option casemap:none
EXTERN interrupt_dispatch:PROC
PUBLIC interrupt_entries
.code
interrupt_common:
    pushad
    push ds
    push es
    push fs
    push gs
    mov ax,10h
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    cld
    push esp
    call interrupt_dispatch
    add esp,4
    pop gs
    pop fs
    pop es
    pop ds
    popad
    add esp,8                       ; vector and error code
    iretd

; Supply a zero error word only when the CPU does not push one. The
; address table keeps IDT construction independent of instruction length.
make_entry MACRO n
    entry&n LABEL NEAR
    IF (n NE 8) AND (n NE 10) AND (n NE 11) AND (n NE 12) AND (n NE 13) AND (n NE 14) AND (n NE 17) AND (n NE 21) AND (n NE 29) AND (n NE 30)
        push 0
    ENDIF
    push n
    jmp interrupt_common
ENDM
number = 0
REPT 256
    make_entry %number
    number = number + 1
ENDM

; A one-shot software interrupt validates the complete return path, including
; the direction flag. The same gate also serves the validated Ring 3 ABI.
interrupt_probe PROC
    mov eax,13579bdfh
    std
    int 80h
    pushfd
    pop edx
    cld
    and edx,400h
    cmp eax,13579bdfh
    jne failure
    mov eax,edx
    ret
failure:
    xor eax,eax
    ret
interrupt_probe ENDP

entry_address MACRO n
    dd OFFSET entry&n
ENDM
; Startup-only address table, not executable stubs. Pack it in the existing kernel data page.
.data
ALIGN 4
interrupt_entries LABEL DWORD
number = 0
REPT 256
    entry_address %number
    number = number + 1
ENDM
END
