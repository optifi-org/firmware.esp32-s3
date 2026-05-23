#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "optifi_usb.h"
#include "packet_inspector.h"
#include "wifi_status.h"

static const char *TAG = "optifi_fw";

void app_main(void)
{
    ESP_LOGI(TAG, "OptiFi Windows demo firmware starting.");
    ESP_LOGI(TAG, "Mode: USB OUT receive, UART inspection, WiFi status; USB IN is deferred.");

    QueueHandle_t receive_queue = xQueueCreate(8, sizeof(optifi_usb_rx_batch_t));
    if (receive_queue == NULL) {
        ESP_LOGE(TAG, "Unable to allocate USB receive queue");
        return;
    }

    ESP_ERROR_CHECK(optifi_wifi_start());
    ESP_ERROR_CHECK(optifi_usb_start(receive_queue));

    while (1) {
        optifi_usb_rx_batch_t batch;
        if (xQueueReceive(receive_queue, &batch, portMAX_DELAY) == pdTRUE) {
            optifi_inspect_usb_batch(&batch);
        }
    }
}
