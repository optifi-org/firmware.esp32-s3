/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "optifi_config.h"

typedef struct __attribute__((packed)) {
    size_t length;
    uint8_t bytes[OPTIFI_USB_MAX_RX_BATCH_SIZE];
} optifi_usb_rx_batch_t;

// Static PSRAM/SRAM buffer pool (zero malloc/free per packet)
optifi_usb_rx_batch_t* optifi_alloc_batch(void);
void optifi_free_batch(optifi_usb_rx_batch_t* batch);

esp_err_t optifi_usb_start(QueueHandle_t receive_queue);
void optifi_usb_send_data_frame(const uint8_t *data, size_t len);
void optifi_usb_send_data_frame_batched(const uint8_t *data, size_t len, bool flush_now);
void optifi_usb_flush(void);
void optifi_usb_send_status_frame(const char *status_text);
void optifi_usb_send_log_bin(uint8_t level, uint8_t tag_id, uint16_t event_id,
                             int32_t arg0, int32_t arg1, int32_t arg2);
void optifi_usb_send_wifi_bin(const optifi_bin_wifi_status_t *wifi);
void optifi_usb_send_sys_bin(const optifi_bin_sys_stats_t *sys);
void optifi_usb_send_scan_bin(const uint8_t *payload, size_t len);
bool optifi_usb_consume_scan_request(void);
bool optifi_usb_consume_wifi_cfg(optifi_bin_wifi_cfg_t *out_cfg);
bool optifi_usb_consume_forget_wifi(void);
bool optifi_usb_consume_power_mode(uint8_t *out_mode);
uint16_t optifi_usb_pool_free_slots(void);
uint32_t optifi_usb_pool_drops_total(void);
uint8_t optifi_usb_get_power_mode(void);
void optifi_usb_flush_pending_events(void);
