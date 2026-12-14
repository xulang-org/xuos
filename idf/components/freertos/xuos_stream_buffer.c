#include "xuos_freertos_priv.h"
#include "freertos/stream_buffer.h"

typedef struct {
    size_t tail;
    size_t head;
    size_t length;
    size_t trigger_level;
    uint8_t *buffer;
    uint32_t tx_wait_tag;
    uint32_t rx_wait_tag;
    uint8_t flags; /* bit0=static, bit1=message_buffer */
    portMUX_TYPE lock;
} xuos_sb_t;

_Static_assert(sizeof(xuos_sb_t) <= sizeof(StaticStreamBuffer_t), "xuos_sb_t exceeds StaticStreamBuffer_t");

static inline size_t sb_bytes_used_locked(const xuos_sb_t *sb)
{
    if (sb->head >= sb->tail) {
        return sb->head - sb->tail;
    }
    return sb->length - sb->tail + sb->head;
}

static inline size_t sb_spaces_locked(const xuos_sb_t *sb)
{
    size_t used = sb_bytes_used_locked(sb);
    return (sb->length > used + 1U) ? (sb->length - 1U - used) : 0U;
}

static void sb_write_bytes_locked(xuos_sb_t *sb, const uint8_t *src, size_t n)
{
    size_t first = sb->length - sb->head;
    if (first > n) {
        first = n;
    }
    memcpy(sb->buffer + sb->head, src, first);
    if (n > first) {
        memcpy(sb->buffer, src + first, n - first);
    }
    sb->head = (sb->head + n) % sb->length;
}

static void sb_read_bytes_locked(xuos_sb_t *sb, uint8_t *dst, size_t n)
{
    size_t first = sb->length - sb->tail;
    if (first > n) {
        first = n;
    }
    memcpy(dst, sb->buffer + sb->tail, first);
    if (n > first) {
        memcpy(dst + first, sb->buffer, n - first);
    }
    sb->tail = (sb->tail + n) % sb->length;
}

static StreamBufferHandle_t sb_init(xuos_sb_t *sb,
                                    size_t xBufferSizeBytes,
                                    size_t xTriggerLevelBytes,
                                    BaseType_t xIsMessageBuffer,
                                    uint8_t *storage,
                                    uint8_t is_static)
{
    memset(sb, 0, sizeof(*sb));
    sb->buffer = storage;
    sb->length = xBufferSizeBytes + 1U;
    sb->trigger_level = (xTriggerLevelBytes > 0U) ? xTriggerLevelBytes : 1U;
    sb->tx_wait_tag = xuos_alloc_wait_tag();
    sb->rx_wait_tag = xuos_alloc_wait_tag();
    sb->flags = (uint8_t)((is_static ? 1U : 0U) | (xIsMessageBuffer != pdFALSE ? 2U : 0U));
    portMUX_INITIALIZE(&sb->lock);
    return (StreamBufferHandle_t)sb;
}

StreamBufferHandle_t xStreamBufferGenericCreate(size_t xBufferSizeBytes,
                                                size_t xTriggerLevelBytes,
                                                BaseType_t xIsMessageBuffer,
                                                StreamBufferCallbackFunction_t pxSendCompletedCallback,
                                                StreamBufferCallbackFunction_t pxReceiveCompletedCallback)
{
    (void)pxSendCompletedCallback;
    (void)pxReceiveCompletedCallback;
    if (xBufferSizeBytes == 0U) {
        return NULL;
    }
    xuos_sb_t *sb = (xuos_sb_t *)pvPortMalloc(sizeof(xuos_sb_t));
    uint8_t *storage = (uint8_t *)pvPortMalloc(xBufferSizeBytes + 1U);
    if (!sb || !storage) {
        vPortFree(sb);
        vPortFree(storage);
        return NULL;
    }
    return sb_init(sb, xBufferSizeBytes, xTriggerLevelBytes, xIsMessageBuffer, storage, 0U);
}

