#include "xuos_freertos_priv.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

typedef struct {
    uint8_t *storage;
    uint8_t *write_to;
    uint8_t *read_from;
    UBaseType_t length;
    UBaseType_t item_size;
    UBaseType_t messages_waiting;
    uint32_t tx_wait_tag;
    uint32_t rx_wait_tag;
    StaticTask_t *mutex_holder;
    UBaseType_t recursive_count;
    uint8_t queue_type;
    uint8_t alloc_flags;
    portMUX_TYPE lock;
} xuos_queue_t;

_Static_assert(sizeof(xuos_queue_t) <= sizeof(StaticQueue_t), "xuos_queue_t exceeds StaticQueue_t");

static void queue_reset_locked(xuos_queue_t *q)
{
    q->messages_waiting = 0U;
    q->write_to = q->storage;
    if (q->storage != NULL && q->item_size > 0U && q->length > 0U) {
        q->read_from = q->storage + ((q->length - 1U) * q->item_size);
    } else {
        q->read_from = q->storage;
    }
    if (q->queue_type == queueQUEUE_TYPE_MUTEX || q->queue_type == queueQUEUE_TYPE_RECURSIVE_MUTEX) {
        q->messages_waiting = 1U;
        q->mutex_holder = NULL;
        q->recursive_count = 0U;
    }
}

static void queue_copy_in_locked(xuos_queue_t *q, const void *item, BaseType_t pos)
{
    if (q->item_size == 0U) {
        if (q->queue_type == queueQUEUE_TYPE_MUTEX || q->queue_type == queueQUEUE_TYPE_RECURSIVE_MUTEX) {
            if (q->mutex_holder != NULL) {
                xTaskPriorityDisinherit((TaskHandle_t)q->mutex_holder);
                q->mutex_holder = NULL;
            }
        }
        q->messages_waiting++;
        return;
    }

    uint8_t *end = q->storage + (q->length * q->item_size);
    if (pos == queueSEND_TO_BACK) {
        memcpy(q->write_to, item, q->item_size);
        q->write_to += q->item_size;
        if (q->write_to >= end) {
            q->write_to = q->storage;
        }
        q->messages_waiting++;
    } else if (pos == queueSEND_TO_FRONT) {
        memcpy(q->read_from, item, q->item_size);
        q->read_from -= q->item_size;
        if (q->read_from < q->storage) {
            q->read_from = end - q->item_size;
        }
        q->messages_waiting++;
    } else { /* queueOVERWRITE */
        memcpy(q->storage, item, q->item_size);
        if (q->messages_waiting == 0U) {
            q->messages_waiting = 1U;
            q->write_to = q->storage + q->item_size;
            if (q->write_to >= end) {
                q->write_to = q->storage;
            }
        }
    }
}

static void queue_copy_out_locked(xuos_queue_t *q, void *buf, bool peek)
{
    if (q->item_size == 0U) {
        if (!peek) {
            q->messages_waiting--;
            if (q->queue_type == queueQUEUE_TYPE_MUTEX || q->queue_type == queueQUEUE_TYPE_RECURSIVE_MUTEX) {
                q->mutex_holder = (StaticTask_t *)pvTaskIncrementMutexHeldCount();
            }
        }
        return;
    }
    uint8_t *end = q->storage + (q->length * q->item_size);
    uint8_t *next_read = q->read_from + q->item_size;
    if (next_read >= end) {
        next_read = q->storage;
    }
    memcpy(buf, next_read, q->item_size);
    if (!peek) {
        q->read_from = next_read;
        q->messages_waiting--;
    }
}

