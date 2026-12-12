#include "xuos_freertos_priv.h"
#include "esp_rom_sys.h"
#include "esp_freertos_hooks.h"

#define XUOS_NOTIFY_NOT_WAITING 0U
#define XUOS_NOTIFY_WAITING     1U
#define XUOS_NOTIFY_RECEIVED    2U

#define XUOS_WAIT_TAG_BASE      0x1000U
#define XUOS_NOTIFY_WAIT_TAG(tid) (0x80000000U | (uint32_t)(tid))

StaticTask_t * volatile pxCurrentTCBs[configNUMBER_OF_CORES] = { NULL };
portMUX_TYPE g_xuos_sched_lock = portMUX_INITIALIZER_UNLOCKED;

static StaticTask_t *s_tcb_slots[XUOS_MAX_TASKS];
static StaticTask_t *s_idle_tcbs[configNUMBER_OF_CORES];
static StaticTask_t *s_pending_delete[XUOS_MAX_TASKS];
static volatile UBaseType_t s_pending_delete_cnt = 0;

static volatile TickType_t s_tick_count = 0;
static volatile BaseType_t s_scheduler_state = taskSCHEDULER_NOT_STARTED;
static volatile UBaseType_t s_sched_suspended[configNUMBER_OF_CORES] = { 0 };
static volatile BaseType_t s_missed_yield[configNUMBER_OF_CORES] = { pdFALSE };
static volatile UBaseType_t s_task_count = 0;
static volatile uint32_t s_next_wait_tag = XUOS_WAIT_TAG_BASE;
static bool s_kernel_bootstrapped = false;

#if ( CONFIG_FREERTOS_TLSP_DELETION_CALLBACKS )
/* Note: port.c stores deletion callbacks in pvDummy15[N/2 .. N-1], matching FreeRTOS. */
#endif

static inline StaticTask_t *tcb_from_handle(TaskHandle_t h)
{
    if (h != NULL) {
        return (StaticTask_t *)h;
    }
    return pxCurrentTCBs[xPortGetCoreID()];
}

static inline void tcb_set_base_prio(StaticTask_t *tcb, UBaseType_t prio)
{
    tcb->xDummy3[0].pvDummy3[1] = (void *)(uintptr_t)prio;
}

static inline UBaseType_t tcb_get_base_prio(const StaticTask_t *tcb)
{
    return (UBaseType_t)(uintptr_t)tcb->xDummy3[0].pvDummy3[1];
}

static inline void tcb_set_mutex_cnt(StaticTask_t *tcb, UBaseType_t cnt)
{
    tcb->xDummy3[0].pvDummy3[2] = (void *)(uintptr_t)cnt;
}

static inline UBaseType_t tcb_get_mutex_cnt(const StaticTask_t *tcb)
{
    return (UBaseType_t)(uintptr_t)tcb->xDummy3[0].pvDummy3[2];
}

static inline void tcb_set_alloc_flags(StaticTask_t *tcb, uint32_t flags)
{
    tcb->xDummy3[0].pvDummy3[3] = (void *)(uintptr_t)flags;
}

static inline uint32_t tcb_get_alloc_flags(const StaticTask_t *tcb)
{
    return (uint32_t)(uintptr_t)tcb->xDummy3[0].pvDummy3[3];
}

static inline void tcb_set_slot_idx(StaticTask_t *tcb, uint32_t idx)
{
    tcb->xDummy3[1].pvDummy3[0] = (void *)(uintptr_t)idx;
}

static inline uint32_t tcb_get_slot_idx(const StaticTask_t *tcb)
{
    return (uint32_t)(uintptr_t)tcb->xDummy3[1].pvDummy3[0];
}

static inline void tcb_set_event_item_val(StaticTask_t *tcb, TickType_t val)
{
    tcb->xDummy3[1].pvDummy3[1] = (void *)(uintptr_t)val;
}

static inline void tcb_set_is_idle(StaticTask_t *tcb, bool is_idle)
{
    tcb->xDummy3[1].pvDummy3[3] = (void *)(uintptr_t)(is_idle ? 1U : 0U);
}

static inline bool tcb_is_idle(const StaticTask_t *tcb)
{
    return tcb && ((uintptr_t)tcb->xDummy3[1].pvDummy3[3] != 0U);
}

uint64_t IRAM_ATTR xuos_get_tick_u64(void)
{
    return (uint64_t)s_tick_count;
}

static void ensure_kernel_init(void)
{
    if (!s_kernel_bootstrapped) {
        xuos_k_set_tick_provider(xuos_get_tick_u64);
        bool ok = xuos_k_init();
        configASSERT(ok);
        s_kernel_bootstrapped = true;
    }
}

uint32_t xuos_alloc_wait_tag(void)
{
    uint32_t tag = __atomic_add_fetch(&s_next_wait_tag, 1U, __ATOMIC_RELAXED);
    if (tag == 0U || (tag & 0x80000000U) != 0U) {
        __atomic_store_n(&s_next_wait_tag, XUOS_WAIT_TAG_BASE + 1U, __ATOMIC_RELAXED);
        tag = XUOS_WAIT_TAG_BASE;
    }
    return tag;
}

StaticTask_t * IRAM_ATTR xuos_tcb_for_tid(uint32_t tid)
{
    if (tid == 0U) {
        return NULL;
    }
    for (uint32_t i = 0; i < XUOS_MAX_TASKS; ++i) {
        StaticTask_t *tcb = s_tcb_slots[i];
        if (tcb != NULL && xuos_tcb_tid(tcb) == tid) {
            return tcb;
        }
    }
    return NULL;
}

static BaseType_t register_tcb_slot(StaticTask_t *tcb)
{
    for (uint32_t i = 0; i < XUOS_MAX_TASKS; ++i) {
        if (s_tcb_slots[i] == NULL) {
            s_tcb_slots[i] = tcb;
            tcb_set_slot_idx(tcb, i);
            s_task_count++;
            return pdPASS;
        }
    }
    return pdFAIL;
}

static void unregister_tcb_slot(StaticTask_t *tcb)
{
    uint32_t idx = tcb_get_slot_idx(tcb);
    if (idx < XUOS_MAX_TASKS && s_tcb_slots[idx] == tcb) {
        s_tcb_slots[idx] = NULL;
        if (s_task_count > 0U) {
            s_task_count--;
        }
        return;
    }
    for (uint32_t i = 0; i < XUOS_MAX_TASKS; ++i) {
        if (s_tcb_slots[i] == tcb) {
            s_tcb_slots[i] = NULL;
            if (s_task_count > 0U) {
                s_task_count--;
            }
            return;
        }
    }
}

static void destroy_tcb_buffers(StaticTask_t *tcb)
{
    uint32_t flags = tcb_get_alloc_flags(tcb);
    uint32_t tid = xuos_tcb_tid(tcb);

    extern void vPortTCBPreDeleteHook(void *pxTCB);
    vPortTCBPreDeleteHook(tcb);

    /* vPortCleanUpCoprocArea restores pxDummy6 = sa->sa_tcbstack when coprocessors were used. */
    void *stack = tcb->pxDummy6;

    if (tid != 0U) {
        xuos_k_task_exit(tid);
        xuos_tcb_set_tid(tcb, 0U);
    }

    portENTER_CRITICAL(&g_xuos_sched_lock);
    unregister_tcb_slot(tcb);
    portEXIT_CRITICAL(&g_xuos_sched_lock);

    uint32_t kind = flags & 0x0FU;
    if (kind == XUOS_ALLOC_DYNAMIC_BOTH) {
        if (stack) {
            heap_caps_free(stack);
        }
        vPortFree(tcb);
    }
}

