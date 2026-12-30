; Ring 0 kernel, optional Ring 3 tasks. A handoff or timer interrupt uses the same
; saved-stack format. In the latter case the ISR frame remains on the task
; stack and IRETD restores the original interrupted EIP and EFLAGS.
.686p
.xmm
.model flat,C
option casemap:none
.data
fp_mode dd 0
ALIGN 8
user_gdt LABEL QWORD
    dq 0
    dq 00cf9a000000ffffh            ; 08 kernel code
    dq 00cf92000000ffffh            ; 10 kernel data
    dq 00cffa000000ffffh            ; 18 user code (selector 1b)
    dq 00cff2000000ffffh            ; 20 user data (selector 23)
    dq 0000890000000067h            ; 28 available 32-bit TSS, 104 bytes
user_gdtr dw 47
    dd OFFSET user_gdt
ALIGN 4
user_tss db 104 dup(0)
.code
user_initialize PROC
    pushfd
    cli
    mov eax,OFFSET user_tss
    mov word ptr [user_gdt+42],ax
    shr eax,16
    mov byte ptr [user_gdt+44],al
    mov byte ptr [user_gdt+47],ah
    mov word ptr [user_tss+8],10h   ; SS0
    mov word ptr [user_tss+102],104 ; I/O bitmap outside limit: deny all I/O
    lgdt fword ptr [user_gdtr]
    mov ax,28h
    ltr ax
    popfd
    ret
user_initialize ENDP
user_kernel_stack PROC
    mov eax,[esp+4]
    mov dword ptr [user_tss+4],eax  ; ESP0, supervisor-only physical alias
    ret
user_kernel_stack ENDP
user_enter PROC
    cli
    mov eax,[esp+4]                 ; entry VA
    mov edx,[esp+8]                 ; user ESP
    push 23h
    push edx
    push 202h                      ; IF=1, IOPL=0, no NT/VM
    push 1bh
    push eax
    mov ax,23h
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax
    xor eax,eax
    xor ebx,ebx
    xor ecx,ecx
    xor edx,edx
    xor esi,esi
    xor edi,edi
    xor ebp,ebp
    iretd
user_enter ENDP
; Returns 0 without a hardware FPU, 1 for legacy x87/MMX, 2 for FXSR/SSE.
; The clean state is saved to a 16-byte-aligned 512-byte area.
task_fpu_init PROC
    push ebx
    pushfd
    pop eax
    mov ecx,eax
    xor eax,200000h
    push eax
    popfd
    pushfd
    pop eax
    push ecx
    popfd
    xor eax,ecx
    test eax,200000h
    jz init_done
    xor eax,eax
    cpuid
    test eax,eax
    jz init_done
    mov eax,1
    cpuid
    test edx,1
    jz init_done
    mov eax,cr0
    and eax,0fffffff3h             ; EM=0, TS=0
    or eax,22h                    ; MP=1, NE=1
    mov cr0,eax
    fninit
    mov ecx,[esp+8]
    mov fp_mode,1
    and edx,03000000h
    cmp edx,03000000h             ; FXSR and SSE
    jne init_legacy
    mov eax,cr4
    or eax,600h                   ; OSFXSR, OSXMMEXCPT
    mov cr4,eax
    push 1f80h
    ldmxcsr [esp]
    add esp,4
    xorps xmm0,xmm0
    xorps xmm1,xmm1
    xorps xmm2,xmm2
    xorps xmm3,xmm3
    xorps xmm4,xmm4
    xorps xmm5,xmm5
    xorps xmm6,xmm6
    xorps xmm7,xmm7
    fxsave [ecx]
    mov fp_mode,2
    jmp init_done
init_legacy:
    fnsave [ecx]
    frstor [ecx]
init_done:
    mov eax,fp_mode
    pop ebx
    ret
task_fpu_init ENDP

task_switch PROC
    pushfd
    cli
    pushad
    mov eax,[esp+48]                 ; old FPU state
    mov edx,[esp+52]                 ; new FPU state
    cmp fp_mode,2
    je switch_fx
    cmp fp_mode,1
    jne switch_stack
    fnsave [eax]
    frstor [edx]
    jmp switch_stack
switch_fx:
    fxsave [eax]
    fxrstor [edx]
switch_stack:
    mov eax,[esp+40]                 ; &old ESP
    mov [eax],esp
    mov edx,[esp+44]                 ; new ESP
    mov ecx,[esp+56]                 ; new CR3
    cmp edx,0c0000000h
    jae switch_to_task
    mov esp,edx                      ; shared kernel stack first
    mov cr3,ecx
    jmp switch_restore
switch_to_task:
    mov cr3,ecx                      ; old kernel stack remains mapped
    mov esp,edx
switch_restore:
    popad
    popfd
    ret
task_switch ENDP
vm_enable_paging PROC
    mov eax,cr4
    and eax,0ffffff4fh              ; PSE, PAE, PGE clear
    mov cr4,eax
    mov eax,cr0
    or eax,80010000h                 ; PG and WP
    mov cr0,eax
    ret
vm_enable_paging ENDP
PUBLIC vm_read_site,vm_write_site,vm_probe_resume
vm_test_read PROC
    mov eax,[esp+4]
vm_read_site LABEL NEAR
    mov eax,[eax]
    xor eax,eax
    ret
vm_test_read ENDP
vm_test_write PROC
    mov eax,[esp+4]
    mov edx,[eax]
vm_write_site LABEL NEAR
    mov [eax],edx
    xor eax,eax
    ret
vm_test_write ENDP
vm_probe_resume LABEL NEAR
    mov eax,1
    ret
END
