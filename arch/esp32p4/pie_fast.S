    .section .iram.boot,"ax",@progbits
    .align 2

    .global xuos_p4_pie_memcpy
    .type xuos_p4_pie_memcpy, @function
/* void xuos_p4_pie_memcpy(void *dst [a0], const void *src [a1], uint32_t bytes [a2]) */
xuos_p4_pie_memcpy:
    beqz    a2, .Lmc_done
    xor     t0, a0, a1
    andi    t0, t0, 15
    bnez    t0, .Lmc_check4
    li      t0, 16
    bltu    a2, t0, .Lmc_tail4
.Lmc_align16:
    andi    t0, a0, 15
    beqz    t0, .Lmc_pie64
    lbu     t1, 0(a1)
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, -1
    bnez    a2, .Lmc_align16
    ret
.Lmc_pie64:
    srli    t0, a2, 6
    beqz    t0, .Lmc_pie16
    esp.lp.setup 0, t0, .Lmc_pie64_end
    esp.vld.128.ip q0, a1, 16
    esp.vld.128.ip q1, a1, 16
    esp.vld.128.ip q2, a1, 16
    esp.vld.128.ip q3, a1, 16
    esp.vst.128.ip q0, a0, 16
    esp.vst.128.ip q1, a0, 16
    esp.vst.128.ip q2, a0, 16
    esp.vst.128.ip q3, a0, 16
.Lmc_pie64_end:
    andi    a2, a2, 63
    beqz    a2, .Lmc_done
.Lmc_pie16:
    srli    t0, a2, 4
    beqz    t0, .Lmc_tail4
    esp.lp.setup 0, t0, .Lmc_pie16_end
    esp.vld.128.ip q0, a1, 16
    esp.vst.128.ip q0, a0, 16
.Lmc_pie16_end:
    andi    a2, a2, 15
    beqz    a2, .Lmc_done
.Lmc_tail4:
    li      t0, 4
    bltu    a2, t0, .Lmc_byte
.Lmc_loop4:
    lw      t1, 0(a1)
    sw      t1, 0(a0)
    addi    a0, a0, 4
    addi    a1, a1, 4
    addi    a2, a2, -4
    li      t0, 4
    bgeu    a2, t0, .Lmc_loop4
    beqz    a2, .Lmc_done
    j       .Lmc_byte
.Lmc_check4:
    xor     t0, a0, a1
    andi    t0, t0, 3
    bnez    t0, .Lmc_byte
    li      t0, 4
    bltu    a2, t0, .Lmc_byte
.Lmc_align4:
    andi    t0, a0, 3
    beqz    t0, .Lmc_word16
    lbu     t1, 0(a1)
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, -1
    bnez    a2, .Lmc_align4
    ret
.Lmc_word16:
    li      t0, 16
    bltu    a2, t0, .Lmc_tail4
.Lmc_w16_loop:
    lw      t1, 0(a1)
    lw      t2, 4(a1)
    lw      t3, 8(a1)
    lw      t4, 12(a1)
    sw      t1, 0(a0)
    sw      t2, 4(a0)
    sw      t3, 8(a0)
    sw      t4, 12(a0)
    addi    a0, a0, 16
    addi    a1, a1, 16
    addi    a2, a2, -16
    li      t0, 16
    bgeu    a2, t0, .Lmc_w16_loop
    j       .Lmc_tail4
.Lmc_byte:
    beqz    a2, .Lmc_done
.Lmc_byte_loop:
    lbu     t1, 0(a1)
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, -1
    bnez    a2, .Lmc_byte_loop
.Lmc_done:
    ret
    .size xuos_p4_pie_memcpy, .-xuos_p4_pie_memcpy

    .global xuos_p4_pie_dim_u8
    .type xuos_p4_pie_dim_u8, @function
/* void xuos_p4_pie_dim_u8(uint8_t *dst [a0], const uint8_t *src [a1], uint32_t bytes [a2], uint32_t mul256 [a3]) */
xuos_p4_pie_dim_u8:
    beqz    a2, .Ldim_done
    li      t0, 254
    blt     a3, t0, .Ldim_check
    tail    xuos_p4_pie_memcpy
