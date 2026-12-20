#include "sdkconfig.h"
#include "soc/soc_caps.h"

#ifndef SOC_CPU_CORES_NUM
#error "SOC_CPU_CORES_NUM not defined"
#endif

#if CONFIG_ESP_SYSTEM_HW_STACK_GUARD
#include "esp_private/hw_stack_guard.h"
#endif

    .section .iram1.text, "ax"
    .align 2
    .global xuos_k_call_on_stack
    .type xuos_k_call_on_stack, @function

/*
 * int xuos_k_call_on_stack(int args_ptr, uintptr_t kstack_bot, uintptr_t kstack_top)
 *   a0 = args_ptr
 *   a1 = kstack_bot (16-byte aligned)
 *   a2 = kstack_top (16-byte aligned)
 */
xuos_k_call_on_stack:
    bltu    sp, a1, .Lkstack_switch
    bgtu    sp, a2, .Lkstack_switch
    tail    _rom_cb_xu_main_xuos_k_dispatch

.Lkstack_switch:
    csrrci  t0, mstatus, 8

#if CONFIG_ESP_SYSTEM_HW_STACK_GUARD
    ESP_HW_STACK_GUARD_MONITOR_QUERY_CUR_CORE t1, t2
    ESP_HW_STACK_GUARD_MONITOR_STOP_CUR_CORE t1, t6
    ESP_HW_STACK_GUARD_GET_BOUNDS_CUR_CORE t1, t3, t4
    fence   iorw, iorw
#else
    li      t2, 0
    li      t3, 0
    li      t4, 0
#endif

    mv      t5, sp
    addi    sp, a2, -48
    sw      ra, 0(sp)
    sw      t5, 4(sp)
    sw      t0, 8(sp)
    sw      t2, 12(sp)
    sw      t3, 16(sp)
    sw      t4, 20(sp)

#if CONFIG_ESP_SYSTEM_HW_STACK_GUARD
    ESP_HW_STACK_GUARD_SET_BOUNDS_CUR_CORE t1, a1, a2
    ESP_HW_STACK_GUARD_MONITOR_QUERY_CUR_CORE t1, t6
    fence   iorw, iorw
    beqz    t2, .Lkstack_skip_start_enter
    ESP_HW_STACK_GUARD_MONITOR_START_CUR_CORE t1, t6
.Lkstack_skip_start_enter:
#endif

    call    _rom_cb_xu_main_xuos_k_dispatch

    lw      ra, 0(sp)
    lw      t5, 4(sp)
    lw      t0, 8(sp)
    lw      t2, 12(sp)
    lw      t3, 16(sp)
    lw      t4, 20(sp)

#if CONFIG_ESP_SYSTEM_HW_STACK_GUARD
    ESP_HW_STACK_GUARD_MONITOR_STOP_CUR_CORE t1, t6
    ESP_HW_STACK_GUARD_MONITOR_QUERY_CUR_CORE t1, t6
    fence   iorw, iorw
#endif

    mv      sp, t5

#if CONFIG_ESP_SYSTEM_HW_STACK_GUARD
    ESP_HW_STACK_GUARD_SET_BOUNDS_CUR_CORE t1, t3, t4
    ESP_HW_STACK_GUARD_MONITOR_QUERY_CUR_CORE t1, t6
    fence   iorw, iorw
    beqz    t2, .Lkstack_skip_start_exit
    ESP_HW_STACK_GUARD_MONITOR_START_CUR_CORE t1, t6
.Lkstack_skip_start_exit:
    fence   iorw, iorw
#endif

    andi    t0, t0, 8
    beqz    t0, .Lkstack_mie_done
    csrsi   mstatus, 8
.Lkstack_mie_done:
    ret
    .size xuos_k_call_on_stack, .-xuos_k_call_on_stack