static void xuos_reap_deleted_tasks(void)
{
    while (true) {
        StaticTask_t *victim = NULL;
        portENTER_CRITICAL(&g_xuos_sched_lock);
        for (UBaseType_t i = s_pending_delete_cnt; i > 0U; --i) {
            UBaseType_t idx = i - 1U;
            StaticTask_t *cand = s_pending_delete[idx];
            bool still_running = false;
            if (cand != NULL) {
                for (BaseType_t c = 0; c < configNUMBER_OF_CORES; ++c) {
                    if (pxCurrentTCBs[c] == cand) {
                        still_running = true;
                        break;
                    }
                }
            }
            if (!still_running) {
                s_pending_delete_cnt--;
                s_pending_delete[idx] = s_pending_delete[s_pending_delete_cnt];
                s_pending_delete[s_pending_delete_cnt] = NULL;
                victim = cand;
                break;
            }
        }
        portEXIT_CRITICAL(&g_xuos_sched_lock);
        if (victim == NULL) {
            break;
        }
        destroy_tcb_buffers(victim);
    }
}

static void xuos_idle_task(void *arg)
{
    (void)arg;
    for (;;) {
        xuos_reap_deleted_tasks();
#if CONFIG_FREERTOS_USE_IDLE_HOOK
        extern void vApplicationIdleHook(void);
        vApplicationIdleHook();
#endif
        extern void esp_vApplicationIdleHook(void);
        esp_vApplicationIdleHook();
    }
}

void IRAM_ATTR xuos_yield_if_running(void)
{
    if (s_scheduler_state == taskSCHEDULER_RUNNING && !xPortInIsrContext()) {
        portYIELD();
    }
}

BaseType_t IRAM_ATTR xuos_unblock_tcb(StaticTask_t *tcb, BaseType_t *pxHigherPriorityTaskWoken, bool from_isr)
{
    if (!tcb) {
        return pdFALSE;
    }
    uint32_t tid = xuos_tcb_tid(tcb);
    if (tid == 0U || !xuos_k_task_unblock(tid)) {
        return pdFALSE;
    }

    BaseType_t my_core = xPortGetCoreID();
    BaseType_t aff = tcb->xDummyCoreID;
    UBaseType_t woken_prio = tcb->uxDummy5;
    BaseType_t woken = pdFALSE;

    if (aff == tskNO_AFFINITY) {
        StaticTask_t *cur_me = pxCurrentTCBs[my_core];
        if (!cur_me || woken_prio > cur_me->uxDummy5 || tcb_is_idle(cur_me)) {
            woken = pdTRUE;
        } else {
            for (BaseType_t c = 0; c < configNUMBER_OF_CORES; ++c) {
                if (c != my_core) {
                    StaticTask_t *cur_other = pxCurrentTCBs[c];
                    if (!cur_other || woken_prio > cur_other->uxDummy5 || tcb_is_idle(cur_other)) {
                        if (s_scheduler_state == taskSCHEDULER_RUNNING) {
                            vPortYieldOtherCore(c);
                        }
                        break;
                    }
                }
            }
        }
    } else if (aff == my_core) {
        StaticTask_t *cur_me = pxCurrentTCBs[my_core];
        if (!cur_me || woken_prio > cur_me->uxDummy5 || tcb_is_idle(cur_me)) {
            woken = pdTRUE;
        }
    } else if (aff >= 0 && aff < configNUMBER_OF_CORES) {
        StaticTask_t *cur_other = pxCurrentTCBs[aff];
        if (!cur_other || woken_prio > cur_other->uxDummy5 || tcb_is_idle(cur_other)) {
            if (s_scheduler_state == taskSCHEDULER_RUNNING) {
                vPortYieldOtherCore(aff);
            }
        }
    }

    if (from_isr) {
        if (pxHigherPriorityTaskWoken && woken == pdTRUE) {
            *pxHigherPriorityTaskWoken = pdTRUE;
        }
    }
    return woken;
}

void IRAM_ATTR xuos_wait_block_current(uint32_t wait_tag, TickType_t xTicksToWait)
{
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    uint32_t tid = xuos_tcb_tid(cur);
    uint64_t deadline = (xTicksToWait == portMAX_DELAY)
                            ? 0ULL
                            : ((uint64_t)s_tick_count + (uint64_t)xTicksToWait);
    if (deadline == 0ULL && xTicksToWait != portMAX_DELAY) {
        deadline = 1ULL;
    }
    xuos_k_task_block_wait(tid, wait_tag, deadline);
}

BaseType_t IRAM_ATTR xuos_wait_wake(uint32_t wait_tag, bool wake_all, BaseType_t *pxHigherPriorityTaskWoken, bool from_isr)
{
    int n = xuos_k_task_wake_wait(wait_tag, wake_all);
    if (n <= 0) {
        return pdFALSE;
    }
    BaseType_t my_core = xPortGetCoreID();
    StaticTask_t *cur_me = pxCurrentTCBs[my_core];
    uint32_t cur_tid = xuos_tcb_tid(cur_me);
    BaseType_t woke_higher = pdFALSE;
    if (xuos_k_task_has_higher_ready((uint8_t)my_core, cur_tid)) {
        woke_higher = pdTRUE;
    }
    for (BaseType_t c = 0; c < configNUMBER_OF_CORES; ++c) {
        if (c != my_core && s_scheduler_state == taskSCHEDULER_RUNNING) {
            uint32_t other_tid = xuos_tcb_tid(pxCurrentTCBs[c]);
            if (xuos_k_task_has_higher_ready((uint8_t)c, other_tid)) {
                vPortYieldOtherCore(c);
            }
        }
    }
    if (from_isr && pxHigherPriorityTaskWoken && woke_higher == pdTRUE) {
        *pxHigherPriorityTaskWoken = pdTRUE;
    }
    return woke_higher;
}

BaseType_t IRAM_ATTR xuos_scheduler_is_suspended_on_core(BaseType_t core_id)
{
    return (core_id >= 0 && core_id < configNUMBER_OF_CORES && s_sched_suspended[core_id] > 0U)
               ? pdTRUE
               : pdFALSE;
}