.Ldim_check:
    blez    a3, .Ldim_scalar
    xor     t0, a0, a1
    andi    t0, t0, 15
    bnez    t0, .Ldim_scalar
    li      t0, 32
    bltu    a2, t0, .Ldim_scalar
.Ldim_align16:
    andi    t0, a0, 15
    beqz    t0, .Ldim_pie
    lbu     t1, 0(a1)
    mul     t1, t1, a3
    srli    t1, t1, 8
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, -1
    bnez    a2, .Ldim_align16
    ret
.Ldim_pie:
    srli    t0, a2, 4
    beqz    t0, .Ldim_scalar
    addi    sp, sp, -16
    sb      a3, 0(sp)
    mv      a4, sp
    esp.vldbc.8.ip q1, a4, 0
    addi    sp, sp, 16
    li      a4, 8
    esp.movx.w.sar a4
    esp.lp.setup 0, t0, .Ldim_pie_end
    esp.vld.128.ip q0, a1, 16
    esp.vmul.u8 q0, q0, q1
    esp.vst.128.ip q0, a0, 16
.Ldim_pie_end:
    andi    a2, a2, 15
    beqz    a2, .Ldim_done
.Ldim_scalar:
    lbu     t1, 0(a1)
    mul     t1, t1, a3
    srli    t1, t1, 8
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, -1
    bnez    a2, .Ldim_scalar
.Ldim_done:
    ret
    .size xuos_p4_pie_dim_u8, .-xuos_p4_pie_dim_u8

    .global xuos_p4_pie_lerp_u8
    .type xuos_p4_pie_lerp_u8, @function
/* void xuos_p4_pie_lerp_u8(uint8_t *dst [a0], const uint8_t *s0 [a1], const uint8_t *s1 [a2], uint32_t bytes [a3], uint32_t w0 [a4], uint32_t w1 [a5]) */
xuos_p4_pie_lerp_u8:
    beqz    a3, .Llerpu8_done
    li      t0, 255
    blez    a4, .Llerpu8_scalar
    bgt     a4, t0, .Llerpu8_scalar
    blez    a5, .Llerpu8_scalar
    bgt     a5, t0, .Llerpu8_scalar
    xor     t0, a0, a1
    xor     t1, a0, a2
    or      t0, t0, t1
    andi    t0, t0, 15
    bnez    t0, .Llerpu8_scalar
    li      t0, 32
    bltu    a3, t0, .Llerpu8_scalar
.Llerpu8_align16:
    andi    t0, a0, 15
    beqz    t0, .Llerpu8_pie
    lbu     t1, 0(a1)
    lbu     t2, 0(a2)
    mul     t1, t1, a4
    mul     t2, t2, a5
    add     t1, t1, t2
    srli    t1, t1, 8
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, 1
    addi    a3, a3, -1
    bnez    a3, .Llerpu8_align16
    ret
.Llerpu8_pie:
    srli    t0, a3, 4
    beqz    t0, .Llerpu8_scalar
    addi    sp, sp, -16
    sw      s0, 12(sp)
    sb      a4, 0(sp)
    sb      a5, 4(sp)
    mv      s0, sp
    esp.vldbc.8.ip q2, s0, 4
    esp.vldbc.8.ip q3, s0, 0
    li      s0, 8
    esp.movx.w.sar s0
    esp.lp.setup 0, t0, .Llerpu8_pie_end
    esp.vld.128.ip q0, a1, 16
    esp.vld.128.ip q1, a2, 16
    esp.vmul.u8 q0, q0, q2
    esp.vmul.u8 q1, q1, q3
    esp.vadd.u8 q0, q0, q1
    esp.vst.128.ip q0, a0, 16
.Llerpu8_pie_end:
    lw      s0, 12(sp)
    addi    sp, sp, 16
    andi    a3, a3, 15
    beqz    a3, .Llerpu8_done
.Llerpu8_scalar:
    lbu     t1, 0(a1)
    lbu     t2, 0(a2)
    mul     t1, t1, a4
    mul     t2, t2, a5
    add     t1, t1, t2
    srli    t1, t1, 8
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, 1
    addi    a3, a3, -1
    bnez    a3, .Llerpu8_scalar
.Llerpu8_done:
    ret
    .size xuos_p4_pie_lerp_u8, .-xuos_p4_pie_lerp_u8

