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

// Helper to manage memory for batches
optifi_usb_rx_batch_t* optifi_alloc_batch(void);
void optifi_free_batch(optifi_usb_rx_batch_t* batch);

esp_err_t optifi_usb_start(QueueHandle_t receive_queue);
void optifi_usb_send_data_frame(const uint8_t *data, size_t len);
void optifi_usb_send_status_frame(const char *status_text);
bool optifi_usb_consume_scan_request(void);
