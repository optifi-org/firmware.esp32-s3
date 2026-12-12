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
#include "optifi_config.h"

typedef struct {
    bool connected;
    int last_reason;
    int rssi;
    char ssid[33];
    char ip_str[16];
} optifi_wifi_info_t;

esp_err_t optifi_wifi_start(void);
esp_err_t optifi_wifi_connect_dynamic(const char *ssid, const char *password, bool save_nvs);
esp_err_t optifi_wifi_forget_saved(void);
bool optifi_wifi_is_connected(void);
bool optifi_wifi_needs_initial_scan(void);
uint8_t optifi_wifi_get_channel(void);
uint8_t optifi_wifi_get_cred_source(void);
esp_err_t optifi_wifi_scan(void);
bool optifi_wifi_consume_scan_results(char *out_csv, size_t out_cap);
bool optifi_wifi_consume_scan_results_bin(uint8_t *out_buf, size_t out_cap, size_t *out_len);
void optifi_wifi_get_info(optifi_wifi_info_t *out_info);
void optifi_wifi_get_bin_info(optifi_bin_wifi_status_t *out_info, uint32_t fw_rx, uint32_t fw_tx);
bool optifi_wifi_consume_events(bool *out_connected, bool *out_disconnected, int *out_reason, int *out_rssi, uint8_t out_ip[4]);
esp_netif_t* optifi_wifi_get_netif(void);
