/* XUOS x86_64 Legacy BIOS Stage 2 Entry & 16-bit Real-Mode Thunks.
 * Entered at 0x0000:0x8000 in 16-bit Real Mode with DL = BIOS boot drive.
 */
.section .text.entry, "ax"
.code16
.globl _start
_start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movw $0x7C00, %sp
    movb %dl, g_boot_drive

    /* Enable A20 via BIOS INT 15h AX=2401h and System Control Port A (0x92). */
    movw $0x2401, %ax
    int  $0x15
    inb  $0x92, %al
    testb $0x02, %al
    jnz  .La20_done
    orb  $0x02, %al
    andb $0xFE, %al
    outb %al, $0x92
.La20_done:

    /* Query BIOS INT 15h E820 into Multiboot1 mmap buffer at 0x00012000 (max 64 entries). */
    movw $0x1200, %ax
    movw %ax, %es
    xorw %di, %di
    xorl %ebx, %ebx
    xorl %esi, %esi                  /* byte count written */
    movl $130048, g_mem_upper_kb

.Le820_loop:
    cmpl $(64 * 24), %esi
    jae  .Le820_done
    movl $20, %es:(%di)              /* Multiboot1 mmap_entry.size = 20 */
    pushw %di
    addw $4, %di
    movl $0x0000E820, %eax
    movl $20, %ecx
    movl $0x534D4150, %edx           /* "SMAP" */
    int  $0x15
    popw %di
    jc   .Le820_done
    cmpl $0x534D4150, %eax
    jne  .Le820_done
    cmpl $20, %ecx
    jb   .Le820_next

    /* If type == 1 and base == 0x00100000 (low:0x00100000, hi:0), track mem_upper_kb. */
    cmpl $1, %es:20(%di)
    jne  .Le820_advance
    cmpl $0, %es:8(%di)
    jne  .Le820_advance
    cmpl $0x00100000, %es:4(%di)
    jne  .Le820_advance
    movl %es:12(%di), %eax           /* length_low */
    cmpl $0, %es:16(%di)
    je   .Le820_len_ok
    movl $0xFFFFF000, %eax
.Le820_len_ok:
    shrl $10, %eax                   /* bytes -> KiB */
    movl %eax, g_mem_upper_kb

.Le820_advance:
    addw $24, %di
    addl $24, %esi
.Le820_next:
    testl %ebx, %ebx
    jnz  .Le820_loop

.Le820_done:
    movl %esi, g_e820_bytes

    /* Switch to 32-bit flat Protected Mode. */
    cli
    lgdt gdt_ptr
    movl %cr0, %eax
    orl  $1, %eax
    movl %eax, %cr0
    ljmp $0x08, $.Lpm32_start

.code32
.Lpm32_start:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $0x0007F000, %esp

    /* Zero .bss only (after .data globals). */
    movl $_bss_start, %edi
    movl $_bss_end, %ecx
    subl %edi, %ecx
    xorl %eax, %eax
    cld
    rep stosb

    call stage2_main

.Lpm32_hang:
    cli
    hlt
    jmp  .Lpm32_hang

/* int bios_int13_read(uint32_t lba_lo, uint32_t lba_hi, uint16_t count, uint16_t dst_seg, uint16_t dst_off) */
.globl bios_int13_read
bios_int13_read:
    pushl %ebp
    movl %esp, %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    pushfl
    cli

    movl 8(%ebp), %eax
    movl %eax, rm_dap_lba_lo
    movl 12(%ebp), %eax
    movl %eax, rm_dap_lba_hi
    movw 16(%ebp), %ax
    movw %ax, rm_dap_cnt
    movw 20(%ebp), %ax
    movw %ax, rm_dap_seg
    movw 24(%ebp), %ax
    movw %ax, rm_dap_off

    movl %esp, saved_pm32_esp
    ljmp $0x18, $.L13_pm16

.code16
.L13_pm16:
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl %cr0, %eax
    andl $0xFFFFFFFE, %eax
    movl %eax, %cr0
    ljmp $0x0000, $.L13_rm16

