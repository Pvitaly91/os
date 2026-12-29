; BIOS HDD (SeaBIOS), FAT32 superfloppy, 512-byte sectors and clusters.
; mkimages keeps the formatter's BPB, backup VBR and both FSInfo sectors.
; Physical layout: scratch 6000..621f, stack below 7c00, code 7c00..85ff,
; flat kernel 10000..47fff. DS=ES=SS=0 except while checking kernel data.
.386p
BOOT SEGMENT PARA PUBLIC USE16 'CODE'
base EQU 07c00h
bufaddr EQU 06000h
driveid EQU 06200h
firstdata EQU 06204h
maxclus EQU 06208h
curclus EQU 0620ch
dirlimit EQU 06210h
leftbytes EQU 06214h
flatbytes EQU 06218h
sum32 EQU 0621ch

start:
    db 0ebh,58h,90h
    db 87 dup(0)                     ; offsets 3..89 supplied by FatFs
    cli
    xor ax, ax
    mov ss, ax
    mov sp, base
    mov ds, ax
    mov es, ax
    cld
    mov byte ptr [driveid], dl
    sti
    mov dx, 03fbh
    mov al, 80h
    out dx, al
    mov dx, 03f8h
    mov al, 1
    out dx, al
    inc dx
    xor al, al
    out dx, al
    mov dx, 03fbh
    mov al, 3
    out dx, al
    mov dx, 03f9h
    xor al, al
    out dx, al
    mov si, base+(dap-start)
    mov dl, byte ptr [driveid]
    mov ah, 42h
    int 13h
    jc io_fail
    db 0eah
    dw 07e00h,0                      ; stage 2, BIOS sectors 8..11

io_fail:
    mov si, base+(io_msg-start)
panic:
    call print_both
    cli
stopped:
    hlt
    jmp stopped

; Short messages only. Do not stall the display if COM1 is absent.
print_both:
    cld
print_char:
    lodsb
    test al, al
    jz print_done
    push ax
    mov dx, 03fdh
    mov cx, 0ffffh
tx_wait:
    in al, dx
    test al, 20h
    jnz tx_ready
    loop tx_wait
    pop ax
    jmp show_char
tx_ready:
    pop ax
    mov dx, 03f8h
    out dx, al
show_char:
    push si
    mov ah, 0eh
    mov bx, 7
    int 10h
    pop si
    jmp print_char
print_done:
    ret
io_msg db 'HDD: BIOS read error',13,10,0
    align 4
dap:
    db 16,0
    dw 4,0,07e0h
    dq 8
    db (446-($-start)) dup(0)
    db 64 dup(0)                     ; no partition table
    dw 0aa55h

stage2:
    cmp word ptr [base+11], 512
    jne bad_fs
    cmp byte ptr [base+13], 1
    jne bad_fs
    cmp word ptr [base+14], 32
    jne bad_fs
    cmp byte ptr [base+16], 1
    jne bad_fs
    cmp dword ptr [base+28], 0
    jne bad_fs
    cmp dword ptr [base+32], 40000h  ; 128 MiB
    jne bad_fs
    mov eax, dword ptr [base+36]
    cmp eax, 2048
    jb bad_fs
    cmp eax, 4096
    ja bad_fs
    add eax, 32
    mov dword ptr [firstdata], eax
    mov edx, 40001h
    sub edx, eax
    mov dword ptr [maxclus], edx
    mov eax, dword ptr [base+44]
    mov si, base+(os_name-start)
    call find_sfn
    test byte ptr [di+11], 10h
    jz bad_fs
    mov si, base+(kernel_name-start)
    call find_sfn
    test byte ptr [di+11], 10h
    jnz bad_kernel
    mov ecx, dword ptr [di+28]
    test ecx, 1ffh
    jnz bad_kernel
    cmp ecx, 1000h
    jbe bad_kernel
    cmp ecx, 38000h
    ja bad_kernel
    mov dword ptr [leftbytes], ecx
    mov dword ptr [flatbytes], ecx
    mov dword ptr [sum32], 0
    mov bx, 1000h
load_cluster:
    call cluster_lba
    call read_lba
    mov es, bx
    xor di, di
    mov cx, 128
    mov edx, dword ptr [sum32]
