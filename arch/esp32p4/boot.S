    .section .iram.boot,"ax",@progbits
    .global _start
    .type _start, @function
    .global _xuos_cpu1_start
    .type _xuos_cpu1_start, @function
    .global _xuos_trap_entry
    .type _xuos_trap_entry, @function
    .global _xuos_mtvt_table
    .global xuos_p4_enter_first_task
    .type xuos_p4_enter_first_task, @function
    .global xuos_p4_ecall
    .type xuos_p4_ecall, @function
    .global xuos_p4_capture_state
    .type xuos_p4_capture_state, @function

    .equ FRAME_SIZE, 304

    .balign 64
_start:
    csrci mstatus, 8
    csrw mie, zero
    li t0, 0x2000
    csrs mstatus, t0
    li t0, 1
    csrw 0x7f1, t0   /* CSR_HWLP_STATE_REG = Initial */
    csrw 0x7f2, t0   /* CSR_PIE_STATE_REG  = Initial */
    li t0, 0x1030    /* MHCR_RS (1<<4) | MHCR_BFE (1<<5) | MHCR_BTB (1<<12) */
    csrs 0x7c1, t0   /* CSR_MHCR */
    la sp, __cpu0_boot_stack_top
    .option push
    .option norelax
    la gp, __global_pointer$
    .option pop
    la t0, _xuos_trap_entry
    ori t0, t0, 3
    csrw mtvec, t0
    la t0, __bss_start
    la t1, __bss_end
.Lzero:
    bgeu t0, t1, .Lenter
    sw zero, 0(t0)
    addi t0, t0, 4
    j .Lzero
.Lenter:
    call xuos_p4_boot
.Lhalt0:
    wfi
    j .Lhalt0
    .size _start, . - _start

    .balign 64
_xuos_cpu1_start:
    csrci mstatus, 8
    csrw mie, zero
    li t0, 0x2000
    csrs mstatus, t0
    li t0, 1
    csrw 0x7f1, t0   /* CSR_HWLP_STATE_REG = Initial */
    csrw 0x7f2, t0   /* CSR_PIE_STATE_REG  = Initial */
    li t0, 0x1030    /* MHCR_RS (1<<4) | MHCR_BFE (1<<5) | MHCR_BTB (1<<12) */
    csrs 0x7c1, t0   /* CSR_MHCR */
    .option push
    .option norelax
    la gp, __global_pointer$
    .option pop
    la sp, __cpu1_boot_stack_top
    la t0, _xuos_trap_entry
    ori t0, t0, 3
    csrw mtvec, t0
    call xuos_p4_boot_cpu1
.Lhalt1:
    wfi
    j .Lhalt1
    .size _xuos_cpu1_start, . - _xuos_cpu1_start

    .balign 64
