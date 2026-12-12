/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_image_format.h"
#include "esp_flash.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "optifi_config.h"
#include "optifi_usb.h"
#include "wifi_status.h"
#include "bridge.h"
#include "nat.h"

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

    // Start USB bridge tasks immediately so host ARP & status telemetry operate even while Wi-Fi associates.
    find_lwip_netifs();
    TaskHandle_t urx_task = NULL;
    TaskHandle_t utx_task = NULL;
    xTaskCreatePinnedToCore(usb_processing_task, "urx", 6144, rx_q, 20, &urx_task, 1);
    xTaskCreatePinnedToCore(usb_tx_task, "utx", 4096, NULL, 20, &utx_task, 1);

    extern uint32_t g_rx_cnt;
    extern uint32_t g_tx_cnt;
    uint8_t scan_bin_buf[2 + OPTIFI_MAX_SCAN_AP * sizeof(optifi_bin_scan_entry_t)];
    optifi_bin_wifi_cfg_t pending_cfg;
    bool hooked_wifi = false;
    bool sent_boot_log = false;
    uint32_t loop_ticks = 0;

    while (1) {
        if (!sent_boot_log) {
            optifi_usb_send_log_bin(
                OPTIFI_LOG_LVL_INFO,
                OPTIFI_LOG_TAG_CORE,
                OPTIFI_EVT_ESP_BOOT,
                (int32_t)app_bytes,
                (int32_t)part_bytes,
                (int32_t)flash_bytes);
            sent_boot_log = true;
        }

        if (optifi_wifi_is_connected()) {
            if (!hooked_wifi) {
                esp_netif_set_default_netif(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"));
                find_lwip_netifs();
                hooked_wifi = true;
            }
        } else {
            hooked_wifi = false;
        }

        optifi_usb_flush_pending_events();

        bool wifi_conn = false;
        bool wifi_disc = false;
        int disc_reason = 0;
        int conn_rssi = 0;
        uint8_t conn_ip[4] = {0};
        if (optifi_wifi_consume_events(&wifi_conn, &wifi_disc, &disc_reason, &conn_rssi, conn_ip)) {
            if (wifi_disc) {
                optifi_usb_send_log_bin(
                    OPTIFI_LOG_LVL_WARN,
                    OPTIFI_LOG_TAG_WIFI,
                    OPTIFI_EVT_ESP_WIFI_DISC,
                    disc_reason,
                    0,
                    0);
            }
            if (wifi_conn) {
                int32_t packed_ip = 0;
                memcpy(&packed_ip, conn_ip, 4);
                optifi_usb_send_log_bin(
                    OPTIFI_LOG_LVL_INFO,
                    OPTIFI_LOG_TAG_WIFI,
                    OPTIFI_EVT_ESP_WIFI_CONN,
                    packed_ip,
                    conn_rssi,
                    0);
            }
        }

        if (optifi_usb_consume_wifi_cfg(&pending_cfg)) {
            esp_err_t cfg_err = optifi_wifi_connect_dynamic(
                pending_cfg.ssid,
                pending_cfg.password,
                pending_cfg.save_nvs != 0);
            optifi_usb_send_log_bin(
                cfg_err == ESP_OK ? OPTIFI_LOG_LVL_INFO : OPTIFI_LOG_LVL_ERR,
                OPTIFI_LOG_TAG_WIFI,
                OPTIFI_EVT_ESP_WIFI_CFG,
                (int32_t)optifi_wifi_get_cred_source(),
                (int32_t)strlen(pending_cfg.ssid),
                (int32_t)cfg_err);
        }

        if (optifi_usb_consume_forget_wifi()) {
            esp_err_t f_err = optifi_wifi_forget_saved();
            optifi_usb_send_log_bin(
                OPTIFI_LOG_LVL_INFO,
                OPTIFI_LOG_TAG_WIFI,
                OPTIFI_EVT_ESP_WIFI_CFG,
                OPTIFI_CRED_SRC_NONE,
                0,
                (int32_t)f_err);
        }

        if (optifi_usb_consume_scan_request() || optifi_wifi_needs_initial_scan()) {
            optifi_usb_send_log_bin(
                OPTIFI_LOG_LVL_INFO,
                OPTIFI_LOG_TAG_WIFI,
                OPTIFI_EVT_ESP_WIFI_SCAN_REQ,
                0,
                0,
                0);
            optifi_wifi_scan();
        }

        size_t scan_bin_len = 0;
        if (optifi_wifi_consume_scan_results_bin(scan_bin_buf, sizeof(scan_bin_buf), &scan_bin_len)) {
            optifi_usb_send_scan_bin(scan_bin_buf, scan_bin_len);
        }

        if (loop_ticks % 2 == 0) {
            optifi_bin_wifi_status_t wifi_bin;
            optifi_wifi_get_bin_info(&wifi_bin, g_rx_cnt, g_tx_cnt);
            optifi_usb_send_wifi_bin(&wifi_bin);
        }

        if (loop_ticks % 4 == 0) {
            const uint32_t urx_hwm = urx_task ? (uint32_t)uxTaskGetStackHighWaterMark(urx_task) : 0U;
            const uint32_t utx_hwm = utx_task ? (uint32_t)uxTaskGetStackHighWaterMark(utx_task) : 0U;
            const uint32_t main_hwm = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
            const uint32_t total_drops = optifi_usb_pool_drops_total();
            optifi_bin_sys_stats_t sys_bin = {
                .int_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                .int_total = (uint32_t)heap_caps_get_total_size(MALLOC_CAP_INTERNAL),
                .int_min_free = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                .int_largest_blk = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                .dma_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
                .psram_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                .psram_total = (uint32_t)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
                .psram_min_free = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
                .app_bytes = app_bytes,
                .part_bytes = part_bytes,
                .flash_bytes = flash_bytes,
                .uptime_ms = (uint32_t)(esp_timer_get_time() / 1000ULL),
                .cpu_mhz = (uint16_t)esp_rom_get_cpu_ticks_per_us(),
                .urx_stack_hwm = (uint16_t)(urx_hwm > UINT16_MAX ? UINT16_MAX : urx_hwm),
                .utx_stack_hwm = (uint16_t)(utx_hwm > UINT16_MAX ? UINT16_MAX : utx_hwm),
                .main_stack_hwm = (uint16_t)(main_hwm > UINT16_MAX ? UINT16_MAX : main_hwm),
                .usb_pool_free = optifi_usb_pool_free_slots(),
                .usb_pool_total = OPTIFI_USB_POOL_SLOTS,
                .nat_active = nat_active_count(),
                .pool_drops = (uint16_t)(total_drops > UINT16_MAX ? UINT16_MAX : total_drops),
                .power_mode = optifi_usb_get_power_mode(),
                .wifi_channel = optifi_wifi_get_channel(),
                .cred_source = optifi_wifi_get_cred_source(),
                .reserved = 0,
            };
            optifi_usb_send_sys_bin(&sys_bin);
        }

        if (loop_ticks % 10 == 0) {
            optifi_usb_send_log_bin(
                OPTIFI_LOG_LVL_INFO,
                OPTIFI_LOG_TAG_CORE,
                OPTIFI_EVT_ESP_STATS,
                (int32_t)g_rx_cnt,
                (int32_t)g_tx_cnt,
                optifi_wifi_is_connected() ? 1 : 0);
        }

        loop_ticks++;
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
