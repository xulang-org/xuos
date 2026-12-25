/* Multiboot1 + 64-bit Long Mode + 48-vector ISR trampoline for Xu OS. */

.set MB_MAGIC,    0x1BADB002
.set MB_FLAGS,    0x00000007
.set MB_CHECKSUM, -(MB_MAGIC + MB_FLAGS)

.section .multiboot, "a"
.align 4
multiboot_header:
    .long MB_MAGIC
    .long MB_FLAGS
    .long MB_CHECKSUM
    .long 0                        /* header_addr (unused for ELF) */
    .long 0                        /* load_addr */
    .long 0                        /* load_end_addr */
    .long 0                        /* bss_end_addr */
    .long 0                        /* entry_addr */
    .long 0                        /* mode_type: 0 = linear graphics */
    .long 1280                     /* width */
    .long 800                      /* height */
    .long 32                       /* depth */

.align 8
.globl xuos_efi64_hdr
xuos_efi64_hdr:
    .ascii "XU64EFI\0"
    .quad _boot64_efi

.section .text.boot, "ax"
.code32
.globl _boot32
_boot32:
    cli

    /* Save Multiboot1 magic (EAX) and info pointer (EBX) before clearing tables. */
    mov %eax, saved_mb_magic
    mov %ebx, saved_mb_info

    /* Zero boot PML4, PDPT, and 4 PDs (6 * 4096 bytes = 6144 dwords). */
    mov $boot_pml4, %edi
    xor %eax, %eax
    mov $6144, %ecx
    rep stosl

    /* PML4[0] -> boot_pdpt | Present | Writable */
    mov $boot_pdpt, %eax
    or  $0x03, %eax
    mov %eax, boot_pml4

    /* PDPT[0..3] -> boot_pd0..3 | Present | Writable */
    mov $boot_pd0, %eax
    or  $0x03, %eax
    mov %eax, boot_pdpt
    mov $boot_pd1, %eax
    or  $0x03, %eax
    mov %eax, boot_pdpt+8
    mov $boot_pd2, %eax
    or  $0x03, %eax
    mov %eax, boot_pdpt+16
    mov $boot_pd3, %eax
    or  $0x03, %eax
    mov %eax, boot_pdpt+24

    /* Identity-map first 4 GiB using 2048 x 2 MiB huge pages (Present | Writable | Huge). */
    mov $0, %ecx
    mov $0x83, %eax
.Lmap_pd:
    mov %eax, boot_pd0(,%ecx,8)
    movl $0, boot_pd0+4(,%ecx,8)
    add $0x200000, %eax
    inc %ecx
    cmp $2048, %ecx
    jl .Lmap_pd

    /* Load CR3 with boot PML4. */
    mov $boot_pml4, %eax
    mov %eax, %cr3

    /* Enable PAE (CR4.PAE = 1 << 5). */
    mov %cr4, %eax
    or  $(1 << 5), %eax
    mov %eax, %cr4

    /* Enable Long Mode in IA32_EFER (MSR 0xC0000080, bit 8 = LME). */
    mov $0xC0000080, %ecx
    rdmsr
    or  $(1 << 8), %eax
    wrmsr

    /* Enable Paging + Protection (CR0.PG | CR0.PE). */
    mov %cr0, %eax
    or  $0x80000001, %eax
    mov %eax, %cr0

    /* Load 64-bit GDT and far jump to 64-bit code segment (0x08). */
    lgdt gdt64_ptr
    ljmp $0x08, $_boot64

.code64
.globl _boot64_efi
_boot64_efi:
    cli
    cld
    movl %edi, saved_mb_magic(%rip)
    movl %esi, saved_mb_info(%rip)

    leaq boot_pml4(%rip), %rdi
    xorl %eax, %eax
    movl $6144, %ecx
    rep stosl

    leaq boot_pdpt(%rip), %rax
    orq  $0x03, %rax
    movq %rax, boot_pml4(%rip)

    leaq boot_pd0(%rip), %rax
    orq  $0x03, %rax
    movq %rax, boot_pdpt(%rip)
    leaq boot_pd1(%rip), %rax
    orq  $0x03, %rax
    movq %rax, boot_pdpt+8(%rip)
    leaq boot_pd2(%rip), %rax
    orq  $0x03, %rax
    movq %rax, boot_pdpt+16(%rip)
    leaq boot_pd3(%rip), %rax
    orq  $0x03, %rax
    movq %rax, boot_pdpt+24(%rip)

    xorl %ecx, %ecx
    movl $0x83, %eax
    leaq boot_pd0(%rip), %rdi
.Lmap_pd_efi:
    movq %rax, (%rdi,%rcx,8)
    addq $0x200000, %rax
    incl %ecx
    cmpl $2048, %ecx
    jl .Lmap_pd_efi

    leaq boot_pml4(%rip), %rax
    movq %rax, %cr3

    lgdt gdt64_ptr(%rip)
    leaq _boot_stack_top(%rip), %rsp
    pushq $0x08
    leaq _boot64(%rip), %rax
    pushq %rax
    lretq

_boot64:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss

    lea _boot_stack_top(%rip), %rsp

    /* Enable SSE/SSE2 (required by Xu switch_context xmm8..xmm15 movsd). */
    mov %cr0, %rax
    and $~(1 << 2), %rax           /* clear CR0.EM */
    or  $(1 << 1), %rax            /* set CR0.MP */
    mov %rax, %cr0

    mov %cr4, %rax
    or  $((1 << 9) | (1 << 10)), %rax /* CR4.OSFXSR | CR4.OSXMMEXCPT */
    mov %rax, %cr4

    /* Probe CPUID.1:ECX.XSAVE (bit 26) & AVX (bit 28); enable CR4.OSXSAVE + XCR0[x87|SSE|AVX]. */
    movl $1, %eax
    xorl %ecx, %ecx
    cpuid
    andl $0x14000000, %ecx
    cmpl $0x14000000, %ecx
    jne .Lno_xsave_bsp
    movq %cr4, %rax
    orq  $(1 << 18), %rax          /* CR4.OSXSAVE */
    movq %rax, %cr4
    xorl %ecx, %ecx
    xgetbv
    orl  $0x7, %eax                /* XCR0: x87 (0) | SSE (1) | AVX YMM_Hi128 (2) */
    xsetbv