/* Scalar RV32I-only libc memory/string primitives in IRAM (PIE regs untouched). */
    .global memcpy
    .type memcpy, @function
memcpy:
    mv      t5, a0
    beqz    a2, .Lmcpy_done
    or      t0, a0, a1
    andi    t0, t0, 3
    bnez    t0, .Lmcpy_byte
    li      t0, 16
    bltu    a2, t0, .Lmcpy_w4_chk
.Lmcpy_w16:
    lw      t1, 0(a1)
    lw      t2, 4(a1)
    lw      t3, 8(a1)
    lw      t4, 12(a1)
    sw      t1, 0(a0)
    sw      t2, 4(a0)
    sw      t3, 8(a0)
    sw      t4, 12(a0)
    addi    a0, a0, 16
    addi    a1, a1, 16
    addi    a2, a2, -16
    bgeu    a2, t0, .Lmcpy_w16
.Lmcpy_w4_chk:
    li      t0, 4
    bltu    a2, t0, .Lmcpy_byte
.Lmcpy_w4:
    lw      t1, 0(a1)
    sw      t1, 0(a0)
    addi    a0, a0, 4
    addi    a1, a1, 4
    addi    a2, a2, -4
    bgeu    a2, t0, .Lmcpy_w4
.Lmcpy_byte:
    beqz    a2, .Lmcpy_done
.Lmcpy_byte_loop:
    lbu     t1, 0(a1)
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, -1
    bnez    a2, .Lmcpy_byte_loop
.Lmcpy_done:
    mv      a0, t5
    ret
    .size memcpy, .-memcpy

    .global memset
    .type memset, @function
memset:
    mv      t5, a0
    beqz    a2, .Lmset_done
    andi    a1, a1, 0xFF
    li      t0, 4
    bltu    a2, t0, .Lmset_byte_loop
.Lmset_align4:
    andi    t0, a0, 3
    beqz    t0, .Lmset_word_prep
    sb      a1, 0(a0)
    addi    a0, a0, 1
    addi    a2, a2, -1
    bnez    a2, .Lmset_align4
    j       .Lmset_done
.Lmset_word_prep:
    slli    t0, a1, 8
    or      a1, a1, t0
    slli    t0, a1, 16
    or      a1, a1, t0
    li      t0, 16
    bltu    a2, t0, .Lmset_w4_chk
.Lmset_w16:
    sw      a1, 0(a0)
    sw      a1, 4(a0)
    sw      a1, 8(a0)
    sw      a1, 12(a0)
    addi    a0, a0, 16
    addi    a2, a2, -16
    bgeu    a2, t0, .Lmset_w16
.Lmset_w4_chk:
    li      t0, 4
    bltu    a2, t0, .Lmset_byte
.Lmset_w4:
    sw      a1, 0(a0)
    addi    a0, a0, 4
    addi    a2, a2, -4
    bgeu    a2, t0, .Lmset_w4
.Lmset_byte:
    beqz    a2, .Lmset_done
.Lmset_byte_loop:
    sb      a1, 0(a0)
    addi    a0, a0, 1
    addi    a2, a2, -1
    bnez    a2, .Lmset_byte_loop
.Lmset_done:
    mv      a0, t5
    ret
    .size memset, .-memset

    .global memcmp
    .type memcmp, @function
memcmp:
    beqz    a2, .Lmcmp_zero
.Lmcmp_loop:
    lbu     t0, 0(a0)
    lbu     t1, 0(a1)
    bne     t0, t1, .Lmcmp_diff
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, -1
    bnez    a2, .Lmcmp_loop
.Lmcmp_zero:
    li      a0, 0
    ret
.Lmcmp_diff:
    sub     a0, t0, t1
    ret
    .size memcmp, .-memcmp

    .global strlen
    .type strlen, @function
strlen:
    beqz    a0, .Lslen_zero
    mv      t0, a0
.Lslen_loop:
    lbu     t1, 0(t0)
    beqz    t1, .Lslen_done
    addi    t0, t0, 1
    j       .Lslen_loop
.Lslen_done:
    sub     a0, t0, a0
    ret
.Lslen_zero:
    li      a0, 0
    ret
    .size strlen, .-strlen

