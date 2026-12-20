#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_chip_info.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "xuos_kernel.h"

static const char *TAG = "p4_xuos_idf";

#define EVT_CPU0_DONE BIT0
#define EVT_CPU1_DONE BIT1
#define EVT_IPC_DONE  BIT2

static QueueHandle_t s_msg_q;
static SemaphoreHandle_t s_sem;
static EventGroupHandle_t s_ev;
static uint32_t s_ep_a;
static uint32_t s_ep_b;

static void cpu1_worker_task(void *arg)
{
    (void)arg;
    uint32_t v = 0;
    if (xQueueReceive(s_msg_q, &v, pdMS_TO_TICKS(1000)) == pdTRUE && v == 0x58554F53U) {
        xEventGroupSetBits(s_ev, EVT_CPU1_DONE);
    }

    uint8_t buf[16] = {0};
    uint32_t tag = 0;
    uint32_t len = 0;
    while (xuos_k_chan_recv(s_ep_b, &tag, buf, sizeof(buf), &len) != XUOS_KERR_OK) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (tag == 0x42U && len == 4U && memcmp(buf, "XUOS", 4) == 0) {
        xEventGroupSetBits(s_ev, EVT_IPC_DONE);
    }
    xSemaphoreGive(s_sem);
    vTaskDelete(NULL);
}

static void cpu0_worker_task(void *arg)
{
    (void)arg;
    uint32_t v = 0x58554F53U;
    xQueueSend(s_msg_q, &v, portMAX_DELAY);
    xuos_k_chan_send(s_ep_a, 0x42U, "XUOS", 4U);
    xEventGroupSetBits(s_ev, EVT_CPU0_DONE);
    vTaskDelete(NULL);
}

void app_main(void)
{
    esp_chip_info_t info;
    esp_chip_info(&info);
    ESP_LOGI(TAG, "ESP32-P4 rev v%d.%d, cores=%d, PSRAM=%u MB",
             info.revision / 100, info.revision % 100, info.cores,
             (unsigned)(esp_psram_get_size() / (1024U * 1024U)));

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);

    gpio_config_t io_conf = {
        .pin_bit_mask = 0ULL,
        .mode = GPIO_MODE_INPUT,
    };
    (void)gpio_config(&io_conf);

    bool ok = xuos_k_selftest();
    ESP_LOGI(TAG, "xuos_k_selftest -> %s", ok ? "PASS" : "FAIL");
    ESP_LOGI(TAG, "esp_timer_get_time = %lld us", (long long)esp_timer_get_time());

    s_msg_q = xQueueCreate(4, sizeof(uint32_t));
    s_sem = xSemaphoreCreateBinary();
    s_ev = xEventGroupCreate();
    assert(xuos_k_chan_create_pair(&s_ep_a, &s_ep_b) == XUOS_KERR_OK);

    xTaskCreatePinnedToCore(cpu1_worker_task, "cpu1_worker", 4096, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(cpu0_worker_task, "cpu0_worker", 4096, NULL, 5, NULL, 0);

    EventBits_t bits = xEventGroupWaitBits(s_ev, EVT_CPU0_DONE | EVT_CPU1_DONE | EVT_IPC_DONE,
                                           pdFALSE, pdTRUE, pdMS_TO_TICKS(2000));
    if (xSemaphoreTake(s_sem, pdMS_TO_TICKS(1000)) == pdTRUE &&
        (bits & (EVT_CPU0_DONE | EVT_CPU1_DONE | EVT_IPC_DONE)) == (EVT_CPU0_DONE | EVT_CPU1_DONE | EVT_IPC_DONE)) {
        ESP_LOGI(TAG, "p4_xuos_idf dual-core + XuChannel + FreeRTOS ABI PASS");
    } else {
        ESP_LOGE(TAG, "p4_xuos_idf test FAIL (bits=0x%lx)", (unsigned long)bits);
    }

    xuos_k_chan_release(s_ep_a);
    xuos_k_chan_release(s_ep_b);
}