static TaskHandle_t create_task_internal(TaskFunction_t pxTaskCode,
                                         const char *const pcName,
                                         const uint32_t ulStackDepth,
                                         void *const pvParameters,
                                         UBaseType_t uxPriority,
                                         StackType_t *pxStackBuffer,
                                         StaticTask_t *pxTaskBuffer,
                                         BaseType_t xCoreID,
                                         uint32_t alloc_flags,
                                         bool is_idle)
{
    ensure_kernel_init();
    if (!pxTaskCode || !pxStackBuffer || !pxTaskBuffer || ulStackDepth == 0U) {
        return NULL;
    }
    if (uxPriority >= configMAX_PRIORITIES) {
        uxPriority = configMAX_PRIORITIES - 1U;
    }
    if (xCoreID < 0 || xCoreID >= configNUMBER_OF_CORES) {
        xCoreID = tskNO_AFFINITY;
    }

    memset(pxTaskBuffer, 0, sizeof(StaticTask_t));
    pxTaskBuffer->pxDummy6 = pxStackBuffer;

    uintptr_t top_addr = ((uintptr_t)pxStackBuffer + (uintptr_t)ulStackDepth * sizeof(StackType_t));
    top_addr &= ~(uintptr_t)portBYTE_ALIGNMENT_MASK;
    StackType_t *pxTopOfStack = (StackType_t *)(top_addr - (uintptr_t)sizeof(StackType_t));
    pxTopOfStack = (StackType_t *)((uintptr_t)pxTopOfStack & ~(uintptr_t)portBYTE_ALIGNMENT_MASK);
#if ( ( portSTACK_GROWTH > 0 ) || ( configRECORD_STACK_HIGH_ADDRESS == 1 ) )
    pxTaskBuffer->pxDummy8 = pxTopOfStack;
#endif

    if (pcName != NULL) {
        size_t i = 0;
        for (; i < (size_t)(configMAX_TASK_NAME_LEN - 1U) && pcName[i] != '\0'; ++i) {
            pxTaskBuffer->ucDummy7[i] = (uint8_t)pcName[i];
        }
        pxTaskBuffer->ucDummy7[i] = '\0';
    }

    pxTaskBuffer->uxDummy5 = uxPriority;
#if ( configNUMBER_OF_CORES > 1 )
    pxTaskBuffer->xDummyCoreID = xCoreID;
#endif
#if ( tskSTATIC_AND_DYNAMIC_ALLOCATION_POSSIBLE != 0 )
    pxTaskBuffer->uxDummy20 = (uint8_t)alloc_flags;
#endif
    tcb_set_base_prio(pxTaskBuffer, uxPriority);
    tcb_set_mutex_cnt(pxTaskBuffer, 0U);
    tcb_set_alloc_flags(pxTaskBuffer, alloc_flags);
    tcb_set_is_idle(pxTaskBuffer, is_idle);

    pxTaskBuffer->pxDummy1 = pxPortInitialiseStack(pxTopOfStack, pxTaskCode, pvParameters);

    if (is_idle) {
        xuos_tcb_set_tid(pxTaskBuffer, 0U);
        return (TaskHandle_t)pxTaskBuffer;
    }

    uint8_t band = 0, sub = 0;
    xuos_map_prio(uxPriority, &band, &sub);
    uint8_t aff = (xCoreID == tskNO_AFFINITY) ? XUOS_CORE_ANY : (uint8_t)xCoreID;
    uint32_t tid = 0;

    portENTER_CRITICAL(&g_xuos_sched_lock);
    if (register_tcb_slot(pxTaskBuffer) != pdPASS) {
        portEXIT_CRITICAL(&g_xuos_sched_lock);
        return NULL;
    }
    int rc = xuos_k_task_spawn_pinned(band, sub, aff, (uint64_t)(uintptr_t)pxTaskCode,
                                      (uintptr_t)pxTaskBuffer->pxDummy1, &tid);
    if (rc != XUOS_KERR_OK) {
        unregister_tcb_slot(pxTaskBuffer);
        portEXIT_CRITICAL(&g_xuos_sched_lock);
        return NULL;
    }
    xuos_tcb_set_tid(pxTaskBuffer, tid);
    portEXIT_CRITICAL(&g_xuos_sched_lock);

    if (s_scheduler_state == taskSCHEDULER_RUNNING) {
        BaseType_t cur_core = xPortGetCoreID();
        StaticTask_t *cur = pxCurrentTCBs[cur_core];
        if ((xCoreID == tskNO_AFFINITY || xCoreID == cur_core) &&
            (!cur || uxPriority > cur->uxDummy5 || tcb_is_idle(cur)) &&
            !xPortInIsrContext()) {
            portYIELD();
        } else {
            for (BaseType_t c = 0; c < configNUMBER_OF_CORES; ++c) {
                if (c != cur_core && (xCoreID == tskNO_AFFINITY || xCoreID == c)) {
                    StaticTask_t *other = pxCurrentTCBs[c];
                    if (!other || uxPriority > other->uxDummy5 || tcb_is_idle(other)) {
                        vPortYieldOtherCore(c);
                        break;
                    }
                }
            }
        }
    }
    return (TaskHandle_t)pxTaskBuffer;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t pxTaskCode,
                                   const char *const pcName,
                                   const uint32_t ulStackDepth,
                                   void *const pvParameters,
                                   UBaseType_t uxPriority,
                                   TaskHandle_t *const pxCreatedTask,
                                   const BaseType_t xCoreID)
{
    StackType_t *stack = (StackType_t *)pvPortMalloc((size_t)ulStackDepth * sizeof(StackType_t));
    StaticTask_t *tcb = (StaticTask_t *)pvPortMalloc(sizeof(StaticTask_t));
    if (!stack || !tcb) {
        vPortFree(stack);
        vPortFree(tcb);
        return pdFAIL;
    }
    TaskHandle_t h = create_task_internal(pxTaskCode, pcName, ulStackDepth, pvParameters,
                                          uxPriority, stack, tcb, xCoreID,
                                          XUOS_ALLOC_DYNAMIC_BOTH, false);
    if (!h) {
        vPortFree(stack);
        vPortFree(tcb);
        return pdFAIL;
    }
    if (pxCreatedTask) {
        *pxCreatedTask = h;
    }
    return pdPASS;
}

TaskHandle_t xTaskCreateStaticPinnedToCore(TaskFunction_t pxTaskCode,
                                           const char *const pcName,
                                           const uint32_t ulStackDepth,
                                           void *const pvParameters,
                                           UBaseType_t uxPriority,
                                           StackType_t *const puxStackBuffer,
                                           StaticTask_t *const pxTaskBuffer,
                                           const BaseType_t xCoreID)
{
    return create_task_internal(pxTaskCode, pcName, ulStackDepth, pvParameters,
                                uxPriority, puxStackBuffer, pxTaskBuffer, xCoreID,
                                XUOS_ALLOC_STATIC_BOTH, false);
}

BaseType_t prvTaskCreateDynamicPinnedToCoreWithCaps(TaskFunction_t pxTaskCode,
                                                    const char *const pcName,
                                                    const configSTACK_DEPTH_TYPE usStackDepth,
                                                    void *const pvParameters,
                                                    UBaseType_t uxPriority,
                                                    const BaseType_t xCoreID,
                                                    UBaseType_t uxStackMemoryCaps,
                                                    TaskHandle_t *const pxCreatedTask)
{
    StackType_t *stack = heap_caps_malloc(((size_t)usStackDepth) * sizeof(StackType_t), (uint32_t)uxStackMemoryCaps);
    StaticTask_t *tcb = (StaticTask_t *)pvPortMalloc(sizeof(StaticTask_t));
    if (!stack || !tcb) {
        heap_caps_free(stack);
        vPortFree(tcb);
        return pdFAIL;
    }
    TaskHandle_t h = create_task_internal(pxTaskCode, pcName, (uint32_t)usStackDepth, pvParameters,
                                          uxPriority, stack, tcb, xCoreID,
                                          XUOS_ALLOC_DYNAMIC_BOTH, false);
    if (!h) {
        heap_caps_free(stack);
        vPortFree(tcb);
        return pdFAIL;
    }
    if (pxCreatedTask) {
        *pxCreatedTask = h;
    }
    return pdPASS;
}