.Lno_xsave_bsp:

    /* Extract mem_upper_kb from Multiboot1 info if valid. */
    mov $130048, %rcx              /* fallback: 127 MiB upper (128 MiB total) */
    movq $0, os_boot_auto_ui(%rip)
    movq $0, os_boot_auto_installer(%rip)
    movq $0, os_boot_no_pid1(%rip)
    movq $0, os_boot_root_gpt(%rip)
    movq $0, os_boot_mmap_addr(%rip)
    movq $0, os_boot_mmap_len(%rip)
    movq $0, os_boot_mod_start(%rip)
    movq $0, os_boot_mod_end(%rip)
    movq $0, os_boot_fb_addr(%rip)
    movq $0, os_boot_fb_pitch(%rip)
    movq $0, os_boot_fb_width(%rip)
    movq $0, os_boot_fb_height(%rip)
    movq $0, os_boot_fb_bpp(%rip)
    movq $0, os_boot_fb_type(%rip)
    movq $0, os_boot_acpi_rsdp(%rip)
    mov saved_mb_magic(%rip), %eax
    cmp $0x2BADB002, %eax
    jne .Lmb_done
    mov saved_mb_info(%rip), %edi
    test %rdi, %rdi
    jz .Lmb_done
    mov (%rdi), %edx               /* mb_info->flags */
    test $1, %edx
    jz .Lmb_chk_ui
    mov 8(%rdi), %ecx              /* mb_info->mem_upper (in KiB) */
.Lmb_chk_ui:
    test $4, %edx
    jz .Lmb_chk_mmap
    mov 16(%rdi), %esi
    test %rsi, %rsi
    jz .Lmb_chk_mmap
    mov $0x20, %al                 /* previous char (' ' = token start boundary) */
.Lcmd_scan:
    mov (%rsi), %ah
    test %ah, %ah
    jz .Lmb_chk_root_gpt
    cmp $0x20, %al
    jne .Lcmd_next
    cmp $0x75, %ah                 /* 'u' */
    jne .Lcmd_next
    cmpb $0x69, 1(%rsi)            /* 'i' */
    jne .Lcmd_next
    movb 2(%rsi), %dl
    test %dl, %dl
    jz .Lcmd_found_ui
    cmp $0x20, %dl
    jne .Lcmd_next
.Lcmd_found_ui:
    movq $1, os_boot_auto_ui(%rip)
    jmp .Lmb_chk_root_gpt
.Lcmd_next:
    mov %ah, %al
    inc %rsi
    jmp .Lcmd_scan
.Lmb_chk_root_gpt:
    mov 16(%rdi), %esi
    test %rsi, %rsi
    jz .Lmb_chk_mmap
    mov $0x20, %al
.Lgpt_scan:
    mov (%rsi), %ah
    test %ah, %ah
    jz .Lmb_chk_installer
    cmp $0x20, %al
    jne .Lgpt_next
    cmpb $0x72, (%rsi)             /* 'r' */
    jne .Lgpt_next
    cmpb $0x6F, 1(%rsi)            /* 'o' */
    jne .Lgpt_next
    cmpb $0x6F, 2(%rsi)            /* 'o' */
    jne .Lgpt_next
    cmpb $0x74, 3(%rsi)            /* 't' */
    jne .Lgpt_next
    cmpb $0x3D, 4(%rsi)            /* '=' */
    jne .Lgpt_next
    cmpb $0x67, 5(%rsi)            /* 'g' */
    jne .Lgpt_next
    cmpb $0x70, 6(%rsi)            /* 'p' */
    jne .Lgpt_next
    cmpb $0x74, 7(%rsi)            /* 't' */
    jne .Lgpt_next
    movb 8(%rsi), %dl
    test %dl, %dl
    jz .Lgpt_found
    cmp $0x20, %dl
    jne .Lgpt_next
.Lgpt_found:
    movq $1, os_boot_root_gpt(%rip)
    jmp .Lmb_chk_installer
.Lgpt_next:
    mov %ah, %al
    inc %rsi
    jmp .Lgpt_scan
.Lmb_chk_installer:
    mov 16(%rdi), %esi
    test %rsi, %rsi
    jz .Lmb_chk_mmap
    mov $0x20, %al
.Linst_scan:
    mov (%rsi), %ah
    test %ah, %ah
    jz .Lmb_chk_mmap
    cmp $0x20, %al
    jne .Linst_next
    cmpb $0x69, (%rsi)             /* 'i' */
    jne .Linst_next
    cmpb $0x6E, 1(%rsi)            /* 'n' */
    jne .Linst_next
    cmpb $0x73, 2(%rsi)            /* 's' */
    jne .Linst_next
    cmpb $0x74, 3(%rsi)            /* 't' */
    jne .Linst_next
    cmpb $0x61, 4(%rsi)            /* 'a' */
    jne .Linst_next
    cmpb $0x6C, 5(%rsi)            /* 'l' */
    jne .Linst_next
    cmpb $0x6C, 6(%rsi)            /* 'l' */
    jne .Linst_next
    cmpb $0x65, 7(%rsi)            /* 'e' */
    jne .Linst_next
    cmpb $0x72, 8(%rsi)            /* 'r' */
    jne .Linst_next
    movb 9(%rsi), %dl
    test %dl, %dl
    jz .Linst_found
    cmp $0x20, %dl
    jne .Linst_next
.Linst_found:
    movq $1, os_boot_auto_installer(%rip)
    jmp .Lmb_chk_nopid1
.Linst_next:
    mov %ah, %al
    inc %rsi
    jmp .Linst_scan
.Lmb_chk_nopid1:
    mov 16(%rdi), %esi
    test %rsi, %rsi
    jz .Lmb_chk_mmap
    mov $0x20, %al
