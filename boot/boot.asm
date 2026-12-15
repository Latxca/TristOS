// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

bits 16
org 0x7c00

STAGE2_SEGMENT equ 0x0800
STAGE2_SECTORS equ 16

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7000
    sti

    mov [boot_drive], dl
    mov ah, 0x02
    int 0x16
    mov byte [0x7bff], 0
    test al, 0x03
    jz .normal_boot
    mov byte [0x7bff], 1

.normal_boot:
    mov si, loading_message
    call print

    mov si, stage2_packet
    mov dl, [boot_drive]
    mov ah, 0x42
    int 0x13
    jc disk_error

    jmp STAGE2_SEGMENT:0x0000

disk_error:
    mov si, error_message
    call print
    cli
.hang:
    hlt
    jmp .hang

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

loading_message db 'TristOS bootloader: loading recovery manager...', 13, 10, 0
error_message db 'Disk read failed.', 13, 10, 0
boot_drive db 0

align 8
stage2_packet:
    db 0x10, 0
    dw STAGE2_SECTORS
    dw 0x0000
    dw STAGE2_SEGMENT
    dq 1

times 446-($-$$) db 0
mbr_partition_table:
    times 64 db 0
dw 0xaa55
