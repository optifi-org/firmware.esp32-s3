/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_image_format.h"
#include "esp_flash.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "optifi_config.h"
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
    nvs_flash_init();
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

    // Start USB bridge tasks immediately so host ARP & status telemetry operate even while Wi-Fi associates.
    find_lwip_netifs();
    xTaskCreatePinnedToCore(usb_processing_task, "urx", 4096, rx_q, 20, NULL, 1);
    xTaskCreatePinnedToCore(usb_tx_task, "utx", 4096, NULL, 20, NULL, 1);

    extern uint32_t g_rx_cnt;
    extern uint32_t g_tx_cnt;
    char status_buf[256];
    char scan_buf[256];
    bool hooked_wifi = false;
    uint32_t loop_ticks = 0;

    while (1) {
        if (optifi_wifi_is_connected()) {
            if (!hooked_wifi) {
                esp_netif_set_default_netif(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"));
                find_lwip_netifs();
                hooked_wifi = true;
            }
        } else {
            hooked_wifi = false;
        }

        if (optifi_usb_consume_scan_request()) {
            optifi_wifi_scan();
        }

        if (optifi_wifi_consume_scan_results(scan_buf, sizeof(scan_buf))) {
            char list_msg[300];
            snprintf(list_msg, sizeof(list_msg), "WIFI_LIST|%s", scan_buf);
            optifi_usb_send_status_frame(list_msg);
        }

        if (loop_ticks % 2 == 0) {
            optifi_wifi_info_t info;
            optifi_wifi_get_info(&info);
            snprintf(
                status_buf,
                sizeof(status_buf),
                "WIFI_STATUS|%d|%s|%s|%d|%d|%lu|%lu",
                info.connected ? 1 : 0,
                info.ssid,
                info.ip_str,
                info.rssi,
                info.last_reason,
                (unsigned long)g_rx_cnt,
                (unsigned long)g_tx_cnt);
            optifi_usb_send_status_frame(status_buf);
        }

        if (loop_ticks % 4 == 0) {
            const size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
            const size_t int_total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
            const size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
            const size_t psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
            snprintf(
                status_buf,
                sizeof(status_buf),
                "ESP_SYS|%u|%u|%u|%u|%lu|%lu|%lu",
                (unsigned)int_free,
                (unsigned)int_total,
                (unsigned)psram_free,
                (unsigned)psram_total,
                (unsigned long)app_bytes,
                (unsigned long)part_bytes,
                (unsigned long)flash_bytes);
            optifi_usb_send_status_frame(status_buf);
        }

        if (loop_ticks % 10 == 0) {
            ESP_LOGI(
                TAG,
                "STATS | RX:%lu | TX:%lu | WIFI:%d | HEAP:%u/%u",
                g_rx_cnt,
                g_tx_cnt,
                optifi_wifi_is_connected() ? 1 : 0,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        }

        loop_ticks++;
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