/*
 * void xuos_p4_scale_card_rgb888(const int32_t *req)
 * req layout (i32 words):
 *   0:  dst             4:  dst_stride_bytes   8:  src              12: src_stride_bytes
 *   16: dx0             20: dy0                24: dw               28: dh
 *   32: card_x          36: card_y             40: card_w           44: card_h
 *   48: src_x0          52: src_y0             56: src_w            60: src_h
 *   64: corner_lut      68: lut_stride         72: cr               76: round_mask
 *   80: alpha (0..255)
 */
    .global xuos_p4_scale_card_rgb888
    .type xuos_p4_scale_card_rgb888, @function
xuos_p4_scale_card_rgb888:
    beqz    a0, .Lsc_ret_fast
    lw      t0, 80(a0)          /* alpha */
    blez    t0, .Lsc_ret_fast
    lw      t1, 24(a0)          /* dw */
    blez    t1, .Lsc_ret_fast
    lw      t2, 28(a0)          /* dh */
    blez    t2, .Lsc_ret_fast
    lw      t3, 40(a0)          /* card_w */
    blez    t3, .Lsc_ret_fast
    lw      t4, 44(a0)          /* card_h */
    blez    t4, .Lsc_ret_fast
    lw      t5, 56(a0)          /* src_w */
    blez    t5, .Lsc_ret_fast
    lw      t6, 60(a0)          /* src_h */
    blez    t6, .Lsc_ret_fast

    addi    sp, sp, -128
    sw      s0, 0(sp)
    sw      s1, 4(sp)
    sw      s2, 8(sp)
    sw      s3, 12(sp)
    sw      s4, 16(sp)
    sw      s5, 20(sp)
    sw      s6, 24(sp)
    sw      s7, 28(sp)
    sw      s8, 32(sp)
    sw      s9, 36(sp)
    sw      s10, 40(sp)
    sw      s11, 44(sp)
    sw      ra, 48(sp)

    /* Clip [dx0, dx0+dw) to [card_x, card_x+card_w) */
    lw      s0, 16(a0)          /* dx0 */
    add     s1, s0, t1          /* dx1 = dx0 + dw */
    lw      s2, 32(a0)          /* card_x */
    add     s3, s2, t3          /* card_x + card_w */
    bge     s0, s2, 1f
    mv      s0, s2
1:
    ble     s1, s3, 2f
    mv      s1, s3
2:
    bge     s0, s1, .Lsc_done

    /* Clip [dy0, dy0+dh) to [card_y, card_y+card_h) */
    lw      s4, 20(a0)          /* dy0 */
    add     s5, s4, t2          /* dy1 = dy0 + dh */
    lw      s6, 36(a0)          /* card_y */
    add     s7, s6, t4          /* card_y + card_h */
    bge     s4, s6, 3f
    mv      s4, s6
3:
    ble     s5, s7, 4f
    mv      s5, s7
4:
    bge     s4, s5, .Lsc_done

    /* Store core geometry on stack */
    lw      t1, 0(a0)           /* dst */
    sw      t1, 52(sp)
    lw      t2, 4(a0)           /* dst_stride_bytes */
    sw      t2, 56(sp)
    lw      t1, 8(a0)           /* src */
    lw      t2, 48(a0)          /* src_x0 */
    slli    t3, t2, 1
    add     t3, t3, t2
    add     t1, t1, t3          /* src_base_roi = src + src_x0 * 3 */
    sw      t1, 60(sp)
    lw      t2, 12(a0)          /* src_stride_bytes */
    sw      t2, 64(sp)
    sw      s2, 68(sp)          /* card_x */
    sw      s6, 72(sp)          /* card_y */
    lw      t3, 40(a0)          /* card_w */
    sw      t3, 76(sp)
    sw      t4, 80(sp)          /* card_h */
    lw      t1, 52(a0)          /* src_y0 */
    sw      t1, 84(sp)
    sw      t6, 88(sp)          /* src_h */
    lw      t1, 64(a0)          /* corner_lut */
    sw      t1, 92(sp)
    lw      t2, 68(a0)          /* lut_stride */
    sw      t2, 96(sp)
    lw      t1, 72(a0)          /* cr */
    blez    t1, 5f
    srli    t2, t3, 1           /* card_w / 2 */
    ble     t1, t2, 6f
    mv      t1, t2
6:
    srli    t2, t4, 1           /* card_h / 2 */
    ble     t1, t2, 5f
    mv      t1, t2
