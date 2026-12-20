/* Minimal freestanding x86_64 PE32+ EFI CRT0, self-relocator, and kernel handoff. */

.section .reloc, "a"
    .long 0, 8

.section .text.entry, "ax"
.globl _efi_start
_efi_start:
    /* MS x64 ABI: %rcx = ImageHandle, %rdx = SystemTable; RSP%16 == 8 on entry */
    pushq %rcx
    pushq %rdx
    subq $40, %rsp                      /* RSP%16 == 0, 32-byte shadow space included */

    /* Apply R_X86_64_RELATIVE (8) relocations using RIP-relative base computation */
    leaq _image_base(%rip), %r8
    leaq __rela_start(%rip), %r9
    leaq __rela_end(%rip), %r10
.Lrel_loop:
    cmpq %r10, %r9
    jae .Lrel_done
    movq 0(%r9), %rax                   /* r_offset */
    movl 8(%r9), %r11d                  /* r_info low 32 = type */
    movq 16(%r9), %rcx                  /* r_addend */
    cmpl $8, %r11d                      /* R_X86_64_RELATIVE */
    jne .Lrel_next
    addq %r8, %rcx
    movq %rcx, (%r8,%rax)
.Lrel_next:
    addq $24, %r9
    jmp .Lrel_loop
.Lrel_done:

    /* Zero BSS after applying relocations */
    leaq __bss_start(%rip), %r9
    leaq __bss_end(%rip), %r10
    xorq %rax, %rax
.Lbss_loop:
    cmpq %r10, %r9
    jae .Lbss_done
    movq %rax, (%r9)
    addq $8, %r9
    jmp .Lbss_loop
.Lbss_done:

    movq 48(%rsp), %rcx
    movq 40(%rsp), %rdx
    call efi_main

    addq $40, %rsp
    popq %rdx
    popq %rcx
    ret

/* void __attribute__((ms_abi)) x64_efi_handoff(const X64HandoffInfo *info)
 * info (%rcx):
 *   +0:  entry64
 *   +8:  mb_magic
 *   +16: mb_info_pa
 *   +24: seg_count
 *   +32: segs[8] (each 32B: +0 dst, +8 src, +16 file_sz, +24 mem_sz)
 */
.section .text
.globl x64_efi_handoff
x64_efi_handoff:
    cli
    cld
    movq %rcx, %rbx
    movq 24(%rbx), %r12                 /* seg_count */
    leaq 32(%rbx), %r13                 /* cur seg ptr */
    xorq %r14, %r14                     /* seg index */
.Lseg_loop:
    cmpq %r12, %r14
    jae .Lsegs_done
    movq 0(%r13), %rdi                  /* dst */
    movq 8(%r13), %rsi                  /* src */
    movq 16(%r13), %rcx                 /* file_sz */
    rep movsb
    movq 24(%r13), %rcx                 /* mem_sz */
    subq 16(%r13), %rcx                 /* zero_sz = mem_sz - file_sz */
    jbe .Lseg_next
    xorl %eax, %eax
    rep stosb
.Lseg_next:
    addq $32, %r13
    incq %r14
    jmp .Lseg_loop
.Lsegs_done:
    movq 0(%rbx), %rax                  /* entry64 */
    movq 8(%rbx), %rdi                  /* mb_magic */
    movq 16(%rbx), %rsi                 /* mb_info_pa */
    jmpq *%rax

.section .note.GNU-stack, "", @progbits
