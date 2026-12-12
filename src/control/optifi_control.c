/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include "optifi_control.h"
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "bridge.h"
#include "nat.h"
#include "optifi_config.h"
#include "optifi_usb.h"
#include "wifi_status.h"

static optifi_ctrl_init_t s_ctrl_cfg = {0};

static void apply_power_mode_setting(uint8_t mode) {
    if (mode == OPTIFI_MODE_PERFORMANCE) {
        esp_wifi_set_ps(WIFI_PS_NONE);
    } else if (mode == OPTIFI_MODE_BALANCED) {
        esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    } else if (mode == OPTIFI_MODE_SAVER) {
        esp_wifi_set_ps(WIFI_PS_MAX_MODEM);
    }
    optifi_usb_send_log_bin(OPTIFI_LOG_LVL_INFO, OPTIFI_LOG_TAG_USB, OPTIFI_EVT_ESP_USB_MODE, mode, 0, 0);
}

static void emit_scan_results_on_demand(void) {
    const size_t buf_cap = 2 + OPTIFI_MAX_SCAN_AP * sizeof(optifi_bin_scan_entry_t);
    uint8_t *scan_buf = (uint8_t *)heap_caps_malloc(buf_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!scan_buf) {
        scan_buf = (uint8_t *)heap_caps_malloc(buf_cap, MALLOC_CAP_DEFAULT);
    }
    if (!scan_buf) {
        return;
    }

    size_t scan_len = 0;
    if (optifi_wifi_consume_scan_results_bin(scan_buf, buf_cap, &scan_len) && scan_len > 0) {
        optifi_usb_send_scan_bin(scan_buf, scan_len);
    }
    heap_caps_free(scan_buf);
}

static void emit_sys_stats(void) {
    const uint32_t urx_hwm = s_ctrl_cfg.urx_task ? (uint32_t)uxTaskGetStackHighWaterMark(s_ctrl_cfg.urx_task) : 0U;
    const uint32_t utx_hwm = s_ctrl_cfg.utx_task ? (uint32_t)uxTaskGetStackHighWaterMark(s_ctrl_cfg.utx_task) : 0U;
    const uint32_t ctrl_hwm = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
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
        .app_bytes = s_ctrl_cfg.app_bytes,
        .part_bytes = s_ctrl_cfg.part_bytes,
        .flash_bytes = s_ctrl_cfg.flash_bytes,
        .uptime_ms = (uint32_t)(esp_timer_get_time() / 1000ULL),
        .cpu_mhz = (uint16_t)esp_rom_get_cpu_ticks_per_us(),
        .urx_stack_hwm = (uint16_t)(urx_hwm > UINT16_MAX ? UINT16_MAX : urx_hwm),
        .utx_stack_hwm = (uint16_t)(utx_hwm > UINT16_MAX ? UINT16_MAX : utx_hwm),
        .main_stack_hwm = (uint16_t)(ctrl_hwm > UINT16_MAX ? UINT16_MAX : ctrl_hwm),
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

static void control_service_task(void *pvParameters) {
    (void)pvParameters;
    extern uint32_t g_rx_cnt;
    extern uint32_t g_tx_cnt;

    optifi_bin_wifi_cfg_t pending_cfg;
    bool hooked_wifi = false;
    bool sent_boot_log = false;
    uint32_t elapsed_ms = 0;

    while (1) {
        if (!sent_boot_log) {
            optifi_usb_send_log_bin(
                OPTIFI_LOG_LVL_INFO,
                OPTIFI_LOG_TAG_CORE,
                OPTIFI_EVT_ESP_BOOT,
                (int32_t)s_ctrl_cfg.app_bytes,
                (int32_t)s_ctrl_cfg.part_bytes,
                (int32_t)s_ctrl_cfg.flash_bytes);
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

        uint8_t next_mode = 0;
        if (optifi_usb_consume_power_mode(&next_mode)) {
            apply_power_mode_setting(next_mode);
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

        emit_scan_results_on_demand();

        if (elapsed_ms % OPTIFI_CTRL_WIFI_INTERVAL_MS == 0) {
            optifi_bin_wifi_status_t wifi_bin;
            optifi_wifi_get_bin_info(&wifi_bin, g_rx_cnt, g_tx_cnt);
            optifi_usb_send_wifi_bin(&wifi_bin);
        }

        if (elapsed_ms % OPTIFI_CTRL_SYS_INTERVAL_MS == 0) {
            emit_sys_stats();
        }

        if (elapsed_ms % OPTIFI_CTRL_LOG_INTERVAL_MS == 0) {
            optifi_usb_send_log_bin(
                OPTIFI_LOG_LVL_INFO,
                OPTIFI_LOG_TAG_CORE,
                OPTIFI_EVT_ESP_STATS,
                (int32_t)g_rx_cnt,
                (int32_t)g_tx_cnt,
                optifi_wifi_is_connected() ? 1 : 0);
        }

        elapsed_ms += OPTIFI_CTRL_TICK_MS;
        vTaskDelay(pdMS_TO_TICKS(OPTIFI_CTRL_TICK_MS));
    }
}

esp_err_t optifi_control_start(const optifi_ctrl_init_t *init) {
    if (init) {
        s_ctrl_cfg = *init;
    } else {
        memset(&s_ctrl_cfg, 0, sizeof(s_ctrl_cfg));
    }

    BaseType_t ok = xTaskCreatePinnedToCore(
        control_service_task,
        "ctrl_svc",
        OPTIFI_CTRL_TASK_STACK,
        NULL,
        OPTIFI_CTRL_TASK_PRIO,
        NULL,
        OPTIFI_CTRL_CORE_ID);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