BaseType_t xTaskGetStaticBuffers(TaskHandle_t xTask,
                                 StackType_t **ppxStackBuffer,
                                 StaticTask_t **ppxTaskBuffer)
{
    StaticTask_t *tcb = tcb_from_handle(xTask);
    if (!tcb || !ppxStackBuffer || !ppxTaskBuffer) {
        return pdFALSE;
    }
    *ppxStackBuffer = (StackType_t *)tcb->pxDummy6;
    *ppxTaskBuffer = tcb;
    return pdTRUE;
}

void vTaskStartScheduler(void)
{
    ensure_kernel_init();
    for (BaseType_t core = 0; core < configNUMBER_OF_CORES; ++core) {
        StaticTask_t *idle_tcb = NULL;
        StackType_t *idle_stack = NULL;
        uint32_t idle_depth = 0;
        vApplicationGetIdleTaskMemory(&idle_tcb, &idle_stack, &idle_depth);
        char name[8] = {'I', 'D', 'L', 'E', (char)('0' + core), '\0'};
        s_idle_tcbs[core] = (StaticTask_t *)create_task_internal(
            xuos_idle_task, name, idle_depth, NULL, tskIDLE_PRIORITY,
            idle_stack, idle_tcb, core, XUOS_ALLOC_STATIC_BOTH, true);
        configASSERT(s_idle_tcbs[core] != NULL);
    }

#if ( configUSE_TIMERS == 1 )
    BaseType_t timer_ok = xTimerCreateTimerTask();
    configASSERT(timer_ok == pdPASS);
    (void)timer_ok;
#endif

    for (BaseType_t core = 0; core < configNUMBER_OF_CORES; ++core) {
        uint32_t tid = xuos_k_task_pick_next((uint8_t)core);
        StaticTask_t *tcb = xuos_tcb_for_tid(tid);
        pxCurrentTCBs[core] = tcb ? tcb : s_idle_tcbs[core];
    }

    s_scheduler_state = taskSCHEDULER_RUNNING;
    extern BaseType_t xPortStartScheduler(void);
    xPortStartScheduler();
}

void vTaskEndScheduler(void)
{
    s_scheduler_state = taskSCHEDULER_NOT_STARTED;
}

void IRAM_ATTR vTaskSwitchContext(void)
{
    BaseType_t core = xPortGetCoreID();
    if (s_sched_suspended[core] > 0U) {
        s_missed_yield[core] = pdTRUE;
        return;
    }

    portENTER_CRITICAL_ISR(&g_xuos_sched_lock);
    StaticTask_t *cur = pxCurrentTCBs[core];
    uint32_t cur_tid = xuos_tcb_tid(cur);
    if (cur_tid != 0U && xuos_k_task_state(cur_tid) == XUOS_TASK_RUNNING) {
        xuos_k_task_requeue_running(cur_tid);
    }

    uint32_t other_tid = 0U;
    if (configNUMBER_OF_CORES > 1) {
        BaseType_t other = (core == 0) ? 1 : 0;
        other_tid = xuos_tcb_tid(pxCurrentTCBs[other]);
    }
    uint32_t next_tid = xuos_k_task_pick_next_excluding((uint8_t)core, other_tid);
    StaticTask_t *next = xuos_tcb_for_tid(next_tid);
    if (!next) {
        if (next_tid != 0U) {
            xuos_k_task_requeue_running(next_tid);
        }
        next = s_idle_tcbs[core];
    }
    pxCurrentTCBs[core] = next;
    portEXIT_CRITICAL_ISR(&g_xuos_sched_lock);
}

BaseType_t IRAM_ATTR xTaskIncrementTick(void)
{
    if (s_sched_suspended[0] > 0U) {
        return pdFALSE;
    }
    s_tick_count++;
    uint32_t cur0 = xuos_tcb_tid(pxCurrentTCBs[0]);
    bool sw = xuos_k_task_tick_preempt(0U, (uint64_t)s_tick_count, cur0);
#if ( configNUMBER_OF_CORES > 1 )
    uint32_t cur1 = xuos_tcb_tid(pxCurrentTCBs[1]);
    if (xuos_k_task_has_higher_ready(1U, cur1)) {
        vPortYieldOtherCore(1);
    }
#endif
    return sw ? pdTRUE : pdFALSE;
}

BaseType_t IRAM_ATTR xTaskIncrementTickOtherCores(void)
{
    BaseType_t core = xPortGetCoreID();
    if (s_sched_suspended[core] > 0U) {
        return pdFALSE;
    }
    uint32_t cur = xuos_tcb_tid(pxCurrentTCBs[core]);
    return xuos_k_task_tick_preempt((uint8_t)core, (uint64_t)s_tick_count, cur) ? pdTRUE : pdFALSE;
}

void vTaskDelay(const TickType_t xTicksToDelay)
{
    if (xTicksToDelay == 0U) {
        xuos_yield_if_running();
        return;
    }
    portENTER_CRITICAL(&g_xuos_sched_lock);
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    uint32_t tid = xuos_tcb_tid(cur);
    if (tid != 0U) {
        xuos_k_task_sleep_until(tid, (uint64_t)s_tick_count + (uint64_t)xTicksToDelay);
    }
    portEXIT_CRITICAL(&g_xuos_sched_lock);
    xuos_yield_if_running();
}

BaseType_t xTaskDelayUntil(TickType_t *const pxPreviousWakeTime, const TickType_t xTimeIncrement)
{
    configASSERT(pxPreviousWakeTime != NULL);
    TickType_t now = s_tick_count;
    TickType_t wake = *pxPreviousWakeTime + xTimeIncrement;
    *pxPreviousWakeTime = wake;

    BaseType_t should_delay = pdFALSE;
    if (now < *pxPreviousWakeTime) {
        if ((wake > now) && (wake <= *pxPreviousWakeTime)) {
            should_delay = pdTRUE;
        }
    } else if ((wake > now) || (wake < *pxPreviousWakeTime)) {
        should_delay = pdTRUE;
    }
    if (wake > now) {
        should_delay = pdTRUE;
    }
    if (should_delay == pdTRUE && wake > now) {
        vTaskDelay(wake - now);
        return pdTRUE;
    }
    return pdFALSE;
}

void vTaskDelete(TaskHandle_t xTaskToDelete)
{
    StaticTask_t *tcb = tcb_from_handle(xTaskToDelete);
    if (!tcb || tcb_is_idle(tcb)) {
        return;
    }

    portENTER_CRITICAL(&g_xuos_sched_lock);
    uint32_t flags = tcb_get_alloc_flags(tcb);
    if ((flags & XUOS_ALLOC_FLAG_DELETED) != 0U) {
        portEXIT_CRITICAL(&g_xuos_sched_lock);
        return;
    }
    tcb_set_alloc_flags(tcb, flags | XUOS_ALLOC_FLAG_DELETED);

    uint32_t tid = xuos_tcb_tid(tcb);
    if (tid != 0U) {
        xuos_k_task_suspend(tid);
    }

    BaseType_t my_core = xPortGetCoreID();
    bool is_self = (tcb == pxCurrentTCBs[my_core]);
    bool on_any_core = is_self;
    BaseType_t other_core = -1;
    for (BaseType_t c = 0; c < configNUMBER_OF_CORES; ++c) {
        if (pxCurrentTCBs[c] == tcb) {
            on_any_core = true;
            if (c != my_core) {
                other_core = c;
            }
        }
    }
    if (on_any_core) {
        if (s_pending_delete_cnt < XUOS_MAX_TASKS) {
            s_pending_delete[s_pending_delete_cnt++] = tcb;
        }
        portEXIT_CRITICAL(&g_xuos_sched_lock);
        if (is_self) {
            portYIELD();
        } else if (other_core >= 0) {
            vPortYieldOtherCore(other_core);
        }
        return;
    }
    portEXIT_CRITICAL(&g_xuos_sched_lock);

    destroy_tcb_buffers(tcb);
}