.Lnp_scan:
    mov (%rsi), %ah
    test %ah, %ah
    jz .Lmb_chk_mmap
    cmp $0x20, %al
    jne .Lnp_next
    cmpb $0x6E, (%rsi)              /* 'n' */
    jne .Lnp_next
    cmpb $0x6F, 1(%rsi)             /* 'o' */
    jne .Lnp_next
    cmpb $0x70, 2(%rsi)             /* 'p' */
    jne .Lnp_next
    cmpb $0x69, 3(%rsi)             /* 'i' */
    jne .Lnp_next
    cmpb $0x64, 4(%rsi)             /* 'd' */
    jne .Lnp_next
    cmpb $0x31, 5(%rsi)             /* '1' */
    jne .Lnp_next
    movb 6(%rsi), %dl
    test %dl, %dl
    jz .Lnp_found
    cmp $0x20, %dl
    jne .Lnp_next
.Lnp_found:
    movq $1, os_boot_no_pid1(%rip)
    jmp .Lmb_chk_mmap
.Lnp_next:
    mov %ah, %al
    inc %rsi
    jmp .Lnp_scan
.Lmb_chk_mmap:
    testl $0x40, (%rdi)            /* mb_info->flags & MULTIBOOT_INFO_MEM_MAP */
    jz .Lmb_chk_mods
    movl 44(%rdi), %eax            /* mb_info->mmap_length */
    movq %rax, os_boot_mmap_len(%rip)
    movl 48(%rdi), %eax            /* mb_info->mmap_addr */
    movq %rax, os_boot_mmap_addr(%rip)
.Lmb_chk_mods:
    testl $0x08, (%rdi)            /* mb_info->flags & MULTIBOOT_INFO_MODS */
    jz .Lmb_chk_fb
    movl 20(%rdi), %eax            /* mb_info->mods_count */
    testl %eax, %eax
    jz .Lmb_chk_fb
    movl 24(%rdi), %esi            /* mb_info->mods_addr */
    test %rsi, %rsi
    jz .Lmb_chk_fb
    movl 0(%rsi), %eax             /* mod_start */
    movl 4(%rsi), %edx             /* mod_end */
    cmp %rax, %rdx
    jbe .Lmb_chk_fb
    movq %rax, os_boot_mod_start(%rip)
    movq %rdx, os_boot_mod_end(%rip)
.Lmb_chk_fb:
    testl $0x1000, (%rdi)          /* mb_info->flags & MULTIBOOT_INFO_FRAMEBUFFER_INFO */
    jz .Lmb_done
    movq 88(%rdi), %rax            /* mb_info->framebuffer_addr */
    movq %rax, os_boot_fb_addr(%rip)
    movl 96(%rdi), %eax            /* mb_info->framebuffer_pitch */
    movq %rax, os_boot_fb_pitch(%rip)
    movl 100(%rdi), %eax           /* mb_info->framebuffer_width */
    movq %rax, os_boot_fb_width(%rip)
    movl 104(%rdi), %eax           /* mb_info->framebuffer_height */
    movq %rax, os_boot_fb_height(%rip)
    movzbl 108(%rdi), %eax         /* mb_info->framebuffer_bpp */
    movq %rax, os_boot_fb_bpp(%rip)
    movzbl 109(%rdi), %eax         /* mb_info->framebuffer_type */
    movq %rax, os_boot_fb_type(%rip)
    movzbl 110(%rdi), %eax         /* mb_info->framebuffer_red_field_position */
    movq %rax, os_boot_fb_red_pos(%rip)
    movzbl 114(%rdi), %eax         /* mb_info->framebuffer_blue_field_position */
    movq %rax, os_boot_fb_blue_pos(%rip)
.Lmb_done:
    /* Capture UEFI ACPI RSDP handoff tag written at mb_info + 120 ("XUOSRSDP") / +128 (pa). */
    mov saved_mb_magic(%rip), %eax
    cmp $0x2BADB002, %eax
    jne .Lmb_acpi_done
    mov saved_mb_info(%rip), %edi
    test %rdi, %rdi
    jz .Lmb_acpi_done
    movabs $0x58554F5352534450, %rax
    cmp %rax, 120(%rdi)
    jne .Lmb_acpi_done
    movq 128(%rdi), %rax
    movq %rax, os_boot_acpi_rsdp(%rip)
.Lmb_acpi_done:

    /* Populate BootInfo directly in linked .bss.boot symbol os_boot_info. */
    lea os_boot_info(%rip), %rdi
    movabs $0x58554F53, %rax       /* "XUOS" magic */
    mov %rax, 0(%rdi)
    mov saved_mb_magic(%rip), %eax
    mov %rax, 8(%rdi)              /* mb_magic */
    mov %rcx, 16(%rdi)             /* mem_upper_kb */
    lea isr_stub_table(%rip), %rax
    mov %rax, 24(%rdi)             /* isr_table_addr */
    lea xu_trap_handler(%rip), %rax
    mov %rax, 32(%rdi)             /* trap_handler_slot */
    lea __xu_start(%rip), %rax
    mov %rax, 40(%rdi)             /* xu_kernel_entry */
    lea _kernel_end(%rip), %rdx
    mov %rdx, 48(%rdi)             /* xu_kernel_end */
    lea boot_pml4(%rip), %rdx
    mov %rdx, 56(%rdi)             /* boot_pml4 */

    /* Jump into Xu freestanding kernel entry (__xu_start -> _xu_main). */
    and $-16, %rsp
    call __xu_start

.Lhang:
    cli
    hlt
    jmp .Lhang

/* ===== 48-vector Interrupt & Exception Trampoline ===== */
.macro ISR_NOERR vec
.align 8
isr_stub_\vec:
    pushq $0
    pushq $\vec
    jmp isr_common
.endm

.macro ISR_ERR vec
.align 8
isr_stub_\vec:
    pushq $\vec
    jmp isr_common
.endm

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

