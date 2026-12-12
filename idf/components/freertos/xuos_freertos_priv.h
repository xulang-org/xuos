#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/freertos_debug.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_private/crosscore_int.h"
#include "xuos_kernel.h"

#define XUOS_MAX_TASKS 64U

#define XUOS_ALLOC_DYNAMIC_BOTH  0x00U
#define XUOS_ALLOC_STATIC_BOTH   0x01U
#define XUOS_ALLOC_STATIC_STACK  0x02U
#define XUOS_ALLOC_FLAG_DELETED  0x80U

typedef struct {
    StaticTask_t base;
} xuos_tcb_t;

_Static_assert(sizeof(xuos_tcb_t) == sizeof(StaticTask_t), "xuos_tcb_t must match StaticTask_t");
_Static_assert(offsetof(StaticTask_t, pxDummy1) == 0, "pxTopOfStack must be at offset 0 for portasm.S");

static inline uint32_t xuos_tcb_tid(const StaticTask_t *tcb)
{
    return tcb ? (uint32_t)(uintptr_t)tcb->xDummy3[0].pvDummy3[0] : 0U;
}

static inline void xuos_tcb_set_tid(StaticTask_t *tcb, uint32_t tid)
{
    tcb->xDummy3[0].pvDummy3[0] = (void *)(uintptr_t)tid;
}

static inline void xuos_map_prio(UBaseType_t prio, uint8_t *out_band, uint8_t *out_sub)
{
    if (prio >= configMAX_PRIORITIES) {
        prio = configMAX_PRIORITIES - 1U;
    }
    uint8_t band = (prio == 0U) ? XUOS_PRIO_BG
                 : (prio < 5U) ? XUOS_PRIO_UTIL
                 : (prio < 15U) ? XUOS_PRIO_NORM
                 : XUOS_PRIO_UI;
    *out_band = band;
    *out_sub = (uint8_t)prio;
}

extern portMUX_TYPE g_xuos_sched_lock;

uint32_t xuos_alloc_wait_tag(void);
void xuos_wait_block_current(uint32_t wait_tag, TickType_t xTicksToWait);
BaseType_t xuos_wait_wake(uint32_t wait_tag, bool wake_all, BaseType_t *pxHigherPriorityTaskWoken, bool from_isr);
BaseType_t xuos_unblock_tcb(StaticTask_t *tcb, BaseType_t *pxHigherPriorityTaskWoken, bool from_isr);
void xuos_yield_if_running(void);
uint64_t xuos_get_tick_u64(void);
BaseType_t xuos_scheduler_is_suspended_on_core(BaseType_t core_id);
StaticTask_t *xuos_tcb_for_tid(uint32_t tid);