_xuos_trap_entry:
    addi sp, sp, -FRAME_SIZE
    sw ra, 0(sp)
    sw gp, 4(sp)
    sw tp, 8(sp)
    sw t0, 12(sp)
    sw t1, 16(sp)
    sw t2, 20(sp)
    sw s0, 24(sp)
    sw s1, 28(sp)
    sw a0, 32(sp)
    sw a1, 36(sp)
    sw a2, 40(sp)
    sw a3, 44(sp)
    sw a4, 48(sp)
    sw a5, 52(sp)
    sw a6, 56(sp)
    sw a7, 60(sp)
    sw s2, 64(sp)
    sw s3, 68(sp)
    sw s4, 72(sp)
    sw s5, 76(sp)
    sw s6, 80(sp)
    sw s7, 84(sp)
    sw s8, 88(sp)
    sw s9, 92(sp)
    sw s10, 96(sp)
    sw s11, 100(sp)
    sw t3, 104(sp)
    sw t4, 108(sp)
    sw t5, 112(sp)
    sw t6, 116(sp)
    csrr t0, mepc
    sw t0, 120(sp)
    csrr t0, mstatus
    sw t0, 124(sp)

    li t0, 0x2000
    csrs mstatus, t0
    fsw f0, 128(sp)
    fsw f1, 132(sp)
    fsw f2, 136(sp)
    fsw f3, 140(sp)
    fsw f4, 144(sp)
    fsw f5, 148(sp)
    fsw f6, 152(sp)
    fsw f7, 156(sp)
    fsw f8, 160(sp)
    fsw f9, 164(sp)
    fsw f10, 168(sp)
    fsw f11, 172(sp)
    fsw f12, 176(sp)
    fsw f13, 180(sp)
    fsw f14, 184(sp)
    fsw f15, 188(sp)
    fsw f16, 192(sp)
    fsw f17, 196(sp)
    fsw f18, 200(sp)
    fsw f19, 204(sp)
    fsw f20, 208(sp)
    fsw f21, 212(sp)
    fsw f22, 216(sp)
    fsw f23, 220(sp)
    fsw f24, 224(sp)
    fsw f25, 228(sp)
    fsw f26, 232(sp)
    fsw f27, 236(sp)
    fsw f28, 240(sp)
    fsw f29, 244(sp)
    fsw f30, 248(sp)
    fsw f31, 252(sp)
    frcsr t0
    sw t0, 256(sp)

    csrr t0, 0x7f1
    sw t0, 260(sp)
    andi t1, t0, 3
    beqz t1, .Lhwlp_save_done
    csrr t1, 0x7c6
    sw t1, 264(sp)
    csrr t1, 0x7c7
    sw t1, 268(sp)
    csrr t1, 0x7c8
    sw t1, 272(sp)
    csrr t1, 0x7c9
    sw t1, 276(sp)
    csrr t1, 0x7ca
    sw t1, 280(sp)
    csrr t1, 0x7cb
    sw t1, 284(sp)
    csrw 0x7f1, zero
.Lhwlp_save_done:

    csrr a0, mhartid
    csrr a1, mcause
    mv a2, sp
    beqz a0, .Lisr_cpu0
    la sp, __isr_stack_top_cpu1
    j .Lisr_call
.Lisr_cpu0:
    la sp, __isr_stack_top_cpu0
.Lisr_call:
    .option push
    .option norelax
    la gp, __global_pointer$
    .option pop
    call xuos_p4_trap_dispatch
    mv sp, a0

.Lrestore_frame:
    li t0, 0x2000
    csrs mstatus, t0
    lw t0, 256(sp)
    fscsr t0
    flw f0, 128(sp)
    flw f1, 132(sp)
    flw f2, 136(sp)
    flw f3, 140(sp)
    flw f4, 144(sp)
    flw f5, 148(sp)
    flw f6, 152(sp)
    flw f7, 156(sp)
    flw f8, 160(sp)
    flw f9, 164(sp)
    flw f10, 168(sp)
    flw f11, 172(sp)
    flw f12, 176(sp)
    flw f13, 180(sp)
    flw f14, 184(sp)
    flw f15, 188(sp)
    flw f16, 192(sp)
    flw f17, 196(sp)
    flw f18, 200(sp)
    flw f19, 204(sp)
    flw f20, 208(sp)
    flw f21, 212(sp)
    flw f22, 216(sp)
    flw f23, 220(sp)
    flw f24, 224(sp)
    flw f25, 228(sp)
    flw f26, 232(sp)
    flw f27, 236(sp)
    flw f28, 240(sp)
    flw f29, 244(sp)
    flw f30, 248(sp)
    flw f31, 252(sp)

    lw t0, 260(sp)
    andi t1, t0, 3
    beqz t1, .Lhwlp_restore_off
    li t1, 1
    csrw 0x7f1, t1
    lw t1, 264(sp)
    csrw 0x7c6, t1
    lw t1, 268(sp)
    csrw 0x7c7, t1
    lw t1, 272(sp)
    csrw 0x7c8, t1
    lw t1, 276(sp)
    csrw 0x7c9, t1
    lw t1, 280(sp)
    csrw 0x7ca, t1
    lw t1, 284(sp)
    csrw 0x7cb, t1
    csrw 0x7f1, t0
    j .Lhwlp_restore_done
