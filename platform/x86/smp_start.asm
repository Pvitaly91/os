; Relocation-free SIPI blob: startup CS = page / 16.
.686p
.xmm
.model flat,C
option casemap:none
PUBLIC smp_trampoline_begin,smp_trampoline_protected,smp_trampoline_end
PUBLIC smp_wake_entry,smp_spurious_entry,smp_fault_entry,smp_park
EXTERN smp_wake:PROC
EXTERN smp_trap:PROC
PUBLIC smp_user_enter,smp_ap_entries,smp_enable_sse,smp_storage_enter
.code
smp_trampoline_begin LABEL BYTE
    db 0fah,0fch
    db 08ch,0c8h,08eh,0d8h
    db 08eh,0c0h,08eh,0d0h
    db 066h,00fh,0b7h,0f0h
    db 066h,0c1h,0e6h,04h
    db 066h,00fh,001h,016h,00h,00fh ; lgdt [0f00h], 32-bit base
    db 00fh,020h,0c0h
    db 066h,083h,0c8h,01h
    db 00fh,022h,0c0h
    db 066h,0ffh,02eh,08h,00fh      ; far jump [0f08h]
smp_trampoline_protected LABEL BYTE
    mov ax,10h
    mov ds,ax
    mov es,ax
    mov ss,ax
    mov fs,ax
    mov gs,ax
    mov esp,[esi+0f10h]
    xor ebp,ebp
    mov eax,[esi+0f20h]
    mov cr3,eax
    mov eax,cr0
    or eax,80010000h
    mov cr0,eax
    jmp short ap_paged
ap_paged:
    lidt fword ptr [esi+0f14h]
    push dword ptr [esi+0f24h]
    mov eax,[esi+0f28h]
    call eax
    cli
ap_dead:
    hlt
    jmp ap_dead
smp_trampoline_end LABEL BYTE
smp_wake_entry PROC
    pushad
    cld
    call smp_wake
    popad
    iretd
smp_wake_entry ENDP
smp_spurious_entry PROC
    iretd
smp_spurious_entry ENDP
smp_fault_entry PROC
    cli
ap_fault:
    hlt
    jmp ap_fault
smp_fault_entry ENDP
; No stack accesses after acknowledgement. BSP resets AP before freeing RAM.
smp_park PROC
    cli
    mov eax,[esp+4]
    mov dword ptr [eax],1
park:
    hlt
    jmp park
smp_park ENDP
smp_enable_sse PROC
    mov eax,cr4
    or eax,600h
    mov cr4,eax
    ret
smp_enable_sse ENDP
; Dedicated AP trap stack (TSS.ESP0) does not overlap the AP worker stack.
; Run a kernel-only storage job on its lazily allocated stack.
smp_storage_enter PROC
    push ebx
    mov ebx,esp
    mov eax,[ebx+8]
    mov edx,[ebx+12]
    mov ecx,[ebx+16]
    mov esp,eax
    and esp,0fffffff0h
    push ecx
    call edx
    mov esp,ebx
    pop ebx
    ret
smp_storage_enter ENDP
smp_user_enter PROC
    push ebp
    push ebx
    push esi
    push edi
    mov eax,[esp+28]
    mov [eax],esp
    mov eax,[esp+24]
    mov edx,[esp+20]
    mov cr3,eax
    mov esp,edx
    pop gs
    pop fs
    pop es
    pop ds
    popad
    add esp,8
    iretd
smp_user_enter ENDP
ap_common:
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
    call smp_trap
    add esp,4
    test eax,eax
    jnz ap_return_worker
    pop gs
    pop fs
    pop es
    pop ds
    popad
    add esp,8
    iretd
ap_return_worker:
    mov esp,eax
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret
ap_entry MACRO num
    ap_isr&num LABEL NEAR
    IF (num NE 8) AND (num NE 10) AND (num NE 11) AND (num NE 12) AND (num NE 13) AND (num NE 14) AND (num NE 17) AND (num NE 21) AND (num NE 29) AND (num NE 30)
        push 0
    ENDIF
    push num
    jmp ap_common
ENDM
n = 0
REPT 256
    ap_entry %n
    n = n + 1
ENDM
.data
ALIGN 4
smp_ap_entries LABEL DWORD
ap_address MACRO v
    dd OFFSET ap_isr&v
ENDM
n = 0
REPT 256
    ap_address %n
    n = n + 1
ENDM
END
