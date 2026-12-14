#include "xuos_freertos_priv.h"
#include "freertos/timers.h"
#include "freertos/queue.h"

typedef struct xuos_timer_s {
    const char *name;
    TickType_t period;
    TickType_t expiry;
    BaseType_t auto_reload;
    void *timer_id;
    TimerCallbackFunction_t cb;
    uint8_t active;
    uint8_t alloc_flags;
    struct xuos_timer_s *next;
} xuos_timer_t;

_Static_assert(sizeof(xuos_timer_t) <= sizeof(StaticTimer_t), "xuos_timer_t exceeds StaticTimer_t");

typedef struct {
    BaseType_t cmd;
    xuos_timer_t *timer;
    TickType_t value;
    PendedFunction_t pend_fn;
    void *pend_arg1;
    uint32_t pend_arg2;
} xuos_tmr_msg_t;

static QueueHandle_t s_tmr_queue = NULL;
static TaskHandle_t s_tmr_task = NULL;
static xuos_timer_t *s_tmr_list = NULL;
static portMUX_TYPE s_tmr_lock = portMUX_INITIALIZER_UNLOCKED;

static void tmr_insert_locked(xuos_timer_t *t)
{
    for (xuos_timer_t *it = s_tmr_list; it != NULL; it = it->next) {
        if (it == t) {
            return;
        }
    }
    t->next = s_tmr_list;
    s_tmr_list = t;
}