StreamBufferHandle_t xStreamBufferGenericCreateStatic(size_t xBufferSizeBytes,
                                                      size_t xTriggerLevelBytes,
                                                      BaseType_t xIsMessageBuffer,
                                                      uint8_t *const pucStreamBufferStorageArea,
                                                      StaticStreamBuffer_t *const pxStaticStreamBuffer,
                                                      StreamBufferCallbackFunction_t pxSendCompletedCallback,
                                                      StreamBufferCallbackFunction_t pxReceiveCompletedCallback)
{
    (void)pxSendCompletedCallback;
    (void)pxReceiveCompletedCallback;
    if (!pxStaticStreamBuffer || !pucStreamBufferStorageArea || xBufferSizeBytes <= 1U) {
        return NULL;
    }
    return sb_init((xuos_sb_t *)pxStaticStreamBuffer, xBufferSizeBytes - 1U, xTriggerLevelBytes,
                   xIsMessageBuffer, pucStreamBufferStorageArea, 1U);
}

BaseType_t xStreamBufferGetStaticBuffers(StreamBufferHandle_t xStreamBuffer,
                                         uint8_t **ppucStreamBufferStorageArea,
                                         StaticStreamBuffer_t **ppxStaticStreamBuffer)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    if (!sb || !ppucStreamBufferStorageArea || !ppxStaticStreamBuffer) {
        return pdFALSE;
    }
    *ppucStreamBufferStorageArea = sb->buffer;
    *ppxStaticStreamBuffer = (StaticStreamBuffer_t *)sb;
    return pdTRUE;
}

void vStreamBufferDelete(StreamBufferHandle_t xStreamBuffer)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    if (!sb) {
        return;
    }
    xuos_wait_wake(sb->rx_wait_tag, true, NULL, false);
    xuos_wait_wake(sb->tx_wait_tag, true, NULL, false);
    if ((sb->flags & 1U) == 0U) {
        vPortFree(sb->buffer);
        vPortFree(sb);
    }
}

size_t xStreamBufferSend(StreamBufferHandle_t xStreamBuffer,
                         const void *pvTxData,
                         size_t xDataLengthBytes,
                         TickType_t xTicksToWait)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    if (!sb || !pvTxData || xDataLengthBytes == 0U) {
        return 0U;
    }
    bool is_msg = (sb->flags & 2U) != 0U;
    size_t need = is_msg ? (sizeof(size_t) + xDataLengthBytes) : 1U;
    TimeOut_t to;
    vTaskInternalSetTimeOutState(&to);
    TickType_t rem = xTicksToWait;

    for (;;) {
        portENTER_CRITICAL(&sb->lock);
        size_t space = sb_spaces_locked(sb);
        if (space >= need) {
            size_t written = xDataLengthBytes;
            if (is_msg) {
                sb_write_bytes_locked(sb, (const uint8_t *)&xDataLengthBytes, sizeof(size_t));
                sb_write_bytes_locked(sb, (const uint8_t *)pvTxData, xDataLengthBytes);
            } else {
                if (written > space) {
                    written = space;
                }
                sb_write_bytes_locked(sb, (const uint8_t *)pvTxData, written);
            }
            size_t used = sb_bytes_used_locked(sb);
            portEXIT_CRITICAL(&sb->lock);
            if (used >= sb->trigger_level) {
                xuos_wait_wake(sb->rx_wait_tag, false, NULL, false);
            }
            return written;
        }
        if (rem == 0U) {
            portEXIT_CRITICAL(&sb->lock);
            return 0U;
        }
        xuos_wait_block_current(sb->tx_wait_tag, rem);
        portEXIT_CRITICAL(&sb->lock);
        xuos_yield_if_running();
        if (xTaskCheckForTimeOut(&to, &rem) == pdTRUE) {
            return 0U;
        }
    }
}