5:
    sw      t1, 100(sp)         /* cr_eff */
    lw      t1, 76(a0)          /* round_mask */
    sw      t1, 104(sp)

    /* Compute x_step = (src_w << 16) / card_w and x_acc0 (save dy1 in 120(sp) before reusing s5!) */
    sw      s5, 120(sp)         /* save dy1 */
    slli    t1, t5, 16
    divu    s5, t1, t3          /* s5 = x_step */
    sub     t1, s0, s2          /* u_start = dx0 - card_x */
    sw      t1, 108(sp)         /* u_start */
    sub     t2, s1, s2          /* u_end = dx1 - card_x */
    sw      t2, 112(sp)         /* u_end */
    mul     t6, t1, t5          /* u_start * src_w */
    divu    a1, t6, t3          /* sx0 */
    remu    a2, t6, t3          /* rem0 */
    slli    a1, a1, 16
    slli    a2, a2, 16
    divu    a2, a2, t3
    add     a1, a1, a2
    sw      a1, 116(sp)         /* x_acc0 */

    /* Active loop registers */
    mv      s7, t0              /* s7 = alpha */
    li      t1, 255
    ble     s7, t1, 7f
    li      s7, 255
7:
    addi    s6, t5, -1          /* s6 = src_w_m1 */
    mv      s11, s0             /* dx0 saved in s11 temporarily */
    lw      t1, 52(sp)          /* dst */
    lw      t2, 56(sp)          /* dst_stride_bytes */
    mul     t3, s4, t2          /* dy0 * dst_stride */
    add     t1, t1, t3
    slli    t3, s11, 1
    add     t3, t3, s11
    add     s8, t1, t3          /* s8 = dst_row_base = dst + dy0*stride + dx0*3 */

    mv      s0, s4              /* s0 = py */
    lw      s1, 120(sp)         /* s1 = dy1 */

.Lsc_row_loop:
    bge     s0, s1, .Lsc_done

    /* sy = src_y0 + (v * src_h) / card_h */
    lw      t0, 72(sp)          /* card_y */
    sub     t0, s0, t0          /* v = py - card_y */
    lw      t1, 88(sp)          /* src_h */
    lw      t2, 80(sp)          /* card_h */
    mul     t1, t0, t1
    divu    t1, t1, t2
    lw      t3, 84(sp)          /* src_y0 */
    add     t1, t1, t3          /* sy */
    lw      t2, 64(sp)          /* src_stride_bytes */
    mul     t1, t1, t2
    lw      t3, 60(sp)          /* src_base_roi */
    add     s3, t3, t1          /* s3 = row_src */

    /* Row corner classification */
    lw      a3, 100(sp)         /* cr_eff */
    lw      a4, 92(sp)          /* corner_lut */
    lw      a5, 104(sp)         /* round_mask */
    li      s10, 0              /* lut_row_base = 0 */
    li      a6, 0               /* has_left = 0 */
    li      a7, 0               /* has_right = 0 */
    blez    a3, .Lsc_segments
    beqz    a4, .Lsc_segments
    beqz    a5, .Lsc_segments

    /* Check top band: v < cr_eff */
    bge     t0, a3, .Lsc_chk_bot
    andi    a6, a5, 1           /* TL */
    andi    a7, a5, 2           /* TR */
    or      t1, a6, a7
    beqz    t1, .Lsc_segments
    addi    t1, a3, -1
    sub     t1, t1, t0          /* dy_lut = cr_eff - 1 - v */
    lw      t2, 96(sp)          /* lut_stride */
    mul     t1, t1, t2
    add     s10, a4, t1
    j       .Lsc_segments

.Lsc_chk_bot:
    lw      t2, 80(sp)          /* card_h */
    sub     t2, t2, a3          /* card_h - cr_eff */
    blt     t0, t2, .Lsc_segments
    andi    a6, a5, 4           /* BL */
    andi    a7, a5, 8           /* BR */
    or      t1, a6, a7
    beqz    t1, .Lsc_segments
    sub     t1, t0, t2          /* dy_lut = v - (card_h - cr_eff) */
    lw      t2, 96(sp)          /* lut_stride */
    mul     t1, t1, t2
    add     s10, a4, t1