/* Hardware IRQs 0..15 mapped to IDT vectors 32..47 */
ISR_NOERR 32
ISR_NOERR 33
ISR_NOERR 34
ISR_NOERR 35
ISR_NOERR 36
ISR_NOERR 37
ISR_NOERR 38
ISR_NOERR 39
ISR_NOERR 40
ISR_NOERR 41
ISR_NOERR 42
ISR_NOERR 43
ISR_NOERR 44
ISR_NOERR 45
ISR_NOERR 46
ISR_NOERR 47

/* Per-CPU Local APIC periodic timer IRQ for AP preemption (vector 0x83 = 131, DPL=0) */
.globl lapic_timer_isr_asm
.align 8
lapic_timer_isr_asm:
    pushq $0
    pushq $131
    jmp isr_common

/* Cross-core AP->BSP 0-syscall SQPOLL process retirement IPI (vector 0x85 = 133, DPL=0) */
.globl sqpoll_exit_ipi_asm
.align 8
sqpoll_exit_ipi_asm:
    pushq $0
    pushq $133
    jmp isr_common

/* Matches #core/task.TrapFrame (176 bytes): r15..rax, vec, error_code, rip, cs, rflags, rsp, ss */
isr_common:
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    mov %rsp, %rdi
    mov %rsp, %rbx
    and $-16, %rsp
    cld
    cmpq $0, g_boot_smap_enabled(%rip)
    jz .Lisr_no_clac
    .byte 0x0f, 0x01, 0xca          /* clac */
.Lisr_no_clac:

    call xu_trap_handler
    test %rax, %rax
    cmovz %rbx, %rax
    mov %rax, %rsp
    cmp %rbx, %rax
    je .Lrestore_regs
    mov %rsp, %rbx
    and $-16, %rsp
    call xu_sched_post_switch
    mov %rbx, %rsp

.Lrestore_regs:
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    addq $16, %rsp
    iretq

/* u64 enter_ring3(u64 entry_rip, u64 user_rsp, u64 cpu_local, u64 user_pml4) */
.globl enter_ring3
enter_ring3:
    movq %rsp, 16(%rdx)
    movq %rbp, 24(%rdx)
    movq %rbx, 32(%rdx)
    movq %r12, 40(%rdx)
    movq %r13, 48(%rdx)
    movq %r14, 56(%rdx)
    movq %r15, 64(%rdx)

    cli
    movq %cr3, %rax
    movq %cr4, %r8
    testq $(1 << 17), %r8
    jz .Lsave_kcr3
    btsq $63, %rax
.Lsave_kcr3:
    movq %rax, 96(%rdx)
    movq %rcx, %cr3

    movw $0x1B, %ax
    movw %ax, %ds
    movw %ax, %es

    pushq $0x1B         /* SS  (User Data, RPL=3) */
    pushq %rsi          /* RSP (User stack top) */
    pushq $0x202        /* RFLAGS (IF=1, reserved bit 1) */
    pushq $0x23         /* CS  (User Code64, RPL=3) */
    pushq %rdi          /* RIP (User entry) */

    xorq %rax, %rax
    xorq %rbx, %rbx
    xorq %rcx, %rcx
    xorq %rbp, %rbp
    xorq %r8, %r8
    xorq %r9, %r9
    xorq %r10, %r10
    xorq %r11, %r11
    xorq %r12, %r12
    xorq %r13, %r13
    xorq %r14, %r14
    xorq %r15, %r15
    movq 128(%rdx), %rdi    /* CpuLocal.init_rdi */
    movq 136(%rdx), %rsi    /* CpuLocal.init_rsi */
    movq 144(%rdx), %rdx    /* CpuLocal.init_rdx (load last!) */
    iretq

/* u64 enter_ring3_fork(u64 fork_regs_ptr, u64 cpu_local, u64 cr3_val) */
.globl enter_ring3_fork
enter_ring3_fork:
    movq %rsp, 16(%rsi)
    movq %rbp, 24(%rsi)
    movq %rbx, 32(%rsi)
    movq %r12, 40(%rsi)
    movq %r13, 48(%rsi)
    movq %r14, 56(%rsi)
    movq %r15, 64(%rsi)

    cli
    movq %cr3, %rax
    movq %cr4, %r8
    testq $(1 << 17), %r8
    jz .Lsave_kcr3_fork
    btsq $63, %rax
.Lsave_kcr3_fork:
    movq %rax, 96(%rsi)
    movq %rdx, %cr3

    movw $0x1B, %ax
    movw %ax, %ds
    movw %ax, %es

    pushq $0x1B             /* SS (User Data, RPL=3) */
    pushq 8(%rdi)           /* RSP */
    movq 16(%rdi), %rax     /* RFLAGS */
    andq $0x00240ED5, %rax
    orq  $0x202, %rax
    pushq %rax
    pushq $0x23             /* CS (User Code64, RPL=3) */
    pushq 0(%rdi)           /* RIP */

    movq 24(%rdi), %rbp
    movq 32(%rdi), %rbx
    movq 40(%rdi), %r12
    movq 48(%rdi), %r13
    movq 56(%rdi), %r14
    movq 64(%rdi), %r15
    movq 80(%rdi), %rsi
    movq 88(%rdi), %rdx
    movq 96(%rdi), %r8
    movq 104(%rdi), %r9
    movq 112(%rdi), %r10
    movq 120(%rdi), %rax
    xorq %rcx, %rcx
    xorq %r11, %r11
    movq 72(%rdi), %rdi     /* load rdi last! */
    iretq

