// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

bits 64
default rel

section .text

extern trist_interrupt_dispatch
global isr_stub_table
global isr_syscall_stub
global trist_exec_user_trampoline
global trist_return_to_kernel_caller

%macro ISR_NOERR 1
global isr_stub_%1
isr_stub_%1:
    push qword 0
    push qword %1
    jmp isr_common
%endmacro

%macro ISR_ERR 1
global isr_stub_%1
isr_stub_%1:
    push qword %1
    jmp isr_common
%endmacro

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

; Hardware IRQs 32..47
%assign i 32
%rep 16
ISR_NOERR i
%assign i i+1
%endrep

; Syscall vector 0x80 (128)
isr_syscall_stub:
    push qword 0
    push qword 0x80
    jmp isr_common

isr_common:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    mov rdi, rsp
    call trist_interrupt_dispatch

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax

    add rsp, 16 ; pop vector and error_code
    iretq

; int32_t trist_exec_user_trampoline(uint64_t entry_rip, uint64_t user_rsp,
;                                    uint64_t user_cs, uint64_t user_ss,
;                                    uint64_t rflags, uint64_t* saved_kernel_rsp)
;   rdi = entry_rip
;   rsi = user_rsp
;   rdx = user_cs
;   rcx = user_ss
;   r8  = rflags
;   r9  = saved_kernel_rsp
trist_exec_user_trampoline:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov [r9], rsp

    cli
    mov ax, cx
    mov ds, ax
    mov es, ax
    xor ax, ax
    mov fs, ax
    mov gs, ax

    push rcx
    push rsi
    push r8
    push rdx
    push rdi

    xor rax, rax
    xor rbx, rbx
    xor rcx, rcx
    xor rdx, rdx
    xor rsi, rsi
    xor rdi, rdi
    xor rbp, rbp
    xor r8,  r8
    xor r9,  r9
    xor r10, r10
    xor r11, r11
    xor r12, r12
    xor r13, r13
    xor r14, r14
    xor r15, r15
    iretq

; [[noreturn]] void trist_return_to_kernel_caller(uint64_t saved_kernel_rsp, int32_t exit_code)
trist_return_to_kernel_caller:
    mov rsp, rdi
    mov eax, esi
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

section .rodata
isr_stub_table:
%assign j 0
%rep 48
    dq isr_stub_%+j
%assign j j+1
%endrep