static void tmr_remove_locked(xuos_timer_t *t)
{
    xuos_timer_t **pp = &s_tmr_list;
    while (*pp != NULL) {
        if (*pp == t) {
            *pp = t->next;
            t->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static void xuos_timer_task(void *arg)
{
    (void)arg;
    for (;;) {
        TickType_t now = xTaskGetTickCount();
        TickType_t wait_ticks = portMAX_DELAY;
        xuos_timer_t *fire_list = NULL;

        portENTER_CRITICAL(&s_tmr_lock);
        for (xuos_timer_t *t = s_tmr_list; t != NULL; t = t->next) {
            if (!t->active) {
                continue;
            }
            if ((int32_t)(now - t->expiry) >= 0) {
                if (t->auto_reload == pdTRUE) {
                    t->expiry = now + t->period;
                } else {
                    t->active = 0U;
                }
                fire_list = t;
                break;
            }
            TickType_t diff = t->expiry - now;
            if (diff < wait_ticks) {
                wait_ticks = diff;
            }
        }
        portEXIT_CRITICAL(&s_tmr_lock);

        if (fire_list != NULL) {
            if (fire_list->cb != NULL) {
                fire_list->cb((TimerHandle_t)fire_list);
            }
            continue;
        }

        xuos_tmr_msg_t msg;
        if (xQueueReceive(s_tmr_queue, &msg, wait_ticks) == pdPASS) {
            if (msg.cmd == tmrCOMMAND_EXECUTE_CALLBACK || msg.cmd == tmrCOMMAND_EXECUTE_CALLBACK_FROM_ISR) {
                if (msg.pend_fn) {
                    msg.pend_fn(msg.pend_arg1, msg.pend_arg2);
                }
                continue;
            }
            xuos_timer_t *t = msg.timer;
            if (!t) {
                continue;
            }
            portENTER_CRITICAL(&s_tmr_lock);
            switch (msg.cmd) {
            case tmrCOMMAND_START:
            case tmrCOMMAND_START_DONT_TRACE:
            case tmrCOMMAND_RESET:
            case tmrCOMMAND_START_FROM_ISR:
            case tmrCOMMAND_RESET_FROM_ISR:
                t->expiry = msg.value + t->period;
                t->active = 1U;
                tmr_insert_locked(t);
                break;
            case tmrCOMMAND_STOP:
            case tmrCOMMAND_STOP_FROM_ISR:
                t->active = 0U;
                break;
            case tmrCOMMAND_CHANGE_PERIOD:
            case tmrCOMMAND_CHANGE_PERIOD_FROM_ISR:
                t->period = msg.value > 0U ? msg.value : 1U;
                t->expiry = xTaskGetTickCount() + t->period;
                t->active = 1U;
                tmr_insert_locked(t);
                break;
            case tmrCOMMAND_DELETE:
                t->active = 0U;
                tmr_remove_locked(t);
                if (t->alloc_flags == 0U) {
                    portEXIT_CRITICAL(&s_tmr_lock);
                    vPortFree(t);
                    continue;
                }
                break;
            default:
                break;
            }
            portEXIT_CRITICAL(&s_tmr_lock);
        }
    }
}

BaseType_t xTimerCreateTimerTask(void)
{
    if (!s_tmr_queue) {
        s_tmr_queue = xQueueCreate(configTIMER_QUEUE_LENGTH, sizeof(xuos_tmr_msg_t));
        if (!s_tmr_queue) {
            return pdFAIL;
        }
    }
    if (!s_tmr_task) {
        return xTaskCreatePinnedToCore(xuos_timer_task,
                                       configTIMER_SERVICE_TASK_NAME,
                                       configTIMER_TASK_STACK_DEPTH,
                                       NULL,
                                       configTIMER_TASK_PRIORITY,
                                       &s_tmr_task,
                                       tskNO_AFFINITY);
    }
    return pdPASS;
}

static TimerHandle_t timer_init_common(xuos_timer_t *t,
                                       const char *const pcTimerName,
                                       const TickType_t xTimerPeriodInTicks,
                                       const BaseType_t xAutoReload,
                                       void *const pvTimerID,
                                       TimerCallbackFunction_t pxCallbackFunction,
                                       uint8_t alloc_flags)
{
    memset(t, 0, sizeof(*t));
    t->name = pcTimerName;
    t->period = (xTimerPeriodInTicks > 0U) ? xTimerPeriodInTicks : 1U;
    t->auto_reload = xAutoReload;
    t->timer_id = pvTimerID;
    t->cb = pxCallbackFunction;
    t->alloc_flags = alloc_flags;
    return (TimerHandle_t)t;
}

TimerHandle_t xTimerCreate(const char *const pcTimerName,
                           const TickType_t xTimerPeriodInTicks,
                           const BaseType_t xAutoReload,
                           void *const pvTimerID,
                           TimerCallbackFunction_t pxCallbackFunction)
{
    xuos_timer_t *t = (xuos_timer_t *)pvPortMalloc(sizeof(xuos_timer_t));
    if (!t) {
        return NULL;
    }
    return timer_init_common(t, pcTimerName, xTimerPeriodInTicks, xAutoReload, pvTimerID, pxCallbackFunction, 0U);
}

TimerHandle_t xTimerCreateStatic(const char *const pcTimerName,
                                 const TickType_t xTimerPeriodInTicks,
                                 const BaseType_t xAutoReload,
                                 void *const pvTimerID,
                                 TimerCallbackFunction_t pxCallbackFunction,
                                 StaticTimer_t *pxTimerBuffer)
{
    if (!pxTimerBuffer) {
        return NULL;
    }
    return timer_init_common((xuos_timer_t *)pxTimerBuffer, pcTimerName, xTimerPeriodInTicks,
                             xAutoReload, pvTimerID, pxCallbackFunction, 1U);
}

BaseType_t xTimerGenericCommand(TimerHandle_t xTimer,
                                const BaseType_t xCommandID,
                                const TickType_t xOptionalValue,
                                BaseType_t *const pxHigherPriorityTaskWoken,
                                const TickType_t xTicksToWait)
{
    if (!s_tmr_queue) {
        return pdFAIL;
    }
    xuos_tmr_msg_t msg = {
        .cmd = xCommandID,
        .timer = (xuos_timer_t *)xTimer,
        .value = xOptionalValue,
        .pend_fn = NULL,
        .pend_arg1 = NULL,
        .pend_arg2 = 0U,
    };
    if (xCommandID >= tmrFIRST_FROM_ISR_COMMAND) {
        return xQueueSendFromISR(s_tmr_queue, &msg, pxHigherPriorityTaskWoken);
    }
    return xQueueSend(s_tmr_queue, &msg, xTicksToWait);
}

BaseType_t xTimerPendFunctionCall(PendedFunction_t xFunctionToPend,
                                  void *pvParameter1,
                                  uint32_t ulParameter2,
                                  TickType_t xTicksToWait)
{
    if (!s_tmr_queue) {
        return pdFAIL;
    }
    xuos_tmr_msg_t msg = {
        .cmd = tmrCOMMAND_EXECUTE_CALLBACK,
        .timer = NULL,
        .value = 0U,
        .pend_fn = xFunctionToPend,
        .pend_arg1 = pvParameter1,
        .pend_arg2 = ulParameter2,
    };
    return xQueueSend(s_tmr_queue, &msg, xTicksToWait);
}

BaseType_t IRAM_ATTR xTimerPendFunctionCallFromISR(PendedFunction_t xFunctionToPend,
                                                   void *pvParameter1,
                                                   uint32_t ulParameter2,
                                                   BaseType_t *pxHigherPriorityTaskWoken)
{
    if (!s_tmr_queue) {
        return pdFAIL;
    }
    xuos_tmr_msg_t msg = {
        .cmd = tmrCOMMAND_EXECUTE_CALLBACK_FROM_ISR,
        .timer = NULL,
        .value = 0U,
        .pend_fn = xFunctionToPend,
        .pend_arg1 = pvParameter1,
        .pend_arg2 = ulParameter2,
    };
    return xQueueSendFromISR(s_tmr_queue, &msg, pxHigherPriorityTaskWoken);
}

void *pvTimerGetTimerID(const TimerHandle_t xTimer)
{
    const xuos_timer_t *t = (const xuos_timer_t *)xTimer;
    return t ? t->timer_id : NULL;
}

void vTimerSetTimerID(TimerHandle_t xTimer, void *pvNewID)
{
    xuos_timer_t *t = (xuos_timer_t *)xTimer;
    if (t) {
        t->timer_id = pvNewID;
    }
}

BaseType_t xTimerIsTimerActive(TimerHandle_t xTimer)
{
    const xuos_timer_t *t = (const xuos_timer_t *)xTimer;
    return (t && t->active) ? pdTRUE : pdFALSE;
}

TaskHandle_t xTimerGetTimerDaemonTaskHandle(void)
{
    return s_tmr_task;
}

const char *pcTimerGetName(TimerHandle_t xTimer)
{
    const xuos_timer_t *t = (const xuos_timer_t *)xTimer;
    return t ? t->name : NULL;
}

void vTimerSetReloadMode(TimerHandle_t xTimer, const BaseType_t xAutoReload)
{
    xuos_timer_t *t = (xuos_timer_t *)xTimer;
    if (t) {
        t->auto_reload = xAutoReload;
    }
}

BaseType_t xTimerGetReloadMode(TimerHandle_t xTimer)
{
    const xuos_timer_t *t = (const xuos_timer_t *)xTimer;
    return t ? t->auto_reload : pdFALSE;
}

UBaseType_t uxTimerGetReloadMode(TimerHandle_t xTimer)
{
    return (UBaseType_t)xTimerGetReloadMode(xTimer);
}

TickType_t xTimerGetPeriod(TimerHandle_t xTimer)
{
    const xuos_timer_t *t = (const xuos_timer_t *)xTimer;
    return t ? t->period : 0U;
}

TickType_t xTimerGetExpiryTime(TimerHandle_t xTimer)
{
    const xuos_timer_t *t = (const xuos_timer_t *)xTimer;
    return t ? t->expiry : 0U;
}