/* MSR_IA32_LSTAR target (IF=0, DF=0 via FMASK=0x600; rcx=user_rip, r11=user_rflags) */
.globl syscall_entry_asm
syscall_entry_asm:
    swapgs
    movq %rsp, %gs:8
    movq %gs:0, %rsp

    /* Push 10 qwords (80 bytes) -> keeps 16-byte stack alignment for call */
    pushq %gs:8         /* user RSP */
    pushq %rcx          /* user RIP */
    pushq %r11          /* user RFLAGS */
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    pushq %rax          /* saved syscall nr */
    movq %rsp, %gs:200  /* CpuLocal.active_syscall_frame */

    /* Preserve user GPRs across xu_syscall_dispatch (x86-64 syscall ABI only clobbers rcx, r11, rax).
       6 qwords (48 bytes) keep 16-byte stack alignment and preserve SyscallFrame at %gs:200. */
    pushq %rdi
    pushq %rsi
    pushq %rdx
    pushq %r8
    pushq %r9
    pushq %r10

    /* Xu x64 ABI: xu_syscall_dispatch(nr=rdi, a0=rsi, a1=rdx, a2=rcx, a3=r8, a4=r9, a5=r10) */
    movq %r9,  %r11     /* save user r9 (Linux syscall arg6 / mmap offset) */
    movq %r8,  %r9      /* a4 = user r8 */
    movq %r10, %r8      /* a3 = user r10 */
    movq %r11, %r10     /* a5 = user r9 */
    movq %rdx, %rcx     /* a2 = user rdx */
    movq %rsi, %rdx     /* a1 = user rsi */
    movq %rdi, %rsi     /* a0 = user rdi */
    movq %rax, %rdi     /* nr = user rax */
    call xu_syscall_dispatch

    popq %r10
    popq %r9
    popq %r8
    popq %rdx
    popq %rsi
    popq %rdi

    movq (%rsp), %rcx
    cmpq $60, %rcx          /* Linux SYS_EXIT */
    je .Lsys_exit
    cmpq $231, %rcx         /* Linux SYS_EXIT_GROUP */
    je .Lsys_exit
    cmpq $0x2000001, %rcx   /* macOS Darwin SYS_EXIT */
    je .Lsys_exit
    cmpq $0x2000169, %rcx   /* macOS Darwin bsdthread_terminate */
    je .Lsys_exit
    cmpq $0x3000000, %rcx   /* XuCore Native XU_SYS_EXIT */
    je .Lsys_exit
    cmpq $0x4000001, %rcx   /* Windows Bridge ExitProcess */
    je .Lsys_exit
    cmpq $0x400002C, %rcx   /* Windows Bridge ExitThread */
    je .Lsys_exit

    cmpq $0x3000000, %rcx   /* XuCore Native & Windows Bridge syscalls return raw RAX */
    jae .Lsys_ret_linux
    cmpq $0x2000000, %rcx
    jb .Lsys_ret_linux
    /* macOS Darwin BSD syscall: CF=0 on success, CF=1 & rax=errno on -4095..-1 */
    andq $-2, 56(%rsp)
    cmpq $-4095, %rax
    jb .Ldarwin_ok
    negq %rax
    orq $1, 56(%rsp)
.Ldarwin_ok:
    xorq %rdx, %rdx
.Lsys_ret_linux:
    movq $0, %gs:200
    movq %gs:208, %rcx
    testq %rcx, %rcx
    jz .Lno_sig_deliver
    movq %rcx, %rdi
    movq $0, %gs:208
    movq %gs:216, %rsi
    movq $0, %gs:216
.Lno_sig_deliver:

    addq $8, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    popq %r11
    andq $0x00240ED5, %r11
    orq  $0x202, %r11
    popq %rcx
    pushq %r8
    movq %rcx, %r8
    shrq $47, %r8
    testq %r8, %r8
    popq %r8
    jnz .Lsys_bad_rip
    popq %rsp
    swapgs
    sysretq

.Lsys_bad_rip:
    movq $-11, %rax
.Lsys_exit:
    movq $0, %gs:200
    movq $0, %gs:208
    movq $0, %gs:216
    movq %gs:96, %rdx
    movq %rdx, %cr3
    movq %gs:24, %rbp
    movq %gs:32, %rbx
    movq %gs:40, %r12
    movq %gs:48, %r13
    movq %gs:56, %r14
    movq %gs:64, %r15
    movq %gs:16, %rsp
    movw $0x10, %cx
    movw %cx, %ds
    movw %cx, %es
    swapgs
    sti
    ret

/* Ring 0 return target from isr_common after catching a Ring 3 fault (rdi=cpu_local, rax=exit_code) */
.globl user_fault_return_asm
user_fault_return_asm:
    movq 96(%rdi), %rdx
    movq %rdx, %cr3
    movw $0x10, %cx
    movw %cx, %ds
    movw %cx, %es
    movq 24(%rdi), %rbp
    movq 32(%rdi), %rbx
    movq 40(%rdi), %r12
    movq 48(%rdi), %r13
    movq 56(%rdi), %r14
    movq 64(%rdi), %r15
    movq 16(%rdi), %rsp
    sti
    ret

/* ===== XSAVE/XRSTOR & PKRU Hardware Helpers ===== */
.globl os_xgetbv
/* u64 os_xgetbv(u32 idx) */
os_xgetbv:
    movl %edi, %ecx
    xgetbv
    shlq $32, %rdx
    orq  %rdx, %rax
    ret

.globl os_xsetbv
/* void os_xsetbv(u32 idx, u64 val) */
os_xsetbv:
    movl %edi, %ecx
    movl %esi, %eax
    movq %rsi, %rdx
    shrq $32, %rdx
    xsetbv
    ret

.globl os_fxsave64
/* void os_fxsave64(u8 *buf) */
os_fxsave64:
    fxsave64 (%rdi)
    ret

.globl os_fxrstor64
/* void os_fxrstor64(u8 *buf) */
os_fxrstor64:
    fxrstor64 (%rdi)
    ret

.globl os_fpu_reset_default
/* void os_fpu_reset_default(void) */
os_fpu_reset_default:
    fninit
    pushq $0x1F80
    ldmxcsr (%rsp)
    popq %rax
    ret

.globl os_xsave64
/* void os_xsave64(u8 *buf, u64 mask) */
os_xsave64:
    movl %esi, %eax
    movq %rsi, %rdx
    shrq $32, %rdx
    xsave64 (%rdi)
    ret

.globl os_xrstor64
/* void os_xrstor64(u8 *buf, u64 mask) */
os_xrstor64:
    movl %esi, %eax
    movq %rsi, %rdx
    shrq $32, %rdx
    xrstor64 (%rdi)
    ret

.globl os_rdpkru
/* u32 os_rdpkru(void) */
os_rdpkru:
    xorl %ecx, %ecx
    rdpkru
    ret

