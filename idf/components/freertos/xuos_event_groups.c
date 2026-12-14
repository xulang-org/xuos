#include "xuos_freertos_priv.h"
#include "freertos/event_groups.h"
#include "freertos/timers.h"

#ifdef xEventGroupClearBitsFromISR
#undef xEventGroupClearBitsFromISR
#endif
#ifdef xEventGroupSetBitsFromISR
#undef xEventGroupSetBitsFromISR
#endif

typedef struct {
    EventBits_t bits;
    uint32_t wait_tag;
    uint8_t alloc_flags;
    portMUX_TYPE lock;
} xuos_event_group_t;

_Static_assert(sizeof(xuos_event_group_t) <= sizeof(StaticEventGroup_t), "xuos_event_group_t exceeds StaticEventGroup_t");

static EventGroupHandle_t eg_init(xuos_event_group_t *eg, uint8_t alloc_flags)
{
    memset(eg, 0, sizeof(*eg));
    eg->wait_tag = xuos_alloc_wait_tag();
    eg->alloc_flags = alloc_flags;
    portMUX_INITIALIZE(&eg->lock);
    return (EventGroupHandle_t)eg;
}

EventGroupHandle_t xEventGroupCreate(void)
{
    xuos_event_group_t *eg = (xuos_event_group_t *)pvPortMalloc(sizeof(xuos_event_group_t));
    if (!eg) {
        return NULL;
    }
    return eg_init(eg, 0U);
}

EventGroupHandle_t xEventGroupCreateStatic(StaticEventGroup_t *pxEventGroupBuffer)
{
    if (!pxEventGroupBuffer) {
        return NULL;
    }
    return eg_init((xuos_event_group_t *)pxEventGroupBuffer, 1U);
}

BaseType_t xEventGroupGetStaticBuffer(EventGroupHandle_t xEventGroup, StaticEventGroup_t **ppxEventGroupBuffer)
{
    if (!xEventGroup || !ppxEventGroupBuffer) {
        return pdFALSE;
    }
    *ppxEventGroupBuffer = (StaticEventGroup_t *)xEventGroup;
    return pdTRUE;
}

static bool eg_condition_met(EventBits_t current, EventBits_t mask, BaseType_t wait_for_all)
{
    if (wait_for_all != pdFALSE) {
        return (current & mask) == mask;
    }
    return (current & mask) != 0U;
}

EventBits_t xEventGroupWaitBits(EventGroupHandle_t xEventGroup,
                                const EventBits_t uxBitsToWaitFor,
                                const BaseType_t xClearOnExit,
                                const BaseType_t xWaitForAllBits,
                                TickType_t xTicksToWait)
{
    xuos_event_group_t *eg = (xuos_event_group_t *)xEventGroup;
    if (!eg || uxBitsToWaitFor == 0U) {
        return 0U;
    }

    TimeOut_t to;
    vTaskInternalSetTimeOutState(&to);
    TickType_t rem = xTicksToWait;

    for (;;) {
        portENTER_CRITICAL(&eg->lock);
        EventBits_t cur = eg->bits;
        if (eg_condition_met(cur, uxBitsToWaitFor, xWaitForAllBits)) {
            if (xClearOnExit != pdFALSE) {
                eg->bits &= ~uxBitsToWaitFor;
            }
            portEXIT_CRITICAL(&eg->lock);
            return cur;
        }
        if (rem == 0U) {
            portEXIT_CRITICAL(&eg->lock);
            return cur;
        }
        xuos_wait_block_current(eg->wait_tag, rem);
        portEXIT_CRITICAL(&eg->lock);

        xuos_yield_if_running();

        if (xTaskCheckForTimeOut(&to, &rem) == pdTRUE) {
            portENTER_CRITICAL(&eg->lock);
            EventBits_t final = eg->bits;
            if (eg_condition_met(final, uxBitsToWaitFor, xWaitForAllBits) && xClearOnExit != pdFALSE) {
                eg->bits &= ~uxBitsToWaitFor;
            }
            portEXIT_CRITICAL(&eg->lock);
            return final;
        }
    }
}