void vTaskSuspend(TaskHandle_t xTaskToSuspend)
{
    StaticTask_t *tcb = tcb_from_handle(xTaskToSuspend);
    if (!tcb || tcb_is_idle(tcb)) {
        return;
    }
    uint32_t tid = xuos_tcb_tid(tcb);
    if (tid != 0U) {
        xuos_k_task_suspend(tid);
    }
    BaseType_t cur_core = xPortGetCoreID();
    if (tcb == pxCurrentTCBs[cur_core]) {
        xuos_yield_if_running();
    } else {
        for (BaseType_t c = 0; c < configNUMBER_OF_CORES; ++c) {
            if (c != cur_core && pxCurrentTCBs[c] == tcb && s_scheduler_state == taskSCHEDULER_RUNNING) {
                vPortYieldOtherCore(c);
            }
        }
    }
}

void vTaskResume(TaskHandle_t xTaskToResume)
{
    StaticTask_t *tcb = (StaticTask_t *)xTaskToResume;
    if (!tcb || tcb_is_idle(tcb)) {
        return;
    }
    uint32_t tid = xuos_tcb_tid(tcb);
    if (tid != 0U && xuos_k_task_state(tid) == XUOS_TASK_SUSPENDED) {
        xuos_k_task_resume(tid);
        BaseType_t cur_core = xPortGetCoreID();
        StaticTask_t *cur = pxCurrentTCBs[cur_core];
        if (!cur || tcb->uxDummy5 > cur->uxDummy5 || tcb_is_idle(cur)) {
            xuos_yield_if_running();
        }
    }
}

BaseType_t IRAM_ATTR xTaskResumeFromISR(TaskHandle_t xTaskToResume)
{
    StaticTask_t *tcb = (StaticTask_t *)xTaskToResume;
    if (!tcb || tcb_is_idle(tcb)) {
        return pdFALSE;
    }
    uint32_t tid = xuos_tcb_tid(tcb);
    if (tid == 0U || xuos_k_task_state(tid) != XUOS_TASK_SUSPENDED) {
        return pdFALSE;
    }
    xuos_k_task_resume(tid);
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    return (!cur || tcb->uxDummy5 > cur->uxDummy5 || tcb_is_idle(cur)) ? pdTRUE : pdFALSE;
}

void vTaskSuspendAll(void)
{
    portENTER_CRITICAL(&g_xuos_sched_lock);
    s_sched_suspended[xPortGetCoreID()]++;
    portEXIT_CRITICAL(&g_xuos_sched_lock);
}

BaseType_t xTaskResumeAll(void)
{
    BaseType_t yield_needed = pdFALSE;
    portENTER_CRITICAL(&g_xuos_sched_lock);
    BaseType_t core = xPortGetCoreID();
    if (s_sched_suspended[core] > 0U) {
        s_sched_suspended[core]--;
        if (s_sched_suspended[core] == 0U && s_missed_yield[core] == pdTRUE) {
            s_missed_yield[core] = pdFALSE;
            yield_needed = pdTRUE;
        }
    }
    portEXIT_CRITICAL(&g_xuos_sched_lock);
    if (yield_needed == pdTRUE) {
        xuos_yield_if_running();
    }
    return yield_needed;
}

void vTaskMissedYield(void)
{
    s_missed_yield[xPortGetCoreID()] = pdTRUE;
}

UBaseType_t uxTaskPriorityGet(const TaskHandle_t xTask)
{
    const StaticTask_t *tcb = tcb_from_handle(xTask);
    return tcb ? tcb->uxDummy5 : 0U;
}

UBaseType_t IRAM_ATTR uxTaskPriorityGetFromISR(const TaskHandle_t xTask)
{
    const StaticTask_t *tcb = tcb_from_handle(xTask);
    return tcb ? tcb->uxDummy5 : 0U;
}

void vTaskPrioritySet(TaskHandle_t xTask, UBaseType_t uxNewPriority)
{
    StaticTask_t *tcb = tcb_from_handle(xTask);
    if (!tcb) {
        return;
    }
    if (uxNewPriority >= configMAX_PRIORITIES) {
        uxNewPriority = configMAX_PRIORITIES - 1U;
    }
    tcb->uxDummy5 = uxNewPriority;
    tcb_set_base_prio(tcb, uxNewPriority);
    uint32_t tid = xuos_tcb_tid(tcb);
    if (tid != 0U) {
        uint8_t band = 0, sub = 0;
        xuos_map_prio(uxNewPriority, &band, &sub);
        xuos_k_task_set_priority(tid, band, sub);
    }
    xuos_yield_if_running();
}

BaseType_t xTaskPriorityInherit(TaskHandle_t const pxMutexHolder)
{
    StaticTask_t *holder = (StaticTask_t *)pxMutexHolder;
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    if (!holder || !cur || holder->uxDummy5 >= cur->uxDummy5) {
        return pdFALSE;
    }
    holder->uxDummy5 = cur->uxDummy5;
    uint32_t tid = xuos_tcb_tid(holder);
    if (tid != 0U) {
        uint8_t band = 0, sub = 0;
        xuos_map_prio(holder->uxDummy5, &band, &sub);
        xuos_k_task_set_priority(tid, band, sub);
    }
    return pdTRUE;
}

BaseType_t xTaskPriorityDisinherit(TaskHandle_t const pxMutexHolder)
{
    StaticTask_t *holder = (StaticTask_t *)pxMutexHolder;
    if (!holder) {
        return pdFALSE;
    }
    UBaseType_t cnt = tcb_get_mutex_cnt(holder);
    if (cnt > 0U) {
        cnt--;
        tcb_set_mutex_cnt(holder, cnt);
    }
    UBaseType_t base = tcb_get_base_prio(holder);
    if (cnt == 0U && holder->uxDummy5 != base) {
        holder->uxDummy5 = base;
        uint32_t tid = xuos_tcb_tid(holder);
        if (tid != 0U) {
            uint8_t band = 0, sub = 0;
            xuos_map_prio(base, &band, &sub);
            xuos_k_task_set_priority(tid, band, sub);
        }
        return pdTRUE;
    }
    return pdFALSE;
}