sum_loop:
    add edx, dword ptr es:[di]
    add di, 4
    loop sum_loop
    mov dword ptr [sum32], edx
    push ds
    pop es
    add bx, 20h
    call next_cluster
    sub dword ptr [leftbytes], 512
    jnz load_cluster
    cmp eax, 0ffffff8h
    jb bad_kernel
    cmp dword ptr [sum32], 0
    jne bad_kernel
    mov ax, 1000h
    mov es, ax
    cmp dword ptr es:[0], 3233534fh ; 'OS32'
    jne bad_kernel
    mov eax, dword ptr [flatbytes]
    cmp dword ptr es:[4], eax
    jne bad_kernel
    mov edx, dword ptr es:[8]
    cmp edx, 11000h
    jb bad_kernel
    add eax, 10000h
    cmp edx, eax
    jae bad_kernel
    push ds
    pop es
    mov dword ptr [base+(jump_pm-start)], edx
    mov si, base+(found_msg-start)
    call print_both
    include e820.inc
    cli
    lgdt fword ptr [base+(gdtr-start)]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    db 66h,0ffh,02eh
    dw base+(jump_pm-start)          ; far indirect ptr16:32, flat CS
bad_fs:
    mov si, base+(fs_msg-start)
    jmp panic
bad_kernel:
    mov si, base+(invalid_msg-start)
    jmp panic
missing_file:
    mov si, base+(missing_msg-start)
    jmp panic

; EAX first cluster, DS:SI exact 11-byte 8.3 name. Return DI entry, EAX cluster.
; Follow directory chains too. Skip deleted, volume and LFN records, keep H/S.
find_sfn:
    mov word ptr [dirlimit], 128
scan_cluster:
    call cluster_lba
    mov bx, bufaddr / 16
    call read_lba
    mov di, bufaddr
scan_entry:
    cmp byte ptr [di], 0
    je missing_file
    cmp byte ptr [di], 0e5h
    je skip_entry
    test byte ptr [di+11], 8
    jnz skip_entry
    push si
    push di
    mov cx, 11
    cld
    repe cmpsb
    pop di
    pop si
    je match_entry
skip_entry:
    add di, 32
    cmp di, bufaddr+512
    jb scan_entry
    call next_cluster
    cmp eax, 0ffffff8h
    jae missing_file
    dec word ptr [dirlimit]
    jnz scan_cluster
    jmp bad_fs
match_entry:
    movzx eax, word ptr [di+20]
    shl eax, 16
    mov ax, word ptr [di+26]
    and eax, 0fffffffh
    ret

cluster_lba:
    cmp eax, 2
    jb bad_fs
    cmp eax, dword ptr [maxclus]
    ja bad_fs
    mov dword ptr [curclus], eax
    sub eax, 2
    add eax, dword ptr [firstdata]
    ret
next_cluster:
    push bx
    mov eax, dword ptr [curclus]
    shr eax, 7
    add eax, 32
    mov bx, bufaddr / 16
    call read_lba
    mov bx, word ptr [curclus]
    and bx, 127
    shl bx, 2
    mov eax, dword ptr [bx+bufaddr]
    and eax, 0fffffffh
    pop bx
    ret
; EAX = absolute LBA, BX = destination paragraph. Always one aligned sector.
read_lba:
    pushad
    push ds
    push es
    mov si, base+(dap-start)
    mov word ptr [si+2], 1
    mov word ptr [si+6], bx
    mov dword ptr [si+8], eax
    mov dl, byte ptr [driveid]
    mov ah, 42h
    int 13h
    pop es
    pop ds
    popad
    jc io_fail
    ret
os_name db 'OS         '
kernel_name db 'KERNEL  BIN'
missing_msg db 'HDD: missing C:\OS\KERNEL.BIN',13,10,0
invalid_msg db 'HDD: invalid C:\OS\KERNEL.BIN',13,10,0
fs_msg db 'HDD: invalid FAT32 chain or BPB',13,10,0
found_msg db 'HDD FAT32 C:\OS\KERNEL.BIN loaded',13,10,0
    align 4
jump_pm:
    dd 0
    dw 8
gdt:
    dq 0
    dq 00cf9a000000ffffh
    dq 00cf92000000ffffh
gdtr:
    dw 23
    dd base+(gdt-start)
    db (2560-($-start)) dup(0)
BOOT ENDS
END