.globl os_wrpkru
/* void os_wrpkru(u32 pkru) */
os_wrpkru:
    movl %edi, %eax
    xorl %ecx, %ecx
    xorl %edx, %edx
    wrpkru
    ret

.globl os_invpcid
/* void os_invpcid(u64 kind, u64 pcid, u64 addr) */
os_invpcid:
    subq $16, %rsp
    movq %rsi, 0(%rsp)
    movq %rdx, 8(%rsp)
    movq %rdi, %rax
    .byte 0x66, 0x0f, 0x38, 0x82, 0x04, 0x24
    addq $16, %rsp
    ret

.globl vmmouse_cmd_asm
/* void vmmouse_cmd_asm(u32 cmd, u32 arg, u32 *out_eax, u32 *out_ebx, u32 *out_ecx, u32 *out_edx) */
vmmouse_cmd_asm:
    pushq %rbx
    pushq %r12
    pushq %r13
    movq %rdx, %r10
    movq %rcx, %r11
    movq %r8,  %r12
    movq %r9,  %r13
    movl $0x564D5868, %eax
    movl %esi, %ebx
    movl %edi, %ecx
    movl $0x5658, %edx
    inl  %dx, %eax
    movl %eax, (%r10)
    movl %ebx, (%r11)
    movl %ecx, (%r12)
    movl %edx, (%r13)
    popq %r13
    popq %r12
    popq %rbx
    ret

.globl os_copy_user_raw
/* u64 os_copy_user_raw(u8 *dst, u8 *src, usize len, u64 use_smap) -> 0 ok, 1 fault */
os_copy_user_raw:
    testq %rdx, %rdx
    jz .Lcu_done_no_smap
    testq %rcx, %rcx
    jz .Lcu_q_loop
    .byte 0x0f, 0x01, 0xcb          /* stac */
.Lcu_q_loop:
    cmpq $8, %rdx
    jb .Lcu_b_loop
.Lcu_ld_q:
    movq (%rsi), %rax
.Lcu_st_q:
    movq %rax, (%rdi)
    addq $8, %rsi
    addq $8, %rdi
    subq $8, %rdx
    jmp .Lcu_q_loop
.Lcu_b_loop:
    testq %rdx, %rdx
    jz .Lcu_ok
.Lcu_ld_b:
    movb (%rsi), %al
.Lcu_st_b:
    movb %al, (%rdi)
    incq %rsi
    incq %rdi
    decq %rdx
    jmp .Lcu_b_loop
.Lcu_ok:
    testq %rcx, %rcx
    jz .Lcu_done_no_smap
    .byte 0x0f, 0x01, 0xca          /* clac */
.Lcu_done_no_smap:
    xorl %eax, %eax
    ret
.Lcu_fault:
    testq %rcx, %rcx
    jz .Lcu_fault_ret
    .byte 0x0f, 0x01, 0xca          /* clac */
.Lcu_fault_ret:
    movl $1, %eax
    ret

.globl os_copy_cstr_user_raw
/* i64 os_copy_cstr_user_raw(u8 *dst, u64 user_src, usize max_len, u64 use_smap) -> len >=0, -1 fault, -2 no nul */
os_copy_cstr_user_raw:
    testq %rdx, %rdx
    jz .Lcs_no_nul_raw
    xorq %r8, %r8
    testq %rcx, %rcx
    jz .Lcs_loop
    .byte 0x0f, 0x01, 0xcb          /* stac */
.Lcs_loop:
    cmpq %rdx, %r8
    jae .Lcs_no_nul
.Lcs_ld:
    movb (%rsi,%r8,1), %al
    movb %al, (%rdi,%r8,1)
    testb %al, %al
    jz .Lcs_ok
    incq %r8
    jmp .Lcs_loop
.Lcs_ok:
    testq %rcx, %rcx
    jz .Lcs_ok_ret
    .byte 0x0f, 0x01, 0xca          /* clac */
.Lcs_ok_ret:
    movq %r8, %rax
    ret
.Lcs_no_nul:
    testq %rcx, %rcx
    jz .Lcs_no_nul_raw
    .byte 0x0f, 0x01, 0xca          /* clac */
.Lcs_no_nul_raw:
    movq $-2, %rax
    ret
.Lcs_fault:
    testq %rcx, %rcx
    jz .Lcs_fault_ret
    .byte 0x0f, 0x01, 0xca          /* clac */
.Lcs_fault_ret:
    movq $-1, %rax
    ret

.pushsection .ex_table, "a"
    .align 8
    .quad .Lcu_ld_q, .Lcu_fault
    .quad .Lcu_st_q, .Lcu_fault
    .quad .Lcu_ld_b, .Lcu_fault
    .quad .Lcu_st_b, .Lcu_fault
    .quad .Lcs_ld, .Lcs_fault
.popsection

/* ===== Relocatable 16->32->64-bit AP Startup Trampoline (copied to 0x8000) ===== */
.code16
.globl ap_trampoline_start
.globl ap_trampoline_end
.align 16
ap_trampoline_start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    lgdt (0x8000 + (ap_gdt_ptr - ap_trampoline_start))
    movl %cr0, %eax
    orl  $1, %eax
    movl %eax, %cr0
    ljmpl $0x18, $(0x8000 + (ap_pm32 - ap_trampoline_start))

.code32
ap_pm32:
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs

    movl 0x8F00, %eax
    movl %eax, %cr3

    movl %cr4, %eax
    orl  $(1 << 5), %eax
    movl %eax, %cr4

    movl $0xC0000080, %ecx
    rdmsr
    orl  $0x900, %eax              /* LME | NXE */
    wrmsr

    movl %cr0, %eax
    orl  $0x80000001, %eax         /* PG | PE */
    movl %eax, %cr0
    ljmpl $0x08, $(0x8000 + (ap_lm64 - ap_trampoline_start))