.Lhwlp_restore_off:
    csrw 0x7f1, zero
.Lhwlp_restore_done:

    lw t0, 124(sp)
    csrw mstatus, t0
    lw t0, 120(sp)
    csrw mepc, t0

    lw ra, 0(sp)
    lw gp, 4(sp)
    lw tp, 8(sp)
    lw t0, 12(sp)
    lw t1, 16(sp)
    lw t2, 20(sp)
    lw s0, 24(sp)
    lw s1, 28(sp)
    lw a0, 32(sp)
    lw a1, 36(sp)
    lw a2, 40(sp)
    lw a3, 44(sp)
    lw a4, 48(sp)
    lw a5, 52(sp)
    lw a6, 56(sp)
    lw a7, 60(sp)
    lw s2, 64(sp)
    lw s3, 68(sp)
    lw s4, 72(sp)
    lw s5, 76(sp)
    lw s6, 80(sp)
    lw s7, 84(sp)
    lw s8, 88(sp)
    lw s9, 92(sp)
    lw s10, 96(sp)
    lw s11, 100(sp)
    lw t3, 104(sp)
    lw t4, 108(sp)
    lw t5, 112(sp)
    lw t6, 116(sp)
    addi sp, sp, FRAME_SIZE
    mret
    .size _xuos_trap_entry, . - _xuos_trap_entry

xuos_p4_enter_first_task:
    mv sp, a0
    j .Lrestore_frame
    .size xuos_p4_enter_first_task, . - xuos_p4_enter_first_task

xuos_p4_ecall:
    mv a7, a0
    mv a0, a1
    mv a1, a2
    ecall
    ret
    .size xuos_p4_ecall, . - xuos_p4_ecall

xuos_p4_capture_state:
    mv a0, s11
    ret
    .size xuos_p4_capture_state, . - xuos_p4_capture_state

    .global xuos_p4_fence_rw
    .type xuos_p4_fence_rw, @function
xuos_p4_fence_rw:
    fence rw, rw
    ret
    .size xuos_p4_fence_rw, . - xuos_p4_fence_rw

    .global xuos_p4_fence_i
    .type xuos_p4_fence_i, @function
xuos_p4_fence_i:
    fence.i
    ret
    .size xuos_p4_fence_i, . - xuos_p4_fence_i

    .global xuos_p4_fence_iorw
    .type xuos_p4_fence_iorw, @function
xuos_p4_fence_iorw:
    fence iorw, iorw
    ret
    .size xuos_p4_fence_iorw, . - xuos_p4_fence_iorw

    .global xuos_p4_clic_lock_sched
    .type xuos_p4_clic_lock_sched, @function
xuos_p4_clic_lock_sched:
    csrr a0, 0x347
    li t0, 0x5f
    bgeu a0, t0, 1f
    csrw 0x347, t0
1:
    ret
    .size xuos_p4_clic_lock_sched, . - xuos_p4_clic_lock_sched

    .global xuos_p4_clic_lock_usb
    .type xuos_p4_clic_lock_usb, @function
xuos_p4_clic_lock_usb:
    csrr a0, 0x347
    li t0, 0x9f
    bgeu a0, t0, 1f
    csrw 0x347, t0
1:
    ret
    .size xuos_p4_clic_lock_usb, . - xuos_p4_clic_lock_usb

    .global xuos_p4_clic_unlock_sched
    .type xuos_p4_clic_unlock_sched, @function
xuos_p4_clic_unlock_sched:
    csrw 0x347, a0
    ret
    .size xuos_p4_clic_unlock_sched, . - xuos_p4_clic_unlock_sched

    .global xuos_p4_cpu_id
    .type xuos_p4_cpu_id, @function
xuos_p4_cpu_id:
    csrr a0, mhartid
    ret
    .size xuos_p4_cpu_id, . - xuos_p4_cpu_id

    .global xuos_p4_caller_pc
    .type xuos_p4_caller_pc, @function
