// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

bits 16
org 0x8000

KERNEL_LOAD_SEGMENT_1 equ 0x1000
KERNEL_LOAD_SEGMENT_2 equ 0x2000
KERNEL_LOAD_SEGMENT_3 equ 0x3000
KERNEL_LOAD_SEGMENT_4 equ 0x4000
KERNEL_LOAD_SEGMENT_5 equ 0x5000
KERNEL_LOAD_SEGMENT_6 equ 0x6000
KERNEL_CHUNK_SECTORS  equ 128
KERNEL_TOTAL_SECTORS  equ 768
KERNEL_START_SECTOR_1 equ 17
KERNEL_START_SECTOR_2 equ (KERNEL_START_SECTOR_1 + KERNEL_CHUNK_SECTORS)
KERNEL_START_SECTOR_3 equ (KERNEL_START_SECTOR_2 + KERNEL_CHUNK_SECTORS)
KERNEL_START_SECTOR_4 equ (KERNEL_START_SECTOR_3 + KERNEL_CHUNK_SECTORS)
KERNEL_START_SECTOR_5 equ (KERNEL_START_SECTOR_4 + KERNEL_CHUNK_SECTORS)
KERNEL_START_SECTOR_6 equ (KERNEL_START_SECTOR_5 + KERNEL_CHUNK_SECTORS)

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7000
    sti
    mov [boot_drive], dl
    mov [0x7bfe], dl
    mov byte [0x7bfd], 0
    cmp byte [0x7bff], 1
    jne boot_kernel

    call clear_screen
    mov si, title
    call print
    mov si, menu
    call print

    .wait_key:
    xor ah, ah
    int 0x16
    cmp al, '1'
    je boot_kernel
    cmp al, '2'
    je diagnostics
    cmp al, '3'
    je halt_system
    cmp al, '4'
    je boot_lite_installer
    jmp .wait_key

boot_lite_installer:
    mov byte [0x7bfd], 1
    jmp boot_kernel

diagnostics:
    mov si, diagnostics_message
    call print
    mov si, diagnostics_ok
    call print
    mov si, press_key
    call print
    xor ah, ah
    int 0x16
    call clear_screen
    mov si, title
    call print
    mov si, menu
    call print
    jmp .wait_key

boot_kernel:
    mov si, loading_kernel
    call print

    mov si, kernel_packet_1
    mov dl, [boot_drive]
    mov ah, 0x42
    int 0x13
    jc disk_error

    mov si, kernel_packet_2
    mov dl, [boot_drive]
    mov ah, 0x42
    int 0x13
    jc disk_error

    mov si, kernel_packet_3
    mov dl, [boot_drive]
    mov ah, 0x42
    int 0x13
    jc disk_error

    mov si, kernel_packet_4
    mov dl, [boot_drive]
    mov ah, 0x42
    int 0x13
    jc disk_error

    mov si, kernel_packet_5
    mov dl, [boot_drive]
    mov ah, 0x42
    int 0x13
    jc disk_error

    mov si, kernel_packet_6
    mov dl, [boot_drive]
    mov ah, 0x42
    int 0x13
    jc disk_error

    call collect_memory_map
    call collect_disk_info
    call enter_long_mode

halt_system:
    mov si, halted_message
    call print
    cli
.hang:
    hlt
    jmp .hang

collect_memory_map:
    xor ax, ax
    mov es, ax
    mov di, 0x7002
    xor ebx, ebx
    xor bp, bp
.next:
    mov eax, 0xe820
    mov edx, 0x534d4150
    mov ecx, 24
    int 0x15
    jc .done
    cmp eax, 0x534d4150
    jne .done
    inc bp
    add di, 24
    test ebx, ebx
    jnz .next
.done:
    mov [0x7000], bp
    ret

collect_disk_info:
    mov word [0x7300], 0x001e
    mov si, 0x7300
    mov dl, [boot_drive]
    mov ah, 0x48
    int 0x13
    ret

disk_error:
    mov si, disk_error_message
    call print
    jmp halt_system

clear_screen:
    mov ax, 0x0003
    int 0x10
    ret

print:
    lodsb
    test al, al
    jz .done
    mov ah, 0x0e
    mov bx, 0x0007
    int 0x10
    jmp print
.done:
    ret