EventBits_t xEventGroupClearBits(EventGroupHandle_t xEventGroup, const EventBits_t uxBitsToClear)
{
    xuos_event_group_t *eg = (xuos_event_group_t *)xEventGroup;
    if (!eg) {
        return 0U;
    }
    portENTER_CRITICAL(&eg->lock);
    EventBits_t prev = eg->bits;
    eg->bits = prev & ~uxBitsToClear;
    portEXIT_CRITICAL(&eg->lock);
    return prev;
}

BaseType_t IRAM_ATTR xEventGroupClearBitsFromISR(EventGroupHandle_t xEventGroup, const EventBits_t uxBitsToClear)
{
    xuos_event_group_t *eg = (xuos_event_group_t *)xEventGroup;
    if (!eg) {
        return pdFAIL;
    }
    portENTER_CRITICAL_ISR(&eg->lock);
    eg->bits &= ~uxBitsToClear;
    portEXIT_CRITICAL_ISR(&eg->lock);
    return pdPASS;
}

EventBits_t IRAM_ATTR xEventGroupGetBitsFromISR(EventGroupHandle_t xEventGroup)
{
    xuos_event_group_t *eg = (xuos_event_group_t *)xEventGroup;
    if (!eg) {
        return 0U;
    }
    portENTER_CRITICAL_ISR(&eg->lock);
    EventBits_t b = eg->bits;
    portEXIT_CRITICAL_ISR(&eg->lock);
    return b;
}

EventBits_t xEventGroupSetBits(EventGroupHandle_t xEventGroup, const EventBits_t uxBitsToSet)
{
    xuos_event_group_t *eg = (xuos_event_group_t *)xEventGroup;
    if (!eg) {
        return 0U;
    }
    portENTER_CRITICAL(&eg->lock);
    eg->bits |= uxBitsToSet;
    EventBits_t cur = eg->bits;
    portEXIT_CRITICAL(&eg->lock);

    if (xuos_wait_wake(eg->wait_tag, true, NULL, false) == pdTRUE) {
        xuos_yield_if_running();
    }
    return cur;
}

EventBits_t xEventGroupSync(EventGroupHandle_t xEventGroup,
                            const EventBits_t uxBitsToSet,
                            const EventBits_t uxBitsToWaitFor,
                            TickType_t xTicksToWait)
{
    xuos_event_group_t *eg = (xuos_event_group_t *)xEventGroup;
    if (!eg) {
        return 0U;
    }
    portENTER_CRITICAL(&eg->lock);
    eg->bits |= uxBitsToSet;
    portEXIT_CRITICAL(&eg->lock);
    xuos_wait_wake(eg->wait_tag, true, NULL, false);
    return xEventGroupWaitBits(xEventGroup, uxBitsToWaitFor, pdTRUE, pdTRUE, xTicksToWait);
}

BaseType_t IRAM_ATTR xEventGroupSetBitsFromISR(EventGroupHandle_t xEventGroup,
                                               const EventBits_t uxBitsToSet,
                                               BaseType_t *pxHigherPriorityTaskWoken)
{
    xuos_event_group_t *eg = (xuos_event_group_t *)xEventGroup;
    if (!eg) {
        return pdFAIL;
    }
    portENTER_CRITICAL_ISR(&eg->lock);
    eg->bits |= uxBitsToSet;
    portEXIT_CRITICAL_ISR(&eg->lock);
    xuos_wait_wake(eg->wait_tag, true, pxHigherPriorityTaskWoken, true);
    return pdPASS;
}

void vEventGroupSetBitsCallback(void *pvEventGroup, const uint32_t ulBitsToSet)
{
    xEventGroupSetBits((EventGroupHandle_t)pvEventGroup, (EventBits_t)ulBitsToSet);
}

void vEventGroupClearBitsCallback(void *pvEventGroup, const uint32_t ulBitsToClear)
{
    xEventGroupClearBits((EventGroupHandle_t)pvEventGroup, (EventBits_t)ulBitsToClear);
}

void vEventGroupDelete(EventGroupHandle_t xEventGroup)
{
    xuos_event_group_t *eg = (xuos_event_group_t *)xEventGroup;
    if (!eg) {
        return;
    }
    xuos_wait_wake(eg->wait_tag, true, NULL, false);
    if (eg->alloc_flags == 0U) {
        vPortFree(eg);
    }
}