size_t IRAM_ATTR xStreamBufferSendFromISR(StreamBufferHandle_t xStreamBuffer,
                                           const void *pvTxData,
                                           size_t xDataLengthBytes,
                                           BaseType_t *const pxHigherPriorityTaskWoken)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    if (!sb || !pvTxData || xDataLengthBytes == 0U) {
        return 0U;
    }
    bool is_msg = (sb->flags & 2U) != 0U;
    portENTER_CRITICAL_ISR(&sb->lock);
    size_t space = sb_spaces_locked(sb);
    size_t written = 0U;
    if (is_msg) {
        if (space >= sizeof(size_t) + xDataLengthBytes) {
            sb_write_bytes_locked(sb, (const uint8_t *)&xDataLengthBytes, sizeof(size_t));
            sb_write_bytes_locked(sb, (const uint8_t *)pvTxData, xDataLengthBytes);
            written = xDataLengthBytes;
        }
    } else if (space > 0U) {
        written = (xDataLengthBytes > space) ? space : xDataLengthBytes;
        sb_write_bytes_locked(sb, (const uint8_t *)pvTxData, written);
    }
    size_t used = sb_bytes_used_locked(sb);
    portEXIT_CRITICAL_ISR(&sb->lock);
    if (written > 0U && used >= sb->trigger_level) {
        xuos_wait_wake(sb->rx_wait_tag, false, pxHigherPriorityTaskWoken, true);
    }
    return written;
}

size_t xStreamBufferReceive(StreamBufferHandle_t xStreamBuffer,
                            void *pvRxData,
                            size_t xBufferLengthBytes,
                            TickType_t xTicksToWait)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    if (!sb || !pvRxData || xBufferLengthBytes == 0U) {
        return 0U;
    }
    bool is_msg = (sb->flags & 2U) != 0U;
    TimeOut_t to;
    vTaskInternalSetTimeOutState(&to);
    TickType_t rem = xTicksToWait;

    for (;;) {
        portENTER_CRITICAL(&sb->lock);
        size_t avail = sb_bytes_used_locked(sb);
        if (avail > 0U) {
            size_t n = 0U;
            if (is_msg) {
                if (avail >= sizeof(size_t)) {
                    size_t msg_len = 0U;
                    size_t saved_tail = sb->tail;
                    sb_read_bytes_locked(sb, (uint8_t *)&msg_len, sizeof(size_t));
                    if (msg_len <= xBufferLengthBytes && avail >= sizeof(size_t) + msg_len) {
                        sb_read_bytes_locked(sb, (uint8_t *)pvRxData, msg_len);
                        n = msg_len;
                    } else {
                        sb->tail = saved_tail;
                        portEXIT_CRITICAL(&sb->lock);
                        return 0U;
                    }
                }
            } else {
                n = (avail > xBufferLengthBytes) ? xBufferLengthBytes : avail;
                sb_read_bytes_locked(sb, (uint8_t *)pvRxData, n);
            }
            portEXIT_CRITICAL(&sb->lock);
            if (n > 0U) {
                xuos_wait_wake(sb->tx_wait_tag, false, NULL, false);
                return n;
            }
        }
        if (rem == 0U) {
            portEXIT_CRITICAL(&sb->lock);
            return 0U;
        }
        xuos_wait_block_current(sb->rx_wait_tag, rem);
        portEXIT_CRITICAL(&sb->lock);
        xuos_yield_if_running();
        if (xTaskCheckForTimeOut(&to, &rem) == pdTRUE) {
            return 0U;
        }
    }
}