void vTaskPriorityDisinheritAfterTimeout(TaskHandle_t const pxMutexHolder, UBaseType_t uxHighestPriorityWaitingTask)
{
    StaticTask_t *holder = (StaticTask_t *)pxMutexHolder;
    if (!holder) {
        return;
    }
    UBaseType_t base = tcb_get_base_prio(holder);
    UBaseType_t target = (uxHighestPriorityWaitingTask > base) ? uxHighestPriorityWaitingTask : base;
    if (holder->uxDummy5 != target) {
        holder->uxDummy5 = target;
        uint32_t tid = xuos_tcb_tid(holder);
        if (tid != 0U) {
            uint8_t band = 0, sub = 0;
            xuos_map_prio(target, &band, &sub);
            xuos_k_task_set_priority(tid, band, sub);
        }
    }
}

TaskHandle_t pvTaskIncrementMutexHeldCount(void)
{
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    if (!cur) {
        return NULL;
    }
    tcb_set_mutex_cnt(cur, tcb_get_mutex_cnt(cur) + 1U);
    return (TaskHandle_t)cur;
}

eTaskState eTaskGetState(TaskHandle_t xTask)
{
    StaticTask_t *tcb = tcb_from_handle(xTask);
    if (!tcb) {
        return eInvalid;
    }
    for (BaseType_t c = 0; c < configNUMBER_OF_CORES; ++c) {
        if (pxCurrentTCBs[c] == tcb) {
            return eRunning;
        }
    }
    if ((tcb_get_alloc_flags(tcb) & XUOS_ALLOC_FLAG_DELETED) != 0U) {
        return eDeleted;
    }
    uint32_t tid = xuos_tcb_tid(tcb);
    uint8_t st = xuos_k_task_state(tid);
    switch (st) {
    case XUOS_TASK_READY:
    case XUOS_TASK_RUNNING:
        return eReady;
    case XUOS_TASK_BLOCKED_CHAN:
    case XUOS_TASK_BLOCKED_SLEEP:
    case XUOS_TASK_BLOCKED_WAIT:
        return eBlocked;
    case XUOS_TASK_SUSPENDED:
        return eSuspended;
    case XUOS_TASK_EXITED:
    case XUOS_TASK_UNUSED:
    default:
        return eDeleted;
    }
}

char *pcTaskGetName(TaskHandle_t xTaskToQuery)
{
    StaticTask_t *tcb = tcb_from_handle(xTaskToQuery);
    return tcb ? (char *)tcb->ucDummy7 : "none";
}

BaseType_t xTaskGetCoreID(TaskHandle_t xTask)
{
    StaticTask_t *tcb = tcb_from_handle(xTask);
    return tcb ? tcb->xDummyCoreID : tskNO_AFFINITY;
}

TaskHandle_t IRAM_ATTR xTaskGetCurrentTaskHandle(void)
{
    return (TaskHandle_t)pxCurrentTCBs[xPortGetCoreID()];
}

TaskHandle_t IRAM_ATTR xTaskGetCurrentTaskHandleForCore(BaseType_t xCoreID)
{
    if (xCoreID < 0 || xCoreID >= configNUMBER_OF_CORES) {
        return NULL;
    }
    return (TaskHandle_t)pxCurrentTCBs[xCoreID];
}

void *pvTaskGetCurrentTCBForCore(BaseType_t xCoreID)
{
    return (void *)xTaskGetCurrentTaskHandleForCore(xCoreID);
}

TaskHandle_t xTaskGetIdleTaskHandle(void)
{
    return (TaskHandle_t)s_idle_tcbs[0];
}

TaskHandle_t xTaskGetIdleTaskHandleForCore(BaseType_t xCoreID)
{
    if (xCoreID < 0 || xCoreID >= configNUMBER_OF_CORES) {
        return NULL;
    }
    return (TaskHandle_t)s_idle_tcbs[xCoreID];
}

TickType_t IRAM_ATTR xTaskGetTickCount(void)
{
    return s_tick_count;
}

TickType_t IRAM_ATTR xTaskGetTickCountFromISR(void)
{
    return s_tick_count;
}

BaseType_t IRAM_ATTR xTaskGetSchedulerState(void)
{
    return s_scheduler_state;
}

UBaseType_t uxTaskGetNumberOfTasks(void)
{
    return s_task_count;
}

StackType_t *xTaskGetStackStart(TaskHandle_t xTask)
{
    StaticTask_t *tcb = tcb_from_handle(xTask);
    return tcb ? (StackType_t *)tcb->pxDummy6 : NULL;
}

uint8_t *pxTaskGetStackStart(TaskHandle_t xTask)
{
    return (uint8_t *)xTaskGetStackStart(xTask);
}

void vTaskSetTimeOutState(TimeOut_t *const pxTimeOut)
{
    configASSERT(pxTimeOut != NULL);
    pxTimeOut->xOverflowCount = 0;
    pxTimeOut->xTimeOnEntering = s_tick_count;
}

void vTaskInternalSetTimeOutState(TimeOut_t *const pxTimeOut)
{
    pxTimeOut->xOverflowCount = 0;
    pxTimeOut->xTimeOnEntering = s_tick_count;
}

BaseType_t xTaskCheckForTimeOut(TimeOut_t *const pxTimeOut, TickType_t *const pxTicksToWait)
{
    configASSERT(pxTimeOut != NULL);
    configASSERT(pxTicksToWait != NULL);
    if (*pxTicksToWait == portMAX_DELAY) {
        return pdFALSE;
    }
    TickType_t elapsed = s_tick_count - pxTimeOut->xTimeOnEntering;
    if (elapsed < *pxTicksToWait) {
        *pxTicksToWait -= elapsed;
        pxTimeOut->xTimeOnEntering = s_tick_count;
        return pdFALSE;
    }
    *pxTicksToWait = 0U;
    return pdTRUE;
}

BaseType_t xTaskAbortDelay(TaskHandle_t xTask)
{
    StaticTask_t *tcb = (StaticTask_t *)xTask;
    return xuos_unblock_tcb(tcb, NULL, false);
}

void vTaskPlaceOnEventList(List_t *const pxEventList, const TickType_t xTicksToWait)
{
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    if (!cur || !pxEventList) {
        return;
    }
    ListItem_t *item = (ListItem_t *)&cur->xDummy3[1];
    item->pvOwner = cur;
    item->xItemValue = (TickType_t)(configMAX_PRIORITIES - cur->uxDummy5);
    vListInsert(pxEventList, item);
    xuos_wait_block_current((uint32_t)(uintptr_t)pxEventList, xTicksToWait);
}

void vTaskPlaceOnUnorderedEventList(List_t *pxEventList, const TickType_t xItemValue, const TickType_t xTicksToWait)
{
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    if (!cur || !pxEventList) {
        return;
    }
    ListItem_t *item = (ListItem_t *)&cur->xDummy3[1];
    item->pvOwner = cur;
    item->xItemValue = xItemValue;
    vListInsertEnd(pxEventList, item);
    xuos_wait_block_current((uint32_t)(uintptr_t)pxEventList, xTicksToWait);
}

void vTaskPlaceOnEventListRestricted(List_t *const pxEventList, TickType_t xTicksToWait, const BaseType_t xWaitIndefinitely)
{
    vTaskPlaceOnEventList(pxEventList, (xWaitIndefinitely == pdTRUE) ? portMAX_DELAY : xTicksToWait);
}

BaseType_t IRAM_ATTR xTaskRemoveFromEventList(const List_t *const pxEventList)
{
    if (!pxEventList || listLIST_IS_EMPTY(pxEventList)) {
        return pdFALSE;
    }
    ListItem_t *head = listGET_HEAD_ENTRY(pxEventList);
    StaticTask_t *tcb = (StaticTask_t *)listGET_LIST_ITEM_OWNER(head);
    uxListRemove(head);
    return xuos_unblock_tcb(tcb, NULL, true);
}

