/* Minimal freestanding AArch64 PE32+ EFI CRT0, self-relocator, and kernel handoff. */

.section .reloc, "a"
    .long 0, 8

.section .text.entry, "ax"
.globl _efi_start
_efi_start:
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    stp x0, x1, [sp, #16]

    /* Compute runtime image load base and apply R_AARCH64_RELATIVE relocations (PC-relative!). */
    adr x2, _image_base
    adrp x3, __rela_start
    add x3, x3, :lo12:__rela_start
    adrp x4, __rela_end
    add x4, x4, :lo12:__rela_end
    movz x7, #1027                          /* R_AARCH64_RELATIVE */
1:
    cmp x3, x4
    b.hs 3f
    ldp x5, x6, [x3]                        /* x5 = r_offset, x6 = r_info */
    ldr x8, [x3, #16]                       /* x8 = r_addend */
    and x6, x6, #0xFFFFFFFF
    cmp x6, x7
    b.ne 2f
    add x8, x8, x2
    str x8, [x2, x5]
2:
    add x3, x3, #24
    b 1b
3:
    /* Zero BSS after applying relocations. */
    adrp x3, __bss_start
    add x3, x3, :lo12:__bss_start
    adrp x4, __bss_end
    add x4, x4, :lo12:__bss_end
4:
    cmp x3, x4
    b.hs 5f
    str xzr, [x3], #8
    b 4b
5:
    ldp x0, x1, [sp, #16]
    bl efi_main
    ldp x29, x30, [sp], #32
    ret

/* void a64_efi_handoff(
 *   x0 = kernel_src,
 *   x1 = kernel_size,
 *   x2 = ramdisk_pa,
 *   x3 = ramdisk_size,
 *   x4 = dtb_src,
 *   x5 = dtb_size,
 *   x6 = bootinfo_src)
 */
.section .text
.globl a64_efi_handoff
a64_efi_handoff:
    msr daifset, #0xF

    mov x19, x0                             /* kernel_src */
    mov x20, x1                             /* kernel_size */
    mov x21, x2                             /* ramdisk_pa */
    mov x22, x3                             /* ramdisk_size */
    mov x23, x4                             /* dtb_src */
    mov x24, x5                             /* dtb_size */
    mov x25, x6                             /* bootinfo_src */

    /* Copy DTB to 0x40000000 if provided. */
    cbz x23, .Lskip_dtb
    cbz x24, .Lskip_dtb
    mov x9, #0x40000000
    mov x10, #0
.Lcopy_dtb:
    cmp x10, x24
    b.hs .Lskip_dtb
    ldr x11, [x23, x10]
    str x11, [x9, x10]
    add x10, x10, #8
    b .Lcopy_dtb
.Lskip_dtb:

    /* Copy Arm64EfiBootInfo (256 bytes) to 0x4007F000. */
    ldr x9, =0x4007F000
    mov x10, #0
.Lcopy_bi:
    cmp x10, #256
    b.hs .Lbi_done
    ldr x11, [x25, x10]
    str x11, [x9, x10]
    add x10, x10, #8
    b .Lcopy_bi
.Lbi_done:

    /* Ensure kernel Image resides at 0x40080000. */
    ldr x9, =0x40080000
    cmp x19, x9
    b.eq .Lkern_in_place
    mov x10, #0
.Lcopy_kern:
    cmp x10, x20
    b.hs .Lkern_in_place
    ldr x11, [x19, x10]
    str x11, [x9, x10]
    add x10, x10, #8
    b .Lcopy_kern
.Lkern_in_place:

    /* Clean & invalidate D-cache over DTB + BootInfo + Kernel Image. */
    mov x10, #0x40000000
    ldr x11, =0x40080000
    add x11, x11, x20
    add x11, x11, #63
    and x11, x11, #~63
.Ldc_kern:
    cmp x10, x11
    b.hs .Ldc_kern_done
    dc civac, x10
    add x10, x10, #32
    b .Ldc_kern
.Ldc_kern_done:

    /* Clean & invalidate D-cache over decompressed XuFS RAM-disk if present. */
    cbz x21, .Ldc_done
    cbz x22, .Ldc_done
    and x10, x21, #~63
    add x11, x21, x22
    add x11, x11, #63
    and x11, x11, #~63
.Ldc_rd:
    cmp x10, x11
    b.hs .Ldc_done
    dc civac, x10
    add x10, x10, #32
    b .Ldc_rd
.Ldc_done:
    dsb sy

    /* Prepare kernel entry arguments: x0 = dtb_pa (0x40000000 or 0), x1 = bootinfo_pa. */
    mov x0, #0
    cbz x24, 1f
    mov x0, #0x40000000
1:
    ldr x1, =0x4007F000
    mov x2, #0
    mov x3, #0

    mrs x9, CurrentEL
    ubfx x9, x9, #2, #2
    cmp x9, #2
    b.eq .Lhandoff_el2

    /* Entered at EL1: disable MMU/caches and jump directly to 0x40080000. */
    mrs x10, sctlr_el1
    bic x10, x10, #(1 << 0)                 /* M */
    bic x10, x10, #(1 << 2)                 /* C */
    bic x10, x10, #(1 << 12)                /* I */
    msr sctlr_el1, x10
    isb
    ic iallu
    dsb sy
    isb
    ldr x9, =0x40080000
    br x9

.Lhandoff_el2:
    /* Disable EL2 MMU/caches and drop cleanly into EL1h with MMU/caches off. */
    mrs x10, sctlr_el2
    bic x10, x10, #(1 << 0)
    bic x10, x10, #(1 << 2)
    bic x10, x10, #(1 << 12)
    msr sctlr_el2, x10
    isb
    ic iallu
    dsb sy
    isb

    mov x10, #(1 << 31)                     /* HCR_EL2.RW = 1 (AArch64 EL1) */
    msr hcr_el2, x10
    mov x10, #3                             /* CNTHCTL_EL2: allow EL1PCTEN & EL1PCEN */
    msr cnthctl_el2, x10
    msr cntvoff_el2, xzr
    ldr x10, =0x30D00800                    /* SCTLR_EL1 reset (MMU/C/I disabled, little-endian) */
    msr sctlr_el1, x10
    mov x10, #0x3C5                         /* SPSR_EL2: EL1h, DAIF masked */
    msr spsr_el2, x10
    ldr x10, =0x40080000
    msr elr_el2, x10
    isb
    eret
