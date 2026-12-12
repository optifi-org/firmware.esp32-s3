/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_image_format.h"
#include "esp_flash.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "optifi_config.h"
#include "optifi_control.h"
#include "optifi_usb.h"
#include "wifi_status.h"
#include "bridge.h"

static const char *TAG = "optifi_main";

static void read_flash_metrics(uint32_t *out_app_bytes, uint32_t *out_part_bytes, uint32_t *out_flash_bytes) {
    *out_app_bytes = 0;
    *out_part_bytes = 0;
    *out_flash_bytes = 0;

    uint32_t chip_flash = 0;
    if (esp_flash_get_size(NULL, &chip_flash) == ESP_OK) {
        *out_flash_bytes = chip_flash;
    }

    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running) {
        *out_part_bytes = running->size;
        esp_partition_pos_t pos = {
            .offset = running->address,
            .size = running->size,
        };
        esp_image_metadata_t meta = {0};
        if (esp_image_get_metadata(&pos, &meta) == ESP_OK) {
            *out_app_bytes = meta.image_len;
        }
    }
}

void app_main(void) {
    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);
    esp_netif_init();
    esp_event_loop_create_default();

    uint32_t app_bytes = 0;
    uint32_t part_bytes = 0;
    uint32_t flash_bytes = 0;
    read_flash_metrics(&app_bytes, &part_bytes, &flash_bytes);

    QueueHandle_t rx_q = xQueueCreate(64, sizeof(optifi_usb_rx_batch_t *));
    if (!rx_q) {
        ESP_LOGE(TAG, "Failed to create USB RX Queue");
        return;
    }

    s_wifi_to_usb_queue = xQueueCreate(64, sizeof(void *));
    optifi_usb_start(rx_q);
    init_usb_netif();
    optifi_wifi_start();

    find_lwip_netifs();

    // Hot Data-Plane: pinned exclusively to Core 1 at high RTOS priority.
    TaskHandle_t urx_task = NULL;
    TaskHandle_t utx_task = NULL;
    xTaskCreatePinnedToCore(
        usb_processing_task, "urx", OPTIFI_URX_TASK_STACK, rx_q, OPTIFI_DATA_TASK_PRIO, &urx_task, OPTIFI_DATA_CORE_ID);
    xTaskCreatePinnedToCore(
        usb_tx_task, "utx", OPTIFI_UTX_TASK_STACK, NULL, OPTIFI_DATA_TASK_PRIO, &utx_task, OPTIFI_DATA_CORE_ID);

    // Cold / On-Demand Control & Telemetry Service: segregated to Core 0 at low priority.
    const optifi_ctrl_init_t ctrl_init = {
        .urx_task = urx_task,
        .utx_task = utx_task,
        .app_bytes = app_bytes,
        .part_bytes = part_bytes,
        .flash_bytes = flash_bytes,
    };
    ESP_ERROR_CHECK(optifi_control_start(&ctrl_init));

    // Reclaim app_main stack back to Internal SRAM once data and control planes are active.
    vTaskDelete(NULL);
}