.L13_rm16:
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movw $0x7B00, %sp
    lidt rm_idt_ptr
    sti

    movb $0x42, %ah
    movb g_boot_drive, %dl
    movw $rm_dap, %si
    int  $0x13
    cli
    movl $0, rm_ret_val
    jnc  .L13_rm_done
    movl $-1, rm_ret_val
.L13_rm_done:
    cli
    lgdt gdt_ptr
    movl %cr0, %eax
    orl  $1, %eax
    movl %eax, %cr0
    ljmp $0x08, $.L13_pm32_back

.code32
.L13_pm32_back:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl saved_pm32_esp, %esp
    movl rm_ret_val, %eax
    popfl
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret

/* uint16_t bios_vbe_call(uint16_t ax, uint16_t bx, uint16_t cx, uint16_t es_val, uint16_t di_val) */
.globl bios_vbe_call
bios_vbe_call:
    pushl %ebp
    movl %esp, %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    pushfl
    cli

    movw 8(%ebp), %ax
    movw %ax, vbe_arg_ax
    movw 12(%ebp), %ax
    movw %ax, vbe_arg_bx
    movw 16(%ebp), %ax
    movw %ax, vbe_arg_cx
    movw 20(%ebp), %ax
    movw %ax, vbe_arg_es
    movw 24(%ebp), %ax
    movw %ax, vbe_arg_di

    movl %esp, saved_pm32_esp
    ljmp $0x18, $.Lvbe_pm16

.code16
.Lvbe_pm16:
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl %cr0, %eax
    andl $0xFFFFFFFE, %eax
    movl %eax, %cr0
    ljmp $0x0000, $.Lvbe_rm16

.Lvbe_rm16:
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movw $0x7B00, %sp
    lidt rm_idt_ptr
    sti

    movw vbe_arg_es, %ax
    movw %ax, %es
    movw vbe_arg_di, %di
    movw vbe_arg_bx, %bx
    movw vbe_arg_cx, %cx
    movw vbe_arg_ax, %ax
    int  $0x10
    cli
    movzwl %ax, %eax
    movl %eax, rm_ret_val

    cli
    xorw %ax, %ax
    movw %ax, %ds
    lgdt gdt_ptr
    movl %cr0, %eax
    orl  $1, %eax
    movl %eax, %cr0
    ljmp $0x08, $.Lvbe_pm32_back

.code32
.Lvbe_pm32_back:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl saved_pm32_esp, %esp
    movl rm_ret_val, %eax
    popfl
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret

/* void bios_jump_multiboot(uint32_t entry, uint32_t magic, uint32_t mbi_addr) */
.globl bios_jump_multiboot
bios_jump_multiboot:
    cli
    movl 4(%esp), %ecx
    movl 8(%esp), %eax
    movl 12(%esp), %ebx
    jmp  *%ecx

.section .data
.align 8
gdt_table:
    .quad 0x0000000000000000         /* 0x00: null */
    .quad 0x00CF9A000000FFFF         /* 0x08: 32-bit code */
    .quad 0x00CF92000000FFFF         /* 0x10: 32-bit data */
    .quad 0x00009A000000FFFF         /* 0x18: 16-bit code (limit 64K, D=0, G=0) */
    .quad 0x000092000000FFFF         /* 0x20: 16-bit data (limit 64K, B=0, G=0) */

gdt_ptr:
    .word (5 * 8 - 1)
    .long gdt_table

rm_idt_ptr:
    .word 0x03FF
    .long 0

.align 4
.globl g_e820_bytes
g_e820_bytes:
    .long 0
.globl g_mem_upper_kb
g_mem_upper_kb:
    .long 130048
saved_pm32_esp:
    .long 0
rm_ret_val:
    .long 0
.globl g_boot_drive
g_boot_drive:
    .byte 0x80
    .byte 0, 0, 0

.align 4
rm_dap:
    .byte 16
    .byte 0
rm_dap_cnt:
    .word 0
rm_dap_off:
    .word 0
rm_dap_seg:
    .word 0
rm_dap_lba_lo:
    .long 0
rm_dap_lba_hi:
    .long 0

vbe_arg_ax: .word 0
vbe_arg_bx: .word 0
vbe_arg_cx: .word 0
vbe_arg_es: .word 0
vbe_arg_di: .word 0