xuos_p4_caller_pc:
    lw a0, 12(sp)
    ret
    .size xuos_p4_caller_pc, . - xuos_p4_caller_pc

    .global xuos_p4_tramp_pc
    .type xuos_p4_tramp_pc, @function
xuos_p4_tramp_pc:
    mv a0, ra
    ret
    .size xuos_p4_tramp_pc, . - xuos_p4_tramp_pc

    .global xuos_p4_atomic_swap
    .type xuos_p4_atomic_swap, @function
xuos_p4_atomic_swap:
    amoswap.w.aqrl a0, a1, (a0)
    ret
    .size xuos_p4_atomic_swap, . - xuos_p4_atomic_swap

    .global xuos_p4_sys_us
    .type xuos_p4_sys_us, @function
xuos_p4_sys_us:
    li t0, 0x500E2000
    li t1, 0x40000000
    sw t1, 4(t0)
    li t2, 0x20000000
1:
    lw t1, 4(t0)
    and t1, t1, t2
    beqz t1, 1b
    lw t1, 0x40(t0)
    lw t3, 0x44(t0)
    lw t2, 0x40(t0)
    li t4, 0xFFFFF
    and t1, t1, t4
    and t2, t2, t4
    beq t1, t2, 2f
    lw t3, 0x44(t0)
2:
    slli t1, t2, 28
    srli t3, t3, 4
    or a0, t1, t3
    li t4, 0x7FFFFFFF
    and a0, a0, t4
    ret
    .size xuos_p4_sys_us, . - xuos_p4_sys_us

    .global xuos_p4_sys_ms
    .type xuos_p4_sys_ms, @function
xuos_p4_sys_ms:
    li t0, 0x500E2000
    li t1, 0x40000000
    sw t1, 4(t0)
    li t2, 0x20000000
1:
    lw t1, 4(t0)
    and t1, t1, t2
    beqz t1, 1b
    lw t1, 0x40(t0)
    lw t3, 0x44(t0)
    lw t2, 0x40(t0)
    li t4, 0xFFFFF
    and t1, t1, t4
    and t2, t2, t4
    beq t1, t2, 2f
    lw t3, 0x44(t0)
2:
    slli t0, t2, 28
    srli t3, t3, 4
    or t0, t0, t3
    srli t1, t2, 4
    li t2, 1000
    li t3, 296
    mul t3, t1, t3
    divu t4, t3, t2
    remu t3, t3, t2
    divu t5, t0, t2
    remu t0, t0, t2
    add t0, t0, t3
    divu t0, t0, t2
    li t3, 4294967
    mul t1, t1, t3
    add a0, t1, t4
    add a0, a0, t5
    add a0, a0, t0
    li t3, 0x7FFFFFFF
    and a0, a0, t3
    ret
    .size xuos_p4_sys_ms, . - xuos_p4_sys_ms

    .global xuos_p4_sys_15m
    .type xuos_p4_sys_15m, @function
xuos_p4_sys_15m:
    li t0, 0x500E2000
    li t1, 0x40000000
    sw t1, 4(t0)
    li t2, 0x20000000
1:
    lw t1, 4(t0)
    and t1, t1, t2
    beqz t1, 1b
    lw t1, 0x40(t0)
    lw t3, 0x44(t0)
    lw t2, 0x40(t0)
    li t4, 0xFFFFF
    and t1, t1, t4
    and t2, t2, t4
    beq t1, t2, 2f
    lw t3, 0x44(t0)
2:
    slli t1, t2, 28
    srli t4, t3, 4
    or t1, t1, t4
    sub a0, t3, t1
    ret
    .size xuos_p4_sys_15m, . - xuos_p4_sys_15m

    .global xuos_p4_cycle_low
    .type xuos_p4_cycle_low, @function
xuos_p4_cycle_low:
    rdcycle a0
    ret
    .size xuos_p4_cycle_low, . - xuos_p4_cycle_low

    .global xuos_p4_cycle_high
    .type xuos_p4_cycle_high, @function
