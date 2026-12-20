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

/* void a64_efi_handoff(const A64HandoffArgs *args)
 *   [x0 +  0] = kernel_src
 *   [x0 +  8] = kernel_size
 *   [x0 + 16] = ramdisk_pa
 *   [x0 + 24] = ramdisk_size
 *   [x0 + 32] = dtb_src
 *   [x0 + 40] = dtb_size
 *   [x0 + 48] = bootinfo_src
 *   [x0 + 56] = phys_ram_base
 *   [x0 + 64] = boot_l0_pa
 */
.section .text
.globl a64_efi_handoff
a64_efi_handoff:
    msr daifset, #0xF

    ldr x19, [x0, #0]                       /* kernel_src */
    ldr x20, [x0, #8]                       /* kernel_size */
    ldr x21, [x0, #16]                      /* ramdisk_pa */
    ldr x22, [x0, #24]                      /* ramdisk_size */
    ldr x23, [x0, #32]                      /* dtb_src */
    ldr x24, [x0, #40]                      /* dtb_size */
    ldr x25, [x0, #48]                      /* bootinfo_src */
    ldr x26, [x0, #56]                      /* phys_ram_base */
    ldr x27, [x0, #64]                      /* boot_l0_pa */

    /* Copy DTB to phys_ram_base if provided. */
    cbz x23, .Lskip_dtb
    cbz x24, .Lskip_dtb
    mov x9, x26
    mov x10, #0
.Lcopy_dtb:
    cmp x10, x24
    b.hs .Lskip_dtb
    ldr x11, [x23, x10]
    str x11, [x9, x10]
    add x10, x10, #8
    b .Lcopy_dtb
.Lskip_dtb:

    /* Copy Arm64EfiBootInfo (320 bytes) to phys_ram_base + 0x7F000. */
    ldr x9, =0x0007F000
    add x9, x26, x9
    mov x10, #0
.Lcopy_bi:
    cmp x10, #320
    b.hs .Lbi_done
    ldr x11, [x25, x10]
    str x11, [x9, x10]
    add x10, x10, #8
    b .Lcopy_bi
.Lbi_done:

    /* Ensure kernel Image resides at phys_ram_base + 0x80000 (overlap-safe). */
    add x9, x26, #0x80000
    cmp x19, x9
    b.eq .Lkern_in_place
    b.hi .Lcopy_kern_fwd
    add x12, x19, x20
    cmp x12, x9
    b.ls .Lcopy_kern_fwd
    add x10, x20, #7
    and x10, x10, #~7
.Lcopy_kern_rev:
    cbz x10, .Lkern_in_place
    sub x10, x10, #8
    ldr x11, [x19, x10]
    str x11, [x9, x10]
    b .Lcopy_kern_rev
.Lcopy_kern_fwd:
    mov x10, #0
.Lcopy_kern:
    cmp x10, x20
    b.hs .Lkern_in_place
    ldr x11, [x19, x10]
    str x11, [x9, x10]
    add x10, x10, #8
    b .Lcopy_kern
.Lkern_in_place:

    /* Clean D-cache by VA to PoC (dc cvac, no WnR=1 invalidation) over ONLY actually written regions. */
    cbz x23, .Ldc_bi
    cbz x24, .Ldc_bi
    mov x10, x26
    add x11, x26, x24
    add x11, x11, #63
    and x11, x11, #~63
.Ldc_dtb:
    cmp x10, x11
    b.hs .Ldc_bi
    dc cvac, x10
    add x10, x10, #32
    b .Ldc_dtb
.Ldc_bi:
    ldr x10, =0x0007F000
    add x10, x26, x10
    add x11, x10, #384
.Ldc_bi_loop:
    cmp x10, x11
    b.hs .Ldc_kern_start
    dc cvac, x10
    add x10, x10, #32
    b .Ldc_bi_loop
.Ldc_kern_start:
    add x10, x26, #0x80000
    add x11, x10, x20
    add x11, x11, #63
    and x11, x11, #~63
.Ldc_kern:
    cmp x10, x11
    b.hs .Ldc_kern_done
    dc cvac, x10
    add x10, x10, #32
    b .Ldc_kern
.Ldc_kern_done:

    /* Clean D-cache over decompressed XuFS RAM-disk if present. */
    cbz x21, .Ldc_rd_done
    cbz x22, .Ldc_rd_done
    and x10, x21, #~63
    add x11, x21, x22
    add x11, x11, #63
    and x11, x11, #~63
.Ldc_rd:
    cmp x10, x11
    b.hs .Ldc_rd_done
    dc cvac, x10
    add x10, x10, #32
    b .Ldc_rd
.Ldc_rd_done:

    /* Clean D-cache over boot page tables (32 KiB) if present. */
    cbz x27, .Ldc_done
    mov x10, x27
    add x11, x27, #32768
.Ldc_pt:
    cmp x10, x11
    b.hs .Ldc_done
    dc cvac, x10
    add x10, x10, #32
    b .Ldc_pt
.Ldc_done:
    dsb sy

    /* Preload MMU/jump constants before altering SCTLR_EL1.M. */
    ldr x12, =0x00000000004404FF            /* MAIR: WB + Dev-nGnRE + Normal-NC */
    mrs x13, id_aa64mmfr0_el1
    and x13, x13, #7
    cmp x13, #5
    b.ls 2f
    mov x13, #5
2:
    ldr x14, =0x0000000000803510
    orr x13, x14, x13, lsl #32              /* Dynamic TCR_EL1 matching hardware PARange */
    ldr x14, =0x30D01805                    /* SCTLR_EL1 M|C|I + RES1 (WXN=0, A=0) */
    ldr x15, =0x40080000                    /* Kernel virtual entrypoint */

    /* Prepare kernel entry arguments: x0 = dtb_va (0x40000000 or 0), x1 = bootinfo_va (0x4007F000). */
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

    /* Entered at EL1: disable UEFI MMU/caches cleanly. */
    mrs x10, sctlr_el1
    bic x10, x10, #(1 << 0)                 /* M */
    bic x10, x10, #(1 << 2)                 /* C */
    bic x10, x10, #(1 << 12)                /* I */
    msr sctlr_el1, x10
    isb
    ic iallu
    tlbi vmalle1
    dsb sy
    isb
    cbz x27, .Lel1_jump

    msr mair_el1, x12
    msr tcr_el1, x13
    msr ttbr0_el1, x27
    msr ttbr1_el1, xzr
    dsb sy
    isb
    tlbi vmalle1
    dsb sy
    isb
    add x10, x27, #28672
    br x10
.Lel1_jump:
    br x15

.Lhandoff_el2:
    /* Disable EL2 MMU/caches and drop cleanly into EL1h. */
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
    cbz x27, .Lel2_nommu

    msr mair_el1, x12
    msr tcr_el1, x13
    msr ttbr0_el1, x27
    msr ttbr1_el1, xzr
    dsb sy
    isb
    tlbi vmalle1
    dsb sy
    isb
    msr sctlr_el1, x14
    b .Lel2_eret

.Lel2_nommu:
    ldr x10, =0x30D00800                    /* SCTLR_EL1 reset (MMU/C/I disabled, little-endian) */
    msr sctlr_el1, x10
.Lel2_eret:
    mov x10, #0x3C5                         /* SPSR_EL2: EL1h, DAIF masked */
    msr spsr_el2, x10
    msr elr_el2, x15
    isb
    eret
