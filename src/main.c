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
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "optifi_config.h"
#include "optifi_usb.h"
#include "wifi_status.h"
#include "bridge.h"

static const char *TAG = "optifi_main";

void app_main(void) {
    nvs_flash_init();
    esp_netif_init();
    esp_event_loop_create_default();

    QueueHandle_t rx_q = xQueueCreate(32, sizeof(optifi_usb_rx_batch_t *));
    if (!rx_q) { 
        ESP_LOGE(TAG, "Failed to create USB RX Queue"); 
        return; 
    }
    
    s_wifi_to_usb_queue = xQueueCreate(32, sizeof(void*));
    optifi_usb_start(rx_q);
    init_usb_netif();
    optifi_wifi_start();

    while (!optifi_wifi_is_connected()) {
        vTaskDelay(100);
    }

    esp_netif_set_default_netif(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"));
    find_lwip_netifs();
    
    xTaskCreatePinnedToCore(usb_processing_task, "urx", 4096, rx_q, 20, NULL, 1);
    xTaskCreatePinnedToCore(usb_tx_task, "utx", 4096, NULL, 20, NULL, 1);

    extern uint32_t g_rx_cnt;
    extern uint32_t g_tx_cnt;

    while (1) {
        ESP_LOGI(TAG, "STATS | RX:%lu | TX:%lu", g_rx_cnt, g_tx_cnt);
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