.Lsc_segments:
    lw      t0, 108(sp)         /* u_start */
    lw      t1, 112(sp)         /* u_end */
    mv      t2, t0              /* left_u_end = u_start */
    beqz    a6, .Lsc_no_left
    mv      t2, a3              /* cr_eff */
    bge     t2, t0, 1f
    mv      t2, t0
1:
    ble     t2, t1, .Lsc_no_left
    mv      t2, t1
.Lsc_no_left:
    mv      t3, t1              /* right_u_start = u_end */
    beqz    a7, .Lsc_no_right
    lw      t3, 76(sp)          /* card_w */
    sub     t3, t3, a3          /* card_w - cr_eff */
    bge     t3, t2, 2f
    mv      t3, t2
2:
    ble     t3, t1, .Lsc_no_right
    mv      t3, t1
.Lsc_no_right:
    /* Segments in pixels: left [t0..t2), mid [t2..t3), right [t3..t1) */
    mv      s2, s8              /* s2 = row_dst */
    lw      s4, 116(sp)         /* s4 = x_acc = x_acc0 */

    /* --- Left corner segment --- */
    sub     a1, t2, t0          /* n_left */
    blez    a1, .Lsc_mid_seg
    addi    t4, a3, -1
    sub     t4, t4, t0          /* ex0 = cr_eff - 1 - u_start */
    add     a2, s10, t4         /* lut_ptr */
    slli    t4, a1, 1
    add     t4, t4, a1
    add     s9, s2, t4          /* end_dst */
    li      s11, -1             /* lut_step = -1 */
    jal     ra, .Lsc_run_lut_span

.Lsc_mid_seg:
    sub     a1, t3, t2          /* n_mid */
    blez    a1, .Lsc_right_seg
    slli    t4, a1, 1
    add     t4, t4, a1
    add     s9, s2, t4          /* end_dst */
    li      t5, 255
    blt     s7, t5, .Lsc_mid_alpha

.Lsc_mid_opaque_loop:
    srli    t4, s4, 16
    bgeu    s6, t4, 1f
    mv      t4, s6
1:
    slli    t5, t4, 1
    add     t5, t5, t4
    add     t5, s3, t5
    lbu     a1, 0(t5)
    lbu     a2, 1(t5)
    lbu     t6, 2(t5)
    sb      a1, 0(s2)
    sb      a2, 1(s2)
    sb      t6, 2(s2)
    add     s4, s4, s5
    addi    s2, s2, 3
    bltu    s2, s9, .Lsc_mid_opaque_loop
    j       .Lsc_right_seg

.Lsc_mid_alpha:
    /* Preserve t1, t3, a3 across loop: use a1/a2/t4/t5/t6/a4/a5 carefully! */
    /* Wait: save right_u_start (t3), u_end (t1), cr_eff (a3) cleanly via stack or keep only t3! */
    /* Actually recomputing n_right = u_end - right_u_start only uses t1, t3 -> save t1, t3? Or simply don't clobber t1, t3! */
    /* Registers untouched in alpha loop: t0, t1, t2, t3, a3, a6, a7, s10. Let's use t4, t5, t6, a1, a2, a4, a5! */
.Lsc_mid_alpha_loop:
    srli    t4, s4, 16
    bgeu    s6, t4, 1f
    mv      t4, s6
1:
    slli    t5, t4, 1
    add     t5, t5, t4
    add     t5, s3, t5
    /* B */
    lbu     a1, 0(t5)
    lbu     a2, 0(s2)
    sub     a1, a1, a2
    mul     a1, a1, s7
    addi    a1, a1, 128
    srai    a1, a1, 8
    add     a1, a2, a1
    sb      a1, 0(s2)
    /* G */
    lbu     a1, 1(t5)
    lbu     a2, 1(s2)
    sub     a1, a1, a2
    mul     a1, a1, s7
    addi    a1, a1, 128
    srai    a1, a1, 8
    add     a1, a2, a1
    sb      a1, 1(s2)
    /* R */
    lbu     a1, 2(t5)
    lbu     a2, 2(s2)
    sub     a1, a1, a2
    mul     a1, a1, s7
    addi    a1, a1, 128
    srai    a1, a1, 8
    add     a1, a2, a1
    sb      a1, 2(s2)

    add     s4, s4, s5
    addi    s2, s2, 3
    bltu    s2, s9, .Lsc_mid_alpha_loop