void IRAM_ATTR vTaskRemoveFromUnorderedEventList(ListItem_t *pxEventListItem, const TickType_t xItemValue)
{
    if (!pxEventListItem) {
        return;
    }
    StaticTask_t *tcb = (StaticTask_t *)listGET_LIST_ITEM_OWNER(pxEventListItem);
    pxEventListItem->xItemValue = xItemValue;
    uxListRemove(pxEventListItem);
    xuos_unblock_tcb(tcb, NULL, true);
}

TickType_t uxTaskResetEventItemValue(void)
{
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    if (!cur) {
        return 0U;
    }
    ListItem_t *item = (ListItem_t *)&cur->xDummy3[1];
    TickType_t old = item->xItemValue;
    item->xItemValue = (TickType_t)(configMAX_PRIORITIES - cur->uxDummy5);
    return old;
}

static BaseType_t notify_common(StaticTask_t *tcb,
                                UBaseType_t uxIndexToNotify,
                                uint32_t ulValue,
                                eNotifyAction eAction,
                                uint32_t *pulPreviousNotificationValue,
                                BaseType_t *pxHigherPriorityTaskWoken,
                                bool from_isr)
{
    if (!tcb || uxIndexToNotify >= configTASK_NOTIFICATION_ARRAY_ENTRIES) {
        return pdFALSE;
    }
    portENTER_CRITICAL_SAFE(&g_xuos_sched_lock);
    uint32_t prev = tcb->ulDummy18[uxIndexToNotify];
    if (pulPreviousNotificationValue) {
        *pulPreviousNotificationValue = prev;
    }
    uint8_t prev_state = tcb->ucDummy19[uxIndexToNotify];
    BaseType_t ret = pdPASS;

    switch (eAction) {
    case eSetBits:
        tcb->ulDummy18[uxIndexToNotify] = prev | ulValue;
        break;
    case eIncrement:
        tcb->ulDummy18[uxIndexToNotify] = prev + 1U;
        break;
    case eSetValueWithOverwrite:
        tcb->ulDummy18[uxIndexToNotify] = ulValue;
        break;
    case eSetValueWithoutOverwrite:
        if (prev_state != XUOS_NOTIFY_RECEIVED) {
            tcb->ulDummy18[uxIndexToNotify] = ulValue;
        } else {
            ret = pdFAIL;
        }
        break;
    case eNoAction:
    default:
        break;
    }
    tcb->ucDummy19[uxIndexToNotify] = XUOS_NOTIFY_RECEIVED;
    portEXIT_CRITICAL_SAFE(&g_xuos_sched_lock);

    if (prev_state == XUOS_NOTIFY_WAITING) {
        BaseType_t woken = xuos_unblock_tcb(tcb, pxHigherPriorityTaskWoken, from_isr);
        if (!from_isr && woken == pdTRUE) {
            xuos_yield_if_running();
        }
    }
    return ret;
}

BaseType_t xTaskGenericNotify(TaskHandle_t xTaskToNotify,
                              UBaseType_t uxIndexToNotify,
                              uint32_t ulValue,
                              eNotifyAction eAction,
                              uint32_t *pulPreviousNotificationValue)
{
    return notify_common((StaticTask_t *)xTaskToNotify, uxIndexToNotify, ulValue,
                         eAction, pulPreviousNotificationValue, NULL, false);
}

BaseType_t IRAM_ATTR xTaskGenericNotifyFromISR(TaskHandle_t xTaskToNotify,
                                               UBaseType_t uxIndexToNotify,
                                               uint32_t ulValue,
                                               eNotifyAction eAction,
                                               uint32_t *pulPreviousNotificationValue,
                                               BaseType_t *pxHigherPriorityTaskWoken)
{
    return notify_common((StaticTask_t *)xTaskToNotify, uxIndexToNotify, ulValue,
                         eAction, pulPreviousNotificationValue, pxHigherPriorityTaskWoken, true);
}

void IRAM_ATTR vTaskGenericNotifyGiveFromISR(TaskHandle_t xTaskToNotify,
                                             UBaseType_t uxIndexToNotify,
                                             BaseType_t *pxHigherPriorityTaskWoken)
{
    notify_common((StaticTask_t *)xTaskToNotify, uxIndexToNotify, 0U,
                  eIncrement, NULL, pxHigherPriorityTaskWoken, true);
}

BaseType_t xTaskGenericNotifyWait(UBaseType_t uxIndexToWaitOn,
                                  uint32_t ulBitsToClearOnEntry,
                                  uint32_t ulBitsToClearOnExit,
                                  uint32_t *pulNotificationValue,
                                  TickType_t xTicksToWait)
{
    if (uxIndexToWaitOn >= configTASK_NOTIFICATION_ARRAY_ENTRIES) {
        return pdFALSE;
    }
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    TimeOut_t to;
    vTaskInternalSetTimeOutState(&to);
    TickType_t rem = xTicksToWait;

    for (;;) {
        portENTER_CRITICAL(&g_xuos_sched_lock);
        if (cur->ucDummy19[uxIndexToWaitOn] == XUOS_NOTIFY_RECEIVED) {
            if (pulNotificationValue) {
                *pulNotificationValue = cur->ulDummy18[uxIndexToWaitOn];
            }
            cur->ulDummy18[uxIndexToWaitOn] &= ~ulBitsToClearOnExit;
            cur->ucDummy19[uxIndexToWaitOn] = XUOS_NOTIFY_NOT_WAITING;
            portEXIT_CRITICAL(&g_xuos_sched_lock);
            return pdTRUE;
        }
        cur->ulDummy18[uxIndexToWaitOn] &= ~ulBitsToClearOnEntry;
        ulBitsToClearOnEntry = 0U;
        if (rem == 0U) {
            cur->ucDummy19[uxIndexToWaitOn] = XUOS_NOTIFY_NOT_WAITING;
            if (pulNotificationValue) {
                *pulNotificationValue = cur->ulDummy18[uxIndexToWaitOn];
            }
            portEXIT_CRITICAL(&g_xuos_sched_lock);
            return pdFALSE;
        }
        cur->ucDummy19[uxIndexToWaitOn] = XUOS_NOTIFY_WAITING;
        xuos_wait_block_current(XUOS_NOTIFY_WAIT_TAG(xuos_tcb_tid(cur)), rem);
        portEXIT_CRITICAL(&g_xuos_sched_lock);

        xuos_yield_if_running();

        if (xTaskCheckForTimeOut(&to, &rem) == pdTRUE) {
            portENTER_CRITICAL(&g_xuos_sched_lock);
            if (cur->ucDummy19[uxIndexToWaitOn] == XUOS_NOTIFY_RECEIVED) {
                if (pulNotificationValue) {
                    *pulNotificationValue = cur->ulDummy18[uxIndexToWaitOn];
                }
                cur->ulDummy18[uxIndexToWaitOn] &= ~ulBitsToClearOnExit;
                cur->ucDummy19[uxIndexToWaitOn] = XUOS_NOTIFY_NOT_WAITING;
                portEXIT_CRITICAL(&g_xuos_sched_lock);
                return pdTRUE;
            }
            cur->ucDummy19[uxIndexToWaitOn] = XUOS_NOTIFY_NOT_WAITING;
            if (pulNotificationValue) {
                *pulNotificationValue = cur->ulDummy18[uxIndexToWaitOn];
            }
            portEXIT_CRITICAL(&g_xuos_sched_lock);
            return pdFALSE;
        }
    }
}