.code64
ap_lm64:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs

    movq %cr0, %rax
    andq $~(1 << 2), %rax
    orq  $(1 << 1), %rax
    movq %rax, %cr0

    movq %cr4, %rax
    orq  $((1 << 9) | (1 << 10)), %rax
    movq %rax, %cr4

    /* Enable CR4.OSXSAVE + XCR0[x87|SSE|AVX] on AP core as well. */
    movl $1, %eax
    xorl %ecx, %ecx
    cpuid
    andl $0x14000000, %ecx
    cmpl $0x14000000, %ecx
    jne .Lno_xsave_ap
    movq %cr4, %rax
    orq  $(1 << 18), %rax
    movq %rax, %cr4
    xorl %ecx, %ecx
    xgetbv
    orl  $0x7, %eax
    xsetbv
.Lno_xsave_ap:

    movq 0x8F18, %rax
    lidt (%rax)

    movq 0x8F08, %rsp
    andq $-16, %rsp
    movq 0x8F10, %rax
    call *%rax
1:
    cli
    hlt
    jmp 1b

.align 8
ap_gdt:
    .quad 0x0000000000000000       /* 0x00: null */
    .quad 0x00AF9A000000FFFF       /* 0x08: 64-bit Kernel Code (matches BSP GDT/IDT) */
    .quad 0x00AF92000000FFFF       /* 0x10: 64-bit Kernel Data (matches BSP GDT) */
    .quad 0x00CF9A000000FFFF       /* 0x18: 32-bit Temp Code */
    .quad 0x00CF92000000FFFF       /* 0x20: 32-bit Temp Data */
ap_gdt_end:
ap_gdt_ptr:
    .word ap_gdt_end - ap_gdt - 1
    .long (0x8000 + (ap_gdt - ap_trampoline_start))
ap_trampoline_end:
.code64

.section .rodata.boot, "a"
.align 16
.globl user_demo_code_start
.globl user_demo_code_end
user_demo_code_start:
    movq $0x1234, %rbx
    movq $0x5678, %r12
    pushq $0x13572468

    /* Syscall 1: SYS_GETINFO (rax=2) */
    movq $2, %rax
    syscall
    cmpq $0x3300, %rax
    jb .Luser_fail
    cmpq $0x1234, %rbx
    jne .Luser_fail
    cmpq $0x5678, %r12
    jne .Luser_fail

    /* Syscall 2 (negative test): SYS_WRITE kernel address 0x100000 -> -1 */
    movq $1, %rax
    movq $1, %rdi
    movq $0x100000, %rsi
    movq $8, %rdx
    syscall
    cmpq $-1, %rax
    jne .Luser_fail

    /* Syscall 3: SYS_WRITE user message on COM1 */
    movq $1, %rax
    movq $1, %rdi
    leaq .Luser_msg(%rip), %rsi
    movq $(.Luser_msg_end - .Luser_msg), %rdx
    syscall
    cmpq $(.Luser_msg_end - .Luser_msg), %rax
    jne .Luser_fail
    cmpq $0x1234, %rbx
    jne .Luser_fail
    cmpq $0x5678, %r12
    jne .Luser_fail

    popq %rcx
    cmpq $0x13572468, %rcx
    jne .Luser_fail

    /* Syscall 4: SYS_EXIT(42) */
    movq $60, %rax
    movq $42, %rdi
    syscall

.Luser_fail:
    movq $60, %rax
    movq $99, %rdi
    syscall

.Luser_msg:
    .ascii "[RING3] Hello from CPL=3 via syscall/sysret!\n"
.Luser_msg_end:
user_demo_code_end:

/* Multi-core preemptive Ring-3 worker stub (RDI = worker_id 0..3):
   - Checks private CR3 page at VA 0x500000 equals (0xA0000000 | worker_id)
   - Exercises LNX_MMAP + demand-#PF write/read + LNX_MUNMAP
   - Runs 16 busy-wait/syscall rounds so both BSP PIT and AP LAPIC preempt across tasks
   - Verifies private CR3 cookie again after preemptions and exits via SYS_EXIT(0x40 + worker_id) */
.align 16
.globl smp_user_worker_code_start
.globl smp_user_worker_code_end
smp_user_worker_code_start:
    movq %rdi, %r12
    movq $0x500000, %r13
    movl $0xA0000000, %r14d
    orl %r12d, %r14d

    movl (%r13), %eax
    cmpl %r14d, %eax
    jne .Lsmp_user_fail

    /* LNX_MMAP(addr=0, len=4096, prot=3, flags=0x22, fd=-1, off=0) */
    movq $9, %rax
    xorq %rdi, %rdi
    movq $4096, %rsi
    movq $3, %rdx
    movq $0x22, %r10
    movq $-1, %r8
    xorq %r9, %r9
    syscall
    cmpq $-4096, %rax
    jae .Lsmp_user_fail
    movq %rax, %r15
    movl %r14d, (%r15)
    movl (%r15), %eax
    cmpl %r14d, %eax
    jne .Lsmp_user_fail

    /* LNX_MUNMAP(va, 4096) */
    movq $11, %rax
    movq %r15, %rdi
    movq $4096, %rsi
    syscall
    testq %rax, %rax
    jnz .Lsmp_user_fail

    /* Establish host-speed-independent 40-tick wall-clock window via SYS_GETINFO */
    movq $2, %rax
    syscall
    cmpq $0x3300, %rax
    jb .Lsmp_user_fail
    leaq 40(%rax), %rbx
    xorq %r15, %r15

.Lsmp_user_loop:
    movq $2000, %rcx
.Lsmp_user_spin:
    pause
    decq %rcx
    jnz .Lsmp_user_spin

    /* LNX_GETPID (39) */
    movq $39, %rax
    syscall
    testq %rax, %rax
    jz .Lsmp_user_fail

    /* SYS_GETINFO (2) -> 0x3300 + trap_ticks() */
    movq $2, %rax
    syscall
    cmpq $0x3300, %rax
    jb .Lsmp_user_fail

    /* Re-verify private CR3 page wasn't clobbered across cross-core context switches */
    movl (%r13), %edx
    cmpl %r14d, %edx
    jne .Lsmp_user_fail

    incq %r15
    cmpq $16, %r15
    jb .Lsmp_user_loop
    cmpq %rbx, %rax
    jae .Lsmp_user_done
    cmpq $50000, %r15
    jb .Lsmp_user_loop