static QueueHandle_t queue_init_common(xuos_queue_t *q,
                                       uint8_t *storage,
                                       UBaseType_t uxQueueLength,
                                       UBaseType_t uxItemSize,
                                       uint8_t ucQueueType,
                                       uint8_t alloc_flags)
{
    memset(q, 0, sizeof(*q));
    q->storage = storage;
    q->length = uxQueueLength;
    q->item_size = uxItemSize;
    q->queue_type = ucQueueType;
    q->alloc_flags = alloc_flags;
    q->tx_wait_tag = xuos_alloc_wait_tag();
    q->rx_wait_tag = xuos_alloc_wait_tag();
    portMUX_INITIALIZE(&q->lock);
    queue_reset_locked(q);
    return (QueueHandle_t)q;
}

QueueHandle_t xQueueGenericCreate(const UBaseType_t uxQueueLength,
                                  const UBaseType_t uxItemSize,
                                  const uint8_t ucQueueType)
{
    if (uxQueueLength == 0U) {
        return NULL;
    }
    xuos_queue_t *q = (xuos_queue_t *)pvPortMalloc(sizeof(xuos_queue_t));
    if (!q) {
        return NULL;
    }
    uint8_t *storage = NULL;
    if (uxItemSize > 0U) {
        storage = (uint8_t *)pvPortMalloc((size_t)uxQueueLength * (size_t)uxItemSize);
        if (!storage) {
            vPortFree(q);
            return NULL;
        }
    }
    return queue_init_common(q, storage, uxQueueLength, uxItemSize, ucQueueType, 0U);
}

QueueHandle_t xQueueGenericCreateStatic(const UBaseType_t uxQueueLength,
                                        const UBaseType_t uxItemSize,
                                        uint8_t *pucQueueStorage,
                                        StaticQueue_t *pxStaticQueue,
                                        const uint8_t ucQueueType)
{
    if (!pxStaticQueue || uxQueueLength == 0U) {
        return NULL;
    }
    if (uxItemSize > 0U && !pucQueueStorage) {
        return NULL;
    }
    return queue_init_common((xuos_queue_t *)pxStaticQueue, pucQueueStorage,
                             uxQueueLength, uxItemSize, ucQueueType, 1U);
}

BaseType_t xQueueGenericGetStaticBuffers(QueueHandle_t xQueue,
                                         uint8_t **ppucQueueStorage,
                                         StaticQueue_t **ppxStaticQueue)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    if (!q || !ppxStaticQueue) {
        return pdFALSE;
    }
    if (ppucQueueStorage) {
        *ppucQueueStorage = q->storage;
    }
    *ppxStaticQueue = (StaticQueue_t *)q;
    return pdTRUE;
}

QueueHandle_t xQueueCreateMutex(const uint8_t ucQueueType)
{
    return xQueueGenericCreate(1U, 0U, ucQueueType);
}

QueueHandle_t xQueueCreateMutexStatic(const uint8_t ucQueueType, StaticQueue_t *pxStaticQueue)
{
    return xQueueGenericCreateStatic(1U, 0U, NULL, pxStaticQueue, ucQueueType);
}

QueueHandle_t xQueueCreateCountingSemaphore(const UBaseType_t uxMaxCount, const UBaseType_t uxInitialCount)
{
    QueueHandle_t h = xQueueGenericCreate(uxMaxCount, 0U, queueQUEUE_TYPE_COUNTING_SEMAPHORE);
    if (h) {
        xuos_queue_t *q = (xuos_queue_t *)h;
        q->messages_waiting = (uxInitialCount <= uxMaxCount) ? uxInitialCount : uxMaxCount;
    }
    return h;
}

QueueHandle_t xQueueCreateCountingSemaphoreStatic(const UBaseType_t uxMaxCount,
                                                  const UBaseType_t uxInitialCount,
                                                  StaticQueue_t *pxStaticQueue)
{
    QueueHandle_t h = xQueueGenericCreateStatic(uxMaxCount, 0U, NULL, pxStaticQueue,
                                                queueQUEUE_TYPE_COUNTING_SEMAPHORE);
    if (h) {
        xuos_queue_t *q = (xuos_queue_t *)h;
        q->messages_waiting = (uxInitialCount <= uxMaxCount) ? uxInitialCount : uxMaxCount;
    }
    return h;
}