size_t IRAM_ATTR xStreamBufferReceiveFromISR(StreamBufferHandle_t xStreamBuffer,
                                              void *pvRxData,
                                              size_t xBufferLengthBytes,
                                              BaseType_t *const pxHigherPriorityTaskWoken)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    if (!sb || !pvRxData || xBufferLengthBytes == 0U) {
        return 0U;
    }
    bool is_msg = (sb->flags & 2U) != 0U;
    portENTER_CRITICAL_ISR(&sb->lock);
    size_t avail = sb_bytes_used_locked(sb);
    size_t n = 0U;
    if (avail > 0U) {
        if (is_msg) {
            if (avail >= sizeof(size_t)) {
                size_t msg_len = 0U;
                size_t saved_tail = sb->tail;
                sb_read_bytes_locked(sb, (uint8_t *)&msg_len, sizeof(size_t));
                if (msg_len <= xBufferLengthBytes && avail >= sizeof(size_t) + msg_len) {
                    sb_read_bytes_locked(sb, (uint8_t *)pvRxData, msg_len);
                    n = msg_len;
                } else {
                    sb->tail = saved_tail;
                }
            }
        } else {
            n = (avail > xBufferLengthBytes) ? xBufferLengthBytes : avail;
            sb_read_bytes_locked(sb, (uint8_t *)pvRxData, n);
        }
    }
    portEXIT_CRITICAL_ISR(&sb->lock);
    if (n > 0U) {
        xuos_wait_wake(sb->tx_wait_tag, false, pxHigherPriorityTaskWoken, true);
    }
    return n;
}

BaseType_t xStreamBufferIsFull(StreamBufferHandle_t xStreamBuffer)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    return (sb && sb_spaces_locked(sb) == 0U) ? pdTRUE : pdFALSE;
}

BaseType_t xStreamBufferIsEmpty(StreamBufferHandle_t xStreamBuffer)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    return (!sb || sb_bytes_used_locked(sb) == 0U) ? pdTRUE : pdFALSE;
}

BaseType_t xStreamBufferReset(StreamBufferHandle_t xStreamBuffer)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    if (!sb) {
        return pdFAIL;
    }
    portENTER_CRITICAL(&sb->lock);
    sb->head = 0U;
    sb->tail = 0U;
    portEXIT_CRITICAL(&sb->lock);
    return pdPASS;
}

size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t xStreamBuffer)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    return sb ? sb_spaces_locked(sb) : 0U;
}

size_t xStreamBufferBytesAvailable(StreamBufferHandle_t xStreamBuffer)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    return sb ? sb_bytes_used_locked(sb) : 0U;
}

BaseType_t xStreamBufferSetTriggerLevel(StreamBufferHandle_t xStreamBuffer, size_t xTriggerLevelBytes)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    if (!sb || xTriggerLevelBytes == 0U || xTriggerLevelBytes >= sb->length) {
        return pdFALSE;
    }
    sb->trigger_level = xTriggerLevelBytes;
    return pdTRUE;
}

BaseType_t IRAM_ATTR xStreamBufferSendCompletedFromISR(StreamBufferHandle_t xStreamBuffer, BaseType_t *pxHigherPriorityTaskWoken)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    return sb ? xuos_wait_wake(sb->rx_wait_tag, false, pxHigherPriorityTaskWoken, true) : pdFALSE;
}

BaseType_t IRAM_ATTR xStreamBufferReceiveCompletedFromISR(StreamBufferHandle_t xStreamBuffer, BaseType_t *pxHigherPriorityTaskWoken)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    return sb ? xuos_wait_wake(sb->tx_wait_tag, false, pxHigherPriorityTaskWoken, true) : pdFALSE;
}

size_t xStreamBufferNextMessageLengthBytes(StreamBufferHandle_t xStreamBuffer)
{
    xuos_sb_t *sb = (xuos_sb_t *)xStreamBuffer;
    if (!sb || (sb->flags & 2U) == 0U) {
        return 0U;
    }
    portENTER_CRITICAL(&sb->lock);
    size_t avail = sb_bytes_used_locked(sb);
    size_t msg_len = 0U;
    if (avail >= sizeof(size_t)) {
        size_t saved_tail = sb->tail;
        sb_read_bytes_locked(sb, (uint8_t *)&msg_len, sizeof(size_t));
        sb->tail = saved_tail;
    }
    portEXIT_CRITICAL(&sb->lock);
    return msg_len;
}