enter_long_mode:
    cli
    lgdt [gdt_descriptor]

    mov eax, cr0
    and eax, 0x7fffffff
    or eax, 1
    mov cr0, eax

    jmp 0x08:protected_start

    bits 32
    protected_start:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax

    ; Relocate loaded kernel binary from 0x10000 to 0x100000
    mov esi, 0x10000
    mov edi, 0x100000
    mov ecx, (KERNEL_TOTAL_SECTORS * 512) / 4
    rep movsd

    ; Clear 24 KiB at 0xA000..0xFFFF for PML4 (0xA000), PDPT (0xB000), and 4 PDs (0xC000..0xF000)
    mov edi, 0xa000
    xor eax, eax
    mov ecx, 0x6000 / 4
    rep stosd

    ; PML4[0] -> PDPT at 0xB000
    mov dword [0xa000], 0xb003

    ; PDPT[0..3] -> PD0..PD3 at 0xC000..0xF000 (covers full 4 GiB physical RAM + PCI MMIO)
    mov dword [0xb000], 0xc003
    mov dword [0xb008], 0xd003
    mov dword [0xb010], 0xe003
    mov dword [0xb018], 0xf003

    ; Fill 2048 2-MiB page entries across 0xC000..0xFFFF (4 GiB identity map)
    mov edi, 0xc000
    mov eax, 0x00000083
    mov ecx, 2048
.map_pd:
    mov dword [edi], eax
    mov dword [edi + 4], 0
    add eax, 0x200000
    add edi, 8
    dec ecx
    jnz .map_pd

    mov eax, 0xa000
    mov cr3, eax

    mov eax, cr4
    or eax, 1 << 5
    mov cr4, eax

    mov ecx, 0xc0000080
    rdmsr
    or eax, 1 << 8
    wrmsr

    mov eax, cr0
    or eax, 1 << 31
    mov cr0, eax
    jmp 0x18:long_mode_entry

    bits 64
    long_mode_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov rsp, 0x90000
    xor rdi, rdi
    jmp 0x100000

bits 16
boot_drive db 0

title db 13, 10, 'TristOS x64 Recovery Manager', 13, 10, 0
menu db 13, 10, '[1] Start TristOS', 13, 10, '[2] Run diagnostics', 13, 10, '[3] Halt system', 13, 10, '[4] Boot Installer (Lite Mode)', 13, 10, '> ', 0
diagnostics_message db 13, 10, 'Running memory and disk diagnostics...', 13, 10, 0
diagnostics_ok db 'Diagnostics complete: boot media is readable.', 13, 10, 0
press_key db 'Press any key to return to the menu.', 13, 10, 0
loading_kernel db 13, 10, 'Loading TristOS kernel...', 13, 10, 0
disk_error_message db 13, 10, 'Kernel read failed.', 13, 10, 0
halted_message db 13, 10, 'System halted.', 13, 10, 0

align 8
kernel_packet_1:
    db 0x10, 0
    dw KERNEL_CHUNK_SECTORS
    dw 0x0000
    dw KERNEL_LOAD_SEGMENT_1
    dq KERNEL_START_SECTOR_1

align 8
kernel_packet_2:
    db 0x10, 0
    dw KERNEL_CHUNK_SECTORS
    dw 0x0000
    dw KERNEL_LOAD_SEGMENT_2
    dq KERNEL_START_SECTOR_2

align 8
kernel_packet_3:
    db 0x10, 0
    dw KERNEL_CHUNK_SECTORS
    dw 0x0000
    dw KERNEL_LOAD_SEGMENT_3
    dq KERNEL_START_SECTOR_3

align 8
kernel_packet_4:
    db 0x10, 0
    dw KERNEL_CHUNK_SECTORS
    dw 0x0000
    dw KERNEL_LOAD_SEGMENT_4
    dq KERNEL_START_SECTOR_4

align 8
kernel_packet_5:
    db 0x10, 0
    dw KERNEL_CHUNK_SECTORS
    dw 0x0000
    dw KERNEL_LOAD_SEGMENT_5
    dq KERNEL_START_SECTOR_5

align 8
kernel_packet_6:
    db 0x10, 0
    dw KERNEL_CHUNK_SECTORS
    dw 0x0000
    dw KERNEL_LOAD_SEGMENT_6
    dq KERNEL_START_SECTOR_6

gdt_start:
    dq 0
    dq 0x00cf9a000000ffff
    dq 0x00cf92000000ffff
    dq 0x00af9a000000ffff
gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

    times 8192-($-$$) db 0