void vQueueDelete(QueueHandle_t xQueue)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    if (!q) {
        return;
    }
    xuos_wait_wake(q->rx_wait_tag, true, NULL, false);
    xuos_wait_wake(q->tx_wait_tag, true, NULL, false);
    if (q->alloc_flags == 0U) {
        if (q->storage) {
            vPortFree(q->storage);
        }
        vPortFree(q);
    }
}

BaseType_t xQueueGenericReset(QueueHandle_t xQueue, BaseType_t xNewQueue)
{
    (void)xNewQueue;
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    if (!q) {
        return pdFAIL;
    }
    portENTER_CRITICAL(&q->lock);
    queue_reset_locked(q);
    portEXIT_CRITICAL(&q->lock);
    xuos_wait_wake(q->tx_wait_tag, true, NULL, false);
    return pdPASS;
}

BaseType_t xQueueGenericSend(QueueHandle_t xQueue,
                             const void *const pvItemToQueue,
                             TickType_t xTicksToWait,
                             const BaseType_t xCopyPosition)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    configASSERT(q != NULL);

    TimeOut_t to;
    vTaskInternalSetTimeOutState(&to);
    TickType_t rem = xTicksToWait;

    for (;;) {
        portENTER_CRITICAL(&q->lock);
        if (q->messages_waiting < q->length || xCopyPosition == queueOVERWRITE) {
            queue_copy_in_locked(q, pvItemToQueue, xCopyPosition);
            portEXIT_CRITICAL(&q->lock);
            BaseType_t higher = xuos_wait_wake(q->rx_wait_tag, false, NULL, false);
            if (higher == pdTRUE) {
                xuos_yield_if_running();
            }
            return pdPASS;
        }
        if (rem == 0U) {
            portEXIT_CRITICAL(&q->lock);
            return errQUEUE_FULL;
        }
        xuos_wait_block_current(q->tx_wait_tag, rem);
        portEXIT_CRITICAL(&q->lock);

        xuos_yield_if_running();

        if (xTaskCheckForTimeOut(&to, &rem) == pdTRUE) {
            portENTER_CRITICAL(&q->lock);
            if (q->messages_waiting < q->length) {
                queue_copy_in_locked(q, pvItemToQueue, xCopyPosition);
                portEXIT_CRITICAL(&q->lock);
                xuos_wait_wake(q->rx_wait_tag, false, NULL, false);
                return pdPASS;
            }
            portEXIT_CRITICAL(&q->lock);
            return errQUEUE_FULL;
        }
    }
}

static BaseType_t queue_recv_common(QueueHandle_t xQueue,
                                    void *const pvBuffer,
                                    TickType_t xTicksToWait,
                                    bool peek,
                                    bool is_mutex_take)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    configASSERT(q != NULL);

    TimeOut_t to;
    vTaskInternalSetTimeOutState(&to);
    TickType_t rem = xTicksToWait;

    for (;;) {
        portENTER_CRITICAL(&q->lock);
        if (q->messages_waiting > 0U) {
            queue_copy_out_locked(q, pvBuffer, peek);
            portEXIT_CRITICAL(&q->lock);
            if (!peek) {
                BaseType_t higher = xuos_wait_wake(q->tx_wait_tag, false, NULL, false);
                if (higher == pdTRUE) {
                    xuos_yield_if_running();
                }
            }
            return pdPASS;
        }
        if (rem == 0U) {
            portEXIT_CRITICAL(&q->lock);
            return errQUEUE_EMPTY;
        }
        if (is_mutex_take &&
            (q->queue_type == queueQUEUE_TYPE_MUTEX || q->queue_type == queueQUEUE_TYPE_RECURSIVE_MUTEX) &&
            q->mutex_holder != NULL) {
            xTaskPriorityInherit((TaskHandle_t)q->mutex_holder);
        }
        xuos_wait_block_current(q->rx_wait_tag, rem);
        portEXIT_CRITICAL(&q->lock);

        xuos_yield_if_running();

        if (xTaskCheckForTimeOut(&to, &rem) == pdTRUE) {
            portENTER_CRITICAL(&q->lock);
            if (q->messages_waiting > 0U) {
                queue_copy_out_locked(q, pvBuffer, peek);
                portEXIT_CRITICAL(&q->lock);
                if (!peek) {
                    xuos_wait_wake(q->tx_wait_tag, false, NULL, false);
                }
                return pdPASS;
            }
            portEXIT_CRITICAL(&q->lock);
            return errQUEUE_EMPTY;
        }
    }
}

