/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#ifndef OPTIFI_BRIDGE_H
#define OPTIFI_BRIDGE_H

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

extern QueueHandle_t s_wifi_to_usb_queue;

esp_netif_t* init_usb_netif(void);
void find_lwip_netifs(void);
void usb_processing_task(void *pvParameters);
void usb_tx_task(void *pvParameters);

#endif // OPTIFI_BRIDGE_H
