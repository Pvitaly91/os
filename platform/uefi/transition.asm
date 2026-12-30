; Copied into a page reserved alongside the loaded IA-32 kernel.
; RCX=entry, RDX=BootInfo, R8=stack top, all below 4 GiB.
option casemap:none
PUBLIC transition_start,transition_end
.code
transition_start LABEL BYTE
    cli
    cld
    mov esi,ecx
    mov ebx,edx
    mov rsp,r8
    sub rsp,16
    mov word ptr [rsp],23
    lea rax,gdt
    mov qword ptr [rsp+2],rax
    lgdt fword ptr [rsp]
    add rsp,16
    lea rax,compat
    push 8
    push rax
    db 048h,0cbh ; RETFQ, load the 32-bit code selector
compat:
    ; The following instruction encodings execute in 32-bit compatibility
    ; mode. No REX prefix must occur until the IA-32 kernel takes control.
    mov ax,10h
    mov ds,ax
    mov es,ax
    mov ss,ax
    mov fs,ax
    mov gs,ax
    db 0fh,20h,0c0h            ; mov eax,cr0
    and eax,7fffffffh
    db 0fh,22h,0c0h            ; mov cr0,eax (disable paging / leave long mode)
    mov ecx,0c0000080h
    rdmsr
    and eax,0fffff6ffh         ; clear EFER.LME and NXE
    wrmsr
    xor eax,eax
    db 0fh,22h,0e0h            ; mov cr4,eax (legacy non-PAE paging backend)
    mov eax,055454649h
    db 0ffh,0e6h               ; jmp esi (no REX)
align 8
gdt dq 0,00cf9a000000ffffh,00cf92000000ffffh
transition_end LABEL BYTE
END