BaseType_t xQueueReceive(QueueHandle_t xQueue, void *const pvBuffer, TickType_t xTicksToWait)
{
    return queue_recv_common(xQueue, pvBuffer, xTicksToWait, false, false);
}

BaseType_t xQueuePeek(QueueHandle_t xQueue, void *const pvBuffer, TickType_t xTicksToWait)
{
    return queue_recv_common(xQueue, pvBuffer, xTicksToWait, true, false);
}

BaseType_t xQueueSemaphoreTake(QueueHandle_t xQueue, TickType_t xTicksToWait)
{
    return queue_recv_common(xQueue, NULL, xTicksToWait, false, true);
}

BaseType_t xQueueTakeMutexRecursive(QueueHandle_t xMutex, TickType_t xTicksToWait)
{
    xuos_queue_t *q = (xuos_queue_t *)xMutex;
    if (!q) {
        return pdFAIL;
    }
    StaticTask_t *cur = (StaticTask_t *)xTaskGetCurrentTaskHandle();
    if (q->mutex_holder == cur) {
        q->recursive_count++;
        return pdPASS;
    }
    BaseType_t ok = xQueueSemaphoreTake(xMutex, xTicksToWait);
    if (ok == pdPASS) {
        q->recursive_count = 1U;
    }
    return ok;
}

BaseType_t xQueueGiveMutexRecursive(QueueHandle_t xMutex)
{
    xuos_queue_t *q = (xuos_queue_t *)xMutex;
    if (!q) {
        return pdFAIL;
    }
    StaticTask_t *cur = (StaticTask_t *)xTaskGetCurrentTaskHandle();
    if (q->mutex_holder != cur) {
        return pdFAIL;
    }
    if (q->recursive_count > 1U) {
        q->recursive_count--;
        return pdPASS;
    }
    q->recursive_count = 0U;
    return xQueueGenericSend(xMutex, NULL, 0U, queueSEND_TO_BACK);
}

TaskHandle_t xQueueGetMutexHolder(QueueHandle_t xSemaphore)
{
    xuos_queue_t *q = (xuos_queue_t *)xSemaphore;
    if (!q) {
        return NULL;
    }
    portENTER_CRITICAL(&q->lock);
    TaskHandle_t holder = (TaskHandle_t)q->mutex_holder;
    portEXIT_CRITICAL(&q->lock);
    return holder;
}

TaskHandle_t IRAM_ATTR xQueueGetMutexHolderFromISR(QueueHandle_t xSemaphore)
{
    xuos_queue_t *q = (xuos_queue_t *)xSemaphore;
    return q ? (TaskHandle_t)q->mutex_holder : NULL;
}

UBaseType_t uxQueueMessagesWaiting(const QueueHandle_t xQueue)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    if (!q) {
        return 0U;
    }
    portENTER_CRITICAL(&q->lock);
    UBaseType_t w = q->messages_waiting;
    portEXIT_CRITICAL(&q->lock);
    return w;
}

UBaseType_t uxQueueSpacesAvailable(const QueueHandle_t xQueue)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    if (!q) {
        return 0U;
    }
    portENTER_CRITICAL(&q->lock);
    UBaseType_t s = (q->length >= q->messages_waiting) ? (q->length - q->messages_waiting) : 0U;
    portEXIT_CRITICAL(&q->lock);
    return s;
}

