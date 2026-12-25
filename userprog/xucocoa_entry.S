.intel_syntax noprefix

.section .text
.global xucocoa_rt_entry_unused
xucocoa_rt_entry_unused:
    ret

/* int64_t xucocoa_syscall6(nr, a0, a1, a2, a3, a4, a5) */
.global xucocoa_syscall6
xucocoa_syscall6:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    mov r10, r8
    mov r8, r9
    mov r9, [rsp + 8]
    clc
    syscall
    jnc 1f
    neg rax
1:
    ret

/* ObjcCallFrame layout (128 bytes):
 *   +0x00: rdi, +0x08: rsi, +0x10: rdx, +0x18: rcx, +0x20: r8, +0x28: r9
 *   +0x30..+0x68: xmm0..xmm7 (double)
 *   +0x70: caller_stack (old_rsp + 8)
 *   +0x78: ret_f0 (double)
 */
.global xucocoa_objc_msgSend_asm
xucocoa_objc_msgSend_asm:
    test rdi, rdi
    jz 2f
    lea rax, [rsp + 8]
    sub rsp, 136
    mov [rsp + 0x00], rdi
    mov [rsp + 0x08], rsi
    mov [rsp + 0x10], rdx
    mov [rsp + 0x18], rcx
    mov [rsp + 0x20], r8
    mov [rsp + 0x28], r9
    movsd [rsp + 0x30], xmm0
    movsd [rsp + 0x38], xmm1
    movsd [rsp + 0x40], xmm2
    movsd [rsp + 0x48], xmm3
    movsd [rsp + 0x50], xmm4
    movsd [rsp + 0x58], xmm5
    movsd [rsp + 0x60], xmm6
    movsd [rsp + 0x68], xmm7
    mov [rsp + 0x70], rax
    xor eax, eax
    mov [rsp + 0x78], rax
    mov rdi, rsp
    call xucocoa_objc_dispatch
    movsd xmm0, [rsp + 0x78]
    add rsp, 136
    ret
2:
    xor eax, eax
    pxor xmm0, xmm0
    ret

.global xucocoa_objc_msgSend_stret_asm
xucocoa_objc_msgSend_stret_asm:
    jmp xucocoa_objc_dispatch_stret

.global xucocoa_objc_msgSendSuper2_asm
xucocoa_objc_msgSendSuper2_asm:
    lea rax, [rsp + 8]
    sub rsp, 136
    mov [rsp + 0x00], rdi
    mov [rsp + 0x08], rsi
    mov [rsp + 0x10], rdx
    mov [rsp + 0x18], rcx
    mov [rsp + 0x20], r8
    mov [rsp + 0x28], r9
    movsd [rsp + 0x30], xmm0
    movsd [rsp + 0x38], xmm1
    movsd [rsp + 0x40], xmm2
    movsd [rsp + 0x48], xmm3
    movsd [rsp + 0x50], xmm4
    movsd [rsp + 0x58], xmm5
    movsd [rsp + 0x60], xmm6
    movsd [rsp + 0x68], xmm7
    mov [rsp + 0x70], rax
    xor eax, eax
    mov [rsp + 0x78], rax
    mov rdi, rsp
    call xucocoa_objc_dispatch_super2
    movsd xmm0, [rsp + 0x78]
    add rsp, 136
    ret

/* int xucocoa_setjmp(void *buf [rdi]) -- SysV x86_64 */
.global xucocoa_setjmp
xucocoa_setjmp:
    mov [rdi + 0x00], rbx
    mov [rdi + 0x08], rbp
    mov [rdi + 0x10], r12
    mov [rdi + 0x18], r13
    mov [rdi + 0x20], r14
    mov [rdi + 0x28], r15
    lea rax, [rsp + 8]
    mov [rdi + 0x30], rax
    mov rax, [rsp]
    mov [rdi + 0x38], rax
    xor eax, eax
    ret

/* void xucocoa_longjmp(void *buf [rdi], int val [esi]) -- SysV x86_64 */
.global xucocoa_longjmp
xucocoa_longjmp:
    mov rbx, [rdi + 0x00]
    mov rbp, [rdi + 0x08]
    mov r12, [rdi + 0x10]
    mov r13, [rdi + 0x18]
    mov r14, [rdi + 0x20]
    mov r15, [rdi + 0x28]
    mov eax, esi
    test eax, eax
    jnz 1f
    mov eax, 1
1:
    mov rsp, [rdi + 0x30]
    jmp qword ptr [rdi + 0x38]

/* void xucocoa_chkstk_darwin(void) */
.global xucocoa_chkstk_darwin
xucocoa_chkstk_darwin:
    ret

/* void xucocoa_thread_tramp(void *t [rdi]) */
.global xucocoa_thread_tramp
xucocoa_thread_tramp:
    and rsp, -16
    call xucocoa_thread_entry
1:
    hlt
    jmp 1b