uint32_t ulTaskGenericNotifyTake(UBaseType_t uxIndexToWaitOn,
                                 BaseType_t xClearCountOnExit,
                                 TickType_t xTicksToWait)
{
    if (uxIndexToWaitOn >= configTASK_NOTIFICATION_ARRAY_ENTRIES) {
        return 0U;
    }
    StaticTask_t *cur = pxCurrentTCBs[xPortGetCoreID()];
    TimeOut_t to;
    vTaskInternalSetTimeOutState(&to);
    TickType_t rem = xTicksToWait;

    for (;;) {
        portENTER_CRITICAL(&g_xuos_sched_lock);
        uint32_t val = cur->ulDummy18[uxIndexToWaitOn];
        if (val > 0U) {
            if (xClearCountOnExit != pdFALSE) {
                cur->ulDummy18[uxIndexToWaitOn] = 0U;
            } else {
                cur->ulDummy18[uxIndexToWaitOn] = val - 1U;
            }
            cur->ucDummy19[uxIndexToWaitOn] = XUOS_NOTIFY_NOT_WAITING;
            portEXIT_CRITICAL(&g_xuos_sched_lock);
            return val;
        }
        if (rem == 0U) {
            cur->ucDummy19[uxIndexToWaitOn] = XUOS_NOTIFY_NOT_WAITING;
            portEXIT_CRITICAL(&g_xuos_sched_lock);
            return 0U;
        }
        cur->ucDummy19[uxIndexToWaitOn] = XUOS_NOTIFY_WAITING;
        xuos_wait_block_current(XUOS_NOTIFY_WAIT_TAG(xuos_tcb_tid(cur)), rem);
        portEXIT_CRITICAL(&g_xuos_sched_lock);

        xuos_yield_if_running();

        if (xTaskCheckForTimeOut(&to, &rem) == pdTRUE) {
            portENTER_CRITICAL(&g_xuos_sched_lock);
            uint32_t v = cur->ulDummy18[uxIndexToWaitOn];
            if (v > 0U) {
                cur->ulDummy18[uxIndexToWaitOn] = (xClearCountOnExit != pdFALSE) ? 0U : (v - 1U);
            }
            cur->ucDummy19[uxIndexToWaitOn] = XUOS_NOTIFY_NOT_WAITING;
            portEXIT_CRITICAL(&g_xuos_sched_lock);
            return v;
        }
    }
}

void *pvTaskGetThreadLocalStoragePointer(TaskHandle_t xTaskToQuery, BaseType_t xIndex)
{
    if (xIndex < 0 || xIndex >= configNUM_THREAD_LOCAL_STORAGE_POINTERS) {
        return NULL;
    }
    StaticTask_t *tcb = tcb_from_handle(xTaskToQuery);
    return tcb ? tcb->pvDummy15[xIndex] : NULL;
}

void vTaskSetThreadLocalStoragePointer(TaskHandle_t xTaskToSet, BaseType_t xIndex, void *pvValue)
{
    if (xIndex < 0 || xIndex >= configNUM_THREAD_LOCAL_STORAGE_POINTERS) {
        return;
    }
    StaticTask_t *tcb = tcb_from_handle(xTaskToSet);
    if (tcb) {
        tcb->pvDummy15[xIndex] = pvValue;
    }
}

#if ( CONFIG_FREERTOS_TLSP_DELETION_CALLBACKS )
void vTaskSetThreadLocalStoragePointerAndDelCallback(TaskHandle_t xTaskToSet,
                                                     BaseType_t xIndex,
                                                     void *pvValue,
                                                     TlsDeleteCallbackFunction_t pvDelCallback)
{
    if (xIndex < 0 || xIndex >= (configNUM_THREAD_LOCAL_STORAGE_POINTERS / 2)) {
        return;
    }
    StaticTask_t *tcb = tcb_from_handle(xTaskToSet);
    if (tcb) {
        tcb->pvDummy15[xIndex] = pvValue;
        tcb->pvDummy15[(configNUM_THREAD_LOCAL_STORAGE_POINTERS / 2) + xIndex] = (void *)pvDelCallback;
    }
}
#endif

int IRAM_ATTR xTaskGetNext(TaskIterator_t *xIterator)
{
    if (!xIterator) {
        return -1;
    }
    UBaseType_t start = xIterator->uxCurrentListIndex;
    for (UBaseType_t i = start; i < (UBaseType_t)XUOS_MAX_TASKS; ++i) {
        if (s_tcb_slots[i] != NULL) {
            xIterator->pxTaskHandle = (TaskHandle_t)s_tcb_slots[i];
            xIterator->uxCurrentListIndex = i + 1U;
            return (int)i;
        }
    }
    for (BaseType_t c = 0; c < configNUMBER_OF_CORES; ++c) {
        UBaseType_t idle_idx = (UBaseType_t)XUOS_MAX_TASKS + (UBaseType_t)c;
        if (start <= idle_idx && s_idle_tcbs[c] != NULL) {
            xIterator->pxTaskHandle = (TaskHandle_t)s_idle_tcbs[c];
            xIterator->uxCurrentListIndex = idle_idx + 1U;
            return (int)idle_idx;
        }
    }
    xIterator->pxTaskHandle = NULL;
    return -1;
}

BaseType_t IRAM_ATTR vTaskGetSnapshot(TaskHandle_t pxTask, TaskSnapshot_t *pxTaskSnapshot)
{
    StaticTask_t *tcb = (StaticTask_t *)pxTask;
    if (!tcb || !pxTaskSnapshot) {
        return pdFALSE;
    }
    pxTaskSnapshot->pxTCB = tcb;
    pxTaskSnapshot->pxTopOfStack = (StackType_t *)tcb->pxDummy1;
#if ( ( portSTACK_GROWTH > 0 ) || ( configRECORD_STACK_HIGH_ADDRESS == 1 ) )
    pxTaskSnapshot->pxEndOfStack = (StackType_t *)tcb->pxDummy8;
#else
    pxTaskSnapshot->pxEndOfStack = (StackType_t *)tcb->pxDummy6;
#endif
    return pdTRUE;
}

UBaseType_t IRAM_ATTR uxTaskGetSnapshotAll(TaskSnapshot_t *const pxTaskSnapshotArray,
                                           const UBaseType_t uxArrayLength,
                                           UBaseType_t *const pxTCBSize)
{
    if (pxTCBSize) {
        *pxTCBSize = (UBaseType_t)sizeof(StaticTask_t);
    }
    if (!pxTaskSnapshotArray || uxArrayLength == 0U) {
        return 0U;
    }
    TaskIterator_t it = {0};
    UBaseType_t count = 0U;
    while (count < uxArrayLength && xTaskGetNext(&it) != -1) {
        if (it.pxTaskHandle != NULL &&
            vTaskGetSnapshot(it.pxTaskHandle, &pxTaskSnapshotArray[count]) == pdTRUE) {
            count++;
        }
    }
    return count;
}
