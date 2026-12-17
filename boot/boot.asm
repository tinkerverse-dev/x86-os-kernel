[org 0x7C00]
[bits 16]

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    mov [boot_drive], dl

    mov si, 3
.load_retry:
    xor ax, ax
    mov dl, [boot_drive]
    int 0x13
    jc .try_again

    mov ax, 0x0220          ; AH=02 read sectors, AL=32 sectors (16 KiB)
    mov cx, 0x0002          ; Cylinder 0, Sector 2
    xor dh, dh              ; Head 0
    mov dl, [boot_drive]
    mov bx, 0x8000          ; ES:BX = 0x0000:0x8000
    int 0x13
    jnc .disk_ok

.try_again:
    dec si
    jnz .load_retry
    jmp .halt

.disk_ok:
    ; Probe BIOS E820 physical memory map into 0x0500 (count) + 0x0504 (entries)
    xor ebx, ebx
    xor bp, bp
    mov di, 0x0504
.e820_loop:
    mov dword [es:di + 20], 1
    mov eax, 0x0000E820
    mov edx, 0x534D4150     ; 'SMAP'
    mov ecx, 24
    int 0x15
    jc .e820_done
    cmp eax, 0x534D4150
    jne .e820_done
    jcxz .e820_skip
    cmp cl, 20
    jbe .e820_check_len
    test byte [es:di + 20], 1
    jz .e820_skip
.e820_check_len:
    mov eax, [es:di + 8]
    or eax, [es:di + 12]
    jz .e820_skip
    inc bp
    add di, 24
    cmp bp, 32
    jae .e820_done
.e820_skip:
    test ebx, ebx
    jnz .e820_loop
.e820_done:
    movzx eax, bp
    mov [0x0500], eax

    ; Fast A20 gate
    in al, 0x92
    or al, 0x02
    out 0x92, al

    lgdt [gdt_descriptor]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:pm_entry

.halt:
    hlt
    jmp .halt

align 8
gdt_start:
    dq 0x0000000000000000   ; Null descriptor
    dq 0x00CF9A000000FFFF   ; 0x08: 32-bit code (base=0, limit=4GB, RX)
    dq 0x00CF92000000FFFF   ; 0x10: 32-bit data (base=0, limit=4GB, RW)
gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

boot_drive: db 0

[bits 32]
pm_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x90000
    jmp 0x08:0x8000

times 510 - ($ - $$) db 0
dw 0xAA55