.Lsc_right_seg:
    sub     a1, t1, t3          /* n_right */
    blez    a1, .Lsc_next_row
    lw      t4, 76(sp)          /* card_w */
    sub     t4, t4, a3          /* card_w - cr_eff */
    sub     t4, t3, t4          /* ex0 = right_u_start - (card_w - cr_eff) */
    add     a2, s10, t4         /* lut_ptr */
    slli    t4, a1, 1
    add     t4, t4, a1
    add     s9, s2, t4          /* end_dst */
    li      s11, 1              /* lut_step = +1 */
    jal     ra, .Lsc_run_lut_span

.Lsc_next_row:
    lw      t0, 56(sp)          /* dst_stride_bytes */
    add     s8, s8, t0
    addi    s0, s0, 1
    j       .Lsc_row_loop

/*
 * Helper: render [s2 .. s9) using LUT at a2 stepping by s11.
 * Must NOT clobber t1, t3, a3, s0, s1, s3, s5, s6, s7, s8, s10.
 * Updates s2 -> s9, s4 (x_acc).
 */
.Lsc_run_lut_span:
.Lsc_lut_loop:
    lbu     a4, 0(a2)           /* c_lut = 0..255 */
    beqz    a4, .Lsc_lut_skip
    li      t5, 255
    bne     a4, t5, .Lsc_lut_calc_a
    blt     s7, t5, .Lsc_lut_use_alpha
    /* c_lut == 255 && alpha == 255 -> opaque copy */
    srli    t4, s4, 16
    bgeu    s6, t4, 1f
    mv      t4, s6
1:
    slli    t5, t4, 1
    add     t5, t5, t4
    add     t5, s3, t5
    lbu     a1, 0(t5)
    lbu     a5, 1(t5)
    lbu     t6, 2(t5)
    sb      a1, 0(s2)
    sb      a5, 1(s2)
    sb      t6, 2(s2)
    j       .Lsc_lut_skip

.Lsc_lut_use_alpha:
    mv      a4, s7
    j       .Lsc_lut_blend

.Lsc_lut_calc_a:
    bge     s7, t5, .Lsc_lut_blend
    mul     a4, a4, s7
    addi    a4, a4, 128
    srli    a4, a4, 8
    beqz    a4, .Lsc_lut_skip

.Lsc_lut_blend:
    srli    t4, s4, 16
    bgeu    s6, t4, 1f
    mv      t4, s6
1:
    slli    t5, t4, 1
    add     t5, t5, t4
    add     t5, s3, t5
    /* B */
    lbu     a1, 0(t5)
    lbu     a5, 0(s2)
    sub     a1, a1, a5
    mul     a1, a1, a4
    addi    a1, a1, 128
    srai    a1, a1, 8
    add     a1, a5, a1
    sb      a1, 0(s2)
    /* G */
    lbu     a1, 1(t5)
    lbu     a5, 1(s2)
    sub     a1, a1, a5
    mul     a1, a1, a4
    addi    a1, a1, 128
    srai    a1, a1, 8
    add     a1, a5, a1
    sb      a1, 1(s2)
    /* R */
    lbu     a1, 2(t5)
    lbu     a5, 2(s2)
    sub     a1, a1, a5
    mul     a1, a1, a4
    addi    a1, a1, 128
    srai    a1, a1, 8
    add     a1, a5, a1
    sb      a1, 2(s2)

.Lsc_lut_skip:
    add     a2, a2, s11
    add     s4, s4, s5
    addi    s2, s2, 3
    bltu    s2, s9, .Lsc_lut_loop
    ret

.Lsc_done:
    lw      s0, 0(sp)
    lw      s1, 4(sp)
    lw      s2, 8(sp)
    lw      s3, 12(sp)
    lw      s4, 16(sp)
    lw      s5, 20(sp)
    lw      s6, 24(sp)
    lw      s7, 28(sp)
    lw      s8, 32(sp)
    lw      s9, 36(sp)
    lw      s10, 40(sp)
    lw      s11, 44(sp)
    lw      ra, 48(sp)
    addi    sp, sp, 128
.Lsc_ret_fast:
    ret
    .size xuos_p4_scale_card_rgb888, .-xuos_p4_scale_card_rgb888
