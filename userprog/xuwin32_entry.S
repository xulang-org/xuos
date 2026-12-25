.intel_syntax noprefix

.section .text
.global xucocoa_rt_entry_unused
xucocoa_rt_entry_unused:
    ret

/* int64_t xuwin_syscall6(nr, a0, a1, a2, a3, a4, a5) -- Linux x86_64 ABI */
.global xuwin_syscall6
xuwin_syscall6:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    mov r10, r8
    mov r8, r9
    mov r9, [rsp + 8]
    syscall
    ret

/* int xuwin_setjmp(void *buf [rcx], void *frame [rdx]) -- Win64 ms_abi */
.global xuwin_setjmp
xuwin_setjmp:
    mov [rcx + 0x00], rdx
    mov [rcx + 0x08], rbx
    lea rax, [rsp + 8]
    mov [rcx + 0x10], rax
    mov [rcx + 0x18], rbp
    mov [rcx + 0x20], rsi
    mov [rcx + 0x28], rdi
    mov [rcx + 0x30], r12
    mov [rcx + 0x38], r13
    mov [rcx + 0x40], r14
    mov [rcx + 0x48], r15
    mov rax, [rsp]
    mov [rcx + 0x50], rax
    movups [rcx + 0x60], xmm6
    movups [rcx + 0x70], xmm7
    movups [rcx + 0x80], xmm8
    movups [rcx + 0x90], xmm9
    movups [rcx + 0xA0], xmm10
    movups [rcx + 0xB0], xmm11
    movups [rcx + 0xC0], xmm12
    movups [rcx + 0xD0], xmm13
    movups [rcx + 0xE0], xmm14
    movups [rcx + 0xF0], xmm15
    xor eax, eax
    ret

/* void xuwin_longjmp(void *buf [rcx], int val [edx]) -- Win64 ms_abi */
.global xuwin_longjmp
xuwin_longjmp:
    mov rbx, [rcx + 0x08]
    mov rbp, [rcx + 0x18]
    mov rsi, [rcx + 0x20]
    mov rdi, [rcx + 0x28]
    mov r12, [rcx + 0x30]
    mov r13, [rcx + 0x38]
    mov r14, [rcx + 0x40]
    mov r15, [rcx + 0x48]
    movups xmm6, [rcx + 0x60]
    movups xmm7, [rcx + 0x70]
    movups xmm8, [rcx + 0x80]
    movups xmm9, [rcx + 0x90]
    movups xmm10, [rcx + 0xA0]
    movups xmm11, [rcx + 0xB0]
    movups xmm12, [rcx + 0xC0]
    movups xmm13, [rcx + 0xD0]
    movups xmm14, [rcx + 0xE0]
    movups xmm15, [rcx + 0xF0]
    mov eax, edx
    test eax, eax
    jnz 1f
    mov eax, 1
1:
    mov rsp, [rcx + 0x10]
    jmp qword ptr [rcx + 0x50]

/* void xuwin_thread_tramp(void *slot [rdi]) */
.global xuwin_thread_tramp
xuwin_thread_tramp:
    and rsp, -16
    call xuwin_thread_entry
2:
    hlt
    jmp 2b