xuos_p4_cycle_high:
    rdcycleh a0
    ret
    .size xuos_p4_cycle_high, . - xuos_p4_cycle_high

    .global xuos_p4_wfi
    .type xuos_p4_wfi, @function
xuos_p4_wfi:
    wfi
    ret
    .size xuos_p4_wfi, . - xuos_p4_wfi

    .global xuos_p4_read_mtval
    .type xuos_p4_read_mtval, @function
xuos_p4_read_mtval:
    csrr a0, mtval
    ret
    .size xuos_p4_read_mtval, . - xuos_p4_read_mtval

    .global xuos_p4_clic_set_vecs
    .type xuos_p4_clic_set_vecs, @function
xuos_p4_clic_set_vecs:
    csrw mtvec, a0
    csrw 0x307, a1
    ret
    .size xuos_p4_clic_set_vecs, . - xuos_p4_clic_set_vecs

    .global xuos_p4_task_return_trampoline
    .type xuos_p4_task_return_trampoline, @function
xuos_p4_task_return_trampoline:
    li a7, 3
    li a0, 0
    li a1, 0
    ecall
1:
    wfi
    j 1b
    .size xuos_p4_task_return_trampoline, . - xuos_p4_task_return_trampoline

    .global xuos_p4_sym_addr
    .type xuos_p4_sym_addr, @function
xuos_p4_sym_addr:
    beqz a0, .Lsym_gp
    li t0, 1
    beq a0, t0, .Lsym_cpu1
    li t0, 2
    beq a0, t0, .Lsym_trap
    li t0, 3
    beq a0, t0, .Lsym_mtvt
    li t0, 4
    beq a0, t0, .Lsym_tramp
    li t0, 5
    beq a0, t0, .Lsym_trap_disp
    li a0, 0
    ret
.Lsym_gp:
    .option push
    .option norelax
    la a0, __global_pointer$
    .option pop
    ret
.Lsym_cpu1:
    la a0, _xuos_cpu1_start
    ret
.Lsym_trap:
    la a0, _xuos_trap_entry
    ret
.Lsym_mtvt:
    la a0, _xuos_mtvt_table
    ret
.Lsym_tramp:
    la a0, xuos_p4_task_return_trampoline
    ret
.Lsym_trap_disp:
    la a0, xuos_p4_trap_dispatch
    ret
    .size xuos_p4_sym_addr, . - xuos_p4_sym_addr

    .balign 64
_xuos_mtvt_table:
    .rept 48
    .word _xuos_trap_entry
    .endr
    .size _xuos_mtvt_table, . - _xuos_mtvt_table

    .section .text.xuos_board_hooks,"ax",@progbits
    .balign 4

    .weak xuos_board_preinit
    .type xuos_board_preinit, @function
xuos_board_preinit:
    li a0, 0
    ret
    .size xuos_board_preinit, . - xuos_board_preinit

    .weak xuos_board_init
    .type xuos_board_init, @function
xuos_board_init:
    li a0, 0
    ret
    .size xuos_board_init, . - xuos_board_init

    .weak xuos_board_cast_imports
    .type xuos_board_cast_imports, @function
xuos_board_cast_imports:
    li a0, 0
    ret
    .size xuos_board_cast_imports, . - xuos_board_cast_imports

    .weak zb_host_audio_toggle_mute
    .type zb_host_audio_toggle_mute, @function
zb_host_audio_toggle_mute:
    li a0, 0
    ret
    .size zb_host_audio_toggle_mute, . - zb_host_audio_toggle_mute

    .weak zb_host_audio_cycle_route
    .type zb_host_audio_cycle_route, @function
zb_host_audio_cycle_route:
    li a0, 0
    ret
    .size zb_host_audio_cycle_route, . - zb_host_audio_cycle_route

    .weak zb_host_broadcast_stop
    .type zb_host_broadcast_stop, @function
zb_host_broadcast_stop:
    li a0, 0
    ret
    .size zb_host_broadcast_stop, . - zb_host_broadcast_stop

    .weak zb_host_broadcast_resume
    .type zb_host_broadcast_resume, @function