.Lsmp_user_done:
    /* SYS_EXIT(0x40 + worker_id) */
    movq $60, %rax
    leaq 0x40(%r12), %rdi
    syscall

.Lsmp_user_fail:
    movq $60, %rax
    movq $99, %rdi
    syscall
smp_user_worker_code_end:

/* Ring 3 FSGSBASE + PKRU (CR4.PKE) protection key test stub:
   rdi = data_va, rsi = pku_va (mapped with PTE key 1), rdx = fs_target_va */
.align 16
.globl harden_pku_code_start
.globl harden_pku_code_end
harden_pku_code_start:
    wrfsbase %rdx
    xorq %rax, %rax
    rdfsbase %rax
    movq %rax, 0(%rdi)

    xorl %ecx, %ecx
    rdpkru
    movl %eax, 16(%rdi)

    movabs $0x1122334455667788, %rax
    movq %rax, 0(%rsi)
    movq 0(%rsi), %rcx
    movq %rcx, 8(%rdi)

    /* Set PKRU = 0x08 (WD1 = 1 -> disable writes to Protection Key 1) */
    movl $0x08, %eax
    xorl %ecx, %ecx
    xorl %edx, %edx
    wrpkru
    movq $1, 24(%rdi)

    /* Attempt write to Key-1 page -> hardware #PF (vec=14, err bit 5 PK=1) */
    movabs $0xDEADBEEFCAFEBABE, %rax
    movq %rax, 0(%rsi)

    movq $60, %rax
    movq $99, %rdi
    syscall
harden_pku_code_end:

/* Ring 3 CR4.UMIP test stub: SGDT in CPL=3 must trap with #GP(0) (vec=13) */
.align 16
.globl harden_umip_code_start
.globl harden_umip_code_end
harden_umip_code_start:
    subq $16, %rsp
    sgdt (%rsp)
    movq $60, %rax
    movq $98, %rdi
    syscall
harden_umip_code_end:

.align 16
gdt64:
    .quad 0x0000000000000000       /* 0x00: Null descriptor */
    .quad 0x00AF9A000000FFFF       /* 0x08: 64-bit Kernel Code */
    .quad 0x00AF92000000FFFF       /* 0x10: 64-bit Kernel Data */
gdt64_end:

gdt64_ptr:
    .word gdt64_end - gdt64 - 1
    .quad gdt64

.align 8
.globl isr_stub_table
isr_stub_table:
    .quad isr_stub_0,  isr_stub_1,  isr_stub_2,  isr_stub_3
    .quad isr_stub_4,  isr_stub_5,  isr_stub_6,  isr_stub_7
    .quad isr_stub_8,  isr_stub_9,  isr_stub_10, isr_stub_11
    .quad isr_stub_12, isr_stub_13, isr_stub_14, isr_stub_15
    .quad isr_stub_16, isr_stub_17, isr_stub_18, isr_stub_19
    .quad isr_stub_20, isr_stub_21, isr_stub_22, isr_stub_23
    .quad isr_stub_24, isr_stub_25, isr_stub_26, isr_stub_27
    .quad isr_stub_28, isr_stub_29, isr_stub_30, isr_stub_31
    .quad isr_stub_32, isr_stub_33, isr_stub_34, isr_stub_35
    .quad isr_stub_36, isr_stub_37, isr_stub_38, isr_stub_39
    .quad isr_stub_40, isr_stub_41, isr_stub_42, isr_stub_43
    .quad isr_stub_44, isr_stub_45, isr_stub_46, isr_stub_47

.section .text
.globl os_set_smap_enabled
/* void os_set_smap_enabled(u64 enabled) */
os_set_smap_enabled:
    movq %rdi, g_boot_smap_enabled(%rip)
    ret

.section .data.boot, "aw"
.align 8
.globl g_boot_smap_enabled
g_boot_smap_enabled:
    .quad 0
saved_mb_magic:
    .long 0
saved_mb_info:
    .long 0

.section .bss.boot, "aw", @nobits
.align 8
.globl os_boot_info
os_boot_info:
    .skip 64
.globl os_boot_auto_ui
os_boot_auto_ui:
    .skip 8
.globl os_boot_auto_installer
os_boot_auto_installer:
    .skip 8
.globl os_boot_no_pid1
os_boot_no_pid1:
    .skip 8
.globl os_boot_root_gpt
os_boot_root_gpt:
    .skip 8
.globl os_boot_mmap_addr
os_boot_mmap_addr:
    .skip 8
.globl os_boot_mmap_len
os_boot_mmap_len:
    .skip 8
.globl os_boot_mod_start
os_boot_mod_start:
    .skip 8
.globl os_boot_mod_end
os_boot_mod_end:
    .skip 8
.globl os_boot_fb_addr
os_boot_fb_addr:
    .skip 8
.globl os_boot_fb_pitch
os_boot_fb_pitch:
    .skip 8
.globl os_boot_fb_width
os_boot_fb_width:
    .skip 8
.globl os_boot_fb_height
os_boot_fb_height:
    .skip 8
.globl os_boot_fb_bpp
os_boot_fb_bpp:
    .skip 8
.globl os_boot_fb_type
os_boot_fb_type:
    .skip 8
.globl os_boot_acpi_rsdp
os_boot_acpi_rsdp:
    .skip 8
.globl os_boot_fb_red_pos
os_boot_fb_red_pos:
    .skip 8
.globl os_boot_fb_blue_pos
os_boot_fb_blue_pos:
    .skip 8
.align 4096
boot_pml4:
    .skip 4096
boot_pdpt:
    .skip 4096
boot_pd0:
    .skip 4096
boot_pd1:
    .skip 4096
boot_pd2:
    .skip 4096
boot_pd3:
    .skip 4096
.align 16
_boot_stack_bottom:
    .skip 65536
_boot_stack_top:

.section .note.GNU-stack, "", @progbits