BaseType_t IRAM_ATTR xQueueGenericSendFromISR(QueueHandle_t xQueue,
                                            const void *const pvItemToQueue,
                                            BaseType_t *const pxHigherPriorityTaskWoken,
                                            const BaseType_t xCopyPosition)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    if (!q) {
        return pdFAIL;
    }
    portENTER_CRITICAL_ISR(&q->lock);
    if (q->messages_waiting >= q->length && xCopyPosition != queueOVERWRITE) {
        portEXIT_CRITICAL_ISR(&q->lock);
        return errQUEUE_FULL;
    }
    queue_copy_in_locked(q, pvItemToQueue, xCopyPosition);
    portEXIT_CRITICAL_ISR(&q->lock);
    xuos_wait_wake(q->rx_wait_tag, false, pxHigherPriorityTaskWoken, true);
    return pdPASS;
}

BaseType_t IRAM_ATTR xQueueGiveFromISR(QueueHandle_t xQueue, BaseType_t *const pxHigherPriorityTaskWoken)
{
    return xQueueGenericSendFromISR(xQueue, NULL, pxHigherPriorityTaskWoken, queueSEND_TO_BACK);
}

BaseType_t IRAM_ATTR xQueueReceiveFromISR(QueueHandle_t xQueue,
                                         void *const pvBuffer,
                                         BaseType_t *const pxHigherPriorityTaskWoken)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    if (!q) {
        return pdFAIL;
    }
    portENTER_CRITICAL_ISR(&q->lock);
    if (q->messages_waiting == 0U) {
        portEXIT_CRITICAL_ISR(&q->lock);
        return pdFAIL;
    }
    queue_copy_out_locked(q, pvBuffer, false);
    portEXIT_CRITICAL_ISR(&q->lock);
    xuos_wait_wake(q->tx_wait_tag, false, pxHigherPriorityTaskWoken, true);
    return pdPASS;
}

BaseType_t IRAM_ATTR xQueuePeekFromISR(QueueHandle_t xQueue, void *const pvBuffer)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    if (!q) {
        return pdFAIL;
    }
    portENTER_CRITICAL_ISR(&q->lock);
    if (q->messages_waiting == 0U) {
        portEXIT_CRITICAL_ISR(&q->lock);
        return pdFAIL;
    }
    queue_copy_out_locked(q, pvBuffer, true);
    portEXIT_CRITICAL_ISR(&q->lock);
    return pdPASS;
}

UBaseType_t IRAM_ATTR uxQueueMessagesWaitingFromISR(const QueueHandle_t xQueue)
{
    const xuos_queue_t *q = (const xuos_queue_t *)xQueue;
    return q ? q->messages_waiting : 0U;
}

BaseType_t IRAM_ATTR xQueueIsQueueEmptyFromISR(const QueueHandle_t xQueue)
{
    const xuos_queue_t *q = (const xuos_queue_t *)xQueue;
    return (!q || q->messages_waiting == 0U) ? pdTRUE : pdFALSE;
}

BaseType_t IRAM_ATTR xQueueIsQueueFullFromISR(const QueueHandle_t xQueue)
{
    const xuos_queue_t *q = (const xuos_queue_t *)xQueue;
    return (q && q->messages_waiting >= q->length) ? pdTRUE : pdFALSE;
}

void vQueueWaitForMessageRestricted(QueueHandle_t xQueue, TickType_t xTicksToWait, const BaseType_t xWaitIndefinitely)
{
    xuos_queue_t *q = (xuos_queue_t *)xQueue;
    if (!q) {
        return;
    }
    TickType_t wait = (xWaitIndefinitely == pdTRUE) ? portMAX_DELAY : xTicksToWait;
    portENTER_CRITICAL(&q->lock);
    if (q->messages_waiting == 0U && wait > 0U) {
        xuos_wait_block_current(q->rx_wait_tag, wait);
        portEXIT_CRITICAL(&q->lock);
        xuos_yield_if_running();
        return;
    }
    portEXIT_CRITICAL(&q->lock);
}
