/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"

typedef struct {
    bool connected;
    int last_reason;
    int rssi;
    char ssid[33];
    char ip_str[16];
} optifi_wifi_info_t;

esp_err_t optifi_wifi_start(void);
bool optifi_wifi_is_connected(void);
esp_err_t optifi_wifi_scan(void);
bool optifi_wifi_consume_scan_results(char *out_csv, size_t out_cap);
void optifi_wifi_get_info(optifi_wifi_info_t *out_info);
esp_netif_t* optifi_wifi_get_netif(void);