zb_host_broadcast_resume:
    li a0, 0
    ret
    .size zb_host_broadcast_resume, . - zb_host_broadcast_resume

    .weak zb_host_set_board_visible
    .type zb_host_set_board_visible, @function
zb_host_set_board_visible:
    li a0, 0
    ret
    .size zb_host_set_board_visible, . - zb_host_set_board_visible

    .global xuos_p4_call_fn0
    .type xuos_p4_call_fn0, @function
xuos_p4_call_fn0:
    beqz a0, 1f
    mv t0, a0
    li a0, 0
    jr t0
1:
    li a0, 0
    ret
    .size xuos_p4_call_fn0, . - xuos_p4_call_fn0

    .global xuos_p4_call_fn1
    .type xuos_p4_call_fn1, @function
xuos_p4_call_fn1:
    beqz a0, 1f
    mv t0, a0
    mv a0, a1
    jr t0
1:
    li a0, 0
    ret
    .size xuos_p4_call_fn1, . - xuos_p4_call_fn1

    .global xuos_p4_call_fn2
    .type xuos_p4_call_fn2, @function
xuos_p4_call_fn2:
    beqz a0, 1f
    mv t0, a0
    mv a0, a1
    mv a1, a2
    jr t0
1:
    li a0, 0
    ret
    .size xuos_p4_call_fn2, . - xuos_p4_call_fn2

    .global xuos_p4_call_fn4
    .type xuos_p4_call_fn4, @function
xuos_p4_call_fn4:
    beqz a0, 1f
    mv t0, a0
    mv a0, a1
    mv a1, a2
    mv a2, a3
    mv a3, a4
    jr t0
1:
    li a0, 0
    ret
    .size xuos_p4_call_fn4, . - xuos_p4_call_fn4

    .global xuos_p4_call_fn5
    .type xuos_p4_call_fn5, @function
xuos_p4_call_fn5:
    beqz a0, 1f
    mv t0, a0
    mv a0, a1
    mv a1, a2
    mv a2, a3
    mv a3, a4
    mv a4, a5
    jr t0
1:
    li a0, 0
    ret
    .size xuos_p4_call_fn5, . - xuos_p4_call_fn5

    .global xuos_p4_call_fn6_req
    .type xuos_p4_call_fn6_req, @function
xuos_p4_call_fn6_req:
    beqz a0, 1f
    mv t0, a0
    mv t1, a1
    lw a0, 0(t1)
    lw a1, 4(t1)
    lw a2, 8(t1)
    lw a3, 12(t1)
    lw a4, 16(t1)
    lw a5, 20(t1)
    jr t0
1:
    li a0, 0
    ret
    .size xuos_p4_call_fn6_req, . - xuos_p4_call_fn6_req

    .section .rodata_desc,"a",@progbits
    .balign 4
    .global esp_app_desc
    .type esp_app_desc, @object
esp_app_desc:
    .word 0xabcd5432                /* 0x00: ESP_APP_DESC_MAGIC_WORD */
    .zero 12                        /* 0x04..0x0f: secure_version + reserv1[2] */
    .ascii "embedded-smp-preempt"   /* 0x10..0x23 (20 bytes) */
    .zero 12                        /* 0x24..0x2f (pad to 32 bytes) */
    .ascii "xuos-esp32p4"           /* 0x30..0x3b (12 bytes) */
    .zero 20                        /* 0x3c..0x4f (pad to 32 bytes) */
    .zero 96                        /* 0x50..0xaf: time, date, idf_ver, app_elf_sha256[32] */
    .half 0x0000                    /* 0xb0: min_efuse_blk_rev_full */
    .half 0xffff                    /* 0xb2: max_efuse_blk_rev_full */
    .byte 16                        /* 0xb4: mmu_page_size */
    .byte 2                         /* 0xb5: spi_flash_mode (DIO) */
    .byte 0, 0                      /* 0xb6..0xb7 */
    .zero 72                        /* 0xb8..0xff (total = 256 bytes) */
    .size esp_app_desc, . - esp_app_desc
