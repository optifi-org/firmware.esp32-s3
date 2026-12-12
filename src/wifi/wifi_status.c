/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include "wifi_status.h"
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "optifi_config.h"

static volatile bool s_is_connected = false;
static volatile int s_last_reason = 0;
static volatile bool s_scan_done_pending = false;
static volatile bool s_scan_in_progress = false;
static volatile bool s_evt_conn_pending = false;
static volatile bool s_evt_disc_pending = false;
static esp_netif_t *s_sta_netif = NULL;
static esp_ip4_addr_t s_sta_ip = {0};

bool optifi_wifi_is_connected(void) {
    return s_is_connected;
}

esp_netif_t* optifi_wifi_get_netif(void) {
    return s_sta_netif;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *event = (wifi_event_sta_disconnected_t *)event_data;
        s_is_connected = false;
        s_sta_ip.addr = 0;
        s_last_reason = event ? event->reason : -1;
        s_evt_disc_pending = true;
        if (!s_scan_in_progress) {
            esp_wifi_connect();
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) {
        s_scan_in_progress = false;
        s_scan_done_pending = true;
        if (!s_is_connected) {
            esp_wifi_connect();
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        s_is_connected = true;
        s_last_reason = 0;
        if (event) {
            s_sta_ip = event->ip_info.ip;
        }
        if (s_sta_netif) {
            esp_netif_set_default_netif(s_sta_netif);
        }
        s_evt_conn_pending = true;
    }
}

esp_err_t optifi_wifi_start(void)
{
    s_sta_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_config_t wifi_config = {0};
    strncpy((char *)wifi_config.sta.ssid, OPTIFI_WIFI_SSID, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char *)wifi_config.sta.password, OPTIFI_WIFI_PASSWORD, sizeof(wifi_config.sta.password) - 1);
    wifi_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wifi_config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
#if CONFIG_ESP_WIFI_ENABLE_WPA3_SAE
    wifi_config.sta.pmf_cfg.capable = true;
    wifi_config.sta.pmf_cfg.required = false;
    wifi_config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
#else
    wifi_config.sta.pmf_cfg.capable = false;
    wifi_config.sta.pmf_cfg.required = false;
#endif
    wifi_config.sta.failure_retry_cnt = 3;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    return ESP_OK;
}

esp_err_t optifi_wifi_scan(void) {
    wifi_scan_config_t scan_config = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false
    };
    s_scan_in_progress = true;
    esp_err_t err = esp_wifi_scan_start(&scan_config, false);
    if (err == ESP_ERR_WIFI_STATE) {
        esp_wifi_disconnect();
        err = esp_wifi_scan_start(&scan_config, false);
    }
    if (err != ESP_OK) {
        s_scan_in_progress = false;
    }
    return err;
}

bool optifi_wifi_consume_scan_results(char *out_csv, size_t out_cap) {
    if (!s_scan_done_pending || !out_csv || out_cap == 0) {
        return false;
    }
    s_scan_done_pending = false;

    uint16_t ap_count = 0;
    if (esp_wifi_scan_get_ap_num(&ap_count) != ESP_OK || ap_count == 0) {
        out_csv[0] = '\0';
        return true;
    }

    wifi_ap_record_t records[12];
    uint16_t fetch = ap_count > 12 ? 12 : ap_count;
    if (esp_wifi_scan_get_ap_records(&fetch, records) != ESP_OK) {
        out_csv[0] = '\0';
        return true;
    }

    size_t used = 0;
    out_csv[0] = '\0';
    for (uint16_t i = 0; i < fetch; i++) {
        if (records[i].ssid[0] == '\0') {
            continue;
        }
        int n = snprintf(
            out_csv + used,
            out_cap - used,
            "%s%s",
            used > 0 ? "," : "",
            (const char *)records[i].ssid);
        if (n < 0 || (size_t)n >= out_cap - used) {
            break;
        }
        used += (size_t)n;
    }
    return true;
}

void optifi_wifi_get_info(optifi_wifi_info_t *out_info) {
    if (!out_info) {
        return;
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->connected = s_is_connected;
    out_info->last_reason = s_last_reason;
    strncpy(out_info->ssid, OPTIFI_WIFI_SSID, sizeof(out_info->ssid) - 1);

    if (s_is_connected) {
        wifi_ap_record_t ap_info;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            out_info->rssi = ap_info.rssi;
        }
        snprintf(out_info->ip_str, sizeof(out_info->ip_str), IPSTR, IP2STR(&s_sta_ip));
    } else {
        strncpy(out_info->ip_str, "0.0.0.0", sizeof(out_info->ip_str) - 1);
    }
}

void optifi_wifi_get_bin_info(optifi_bin_wifi_status_t *out_info, uint32_t fw_rx, uint32_t fw_tx) {
    if (!out_info) {
        return;
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->connected = s_is_connected ? 1 : 0;
    out_info->last_reason = (int16_t)s_last_reason;
    out_info->fw_rx = fw_rx;
    out_info->fw_tx = fw_tx;
    strncpy(out_info->ssid, OPTIFI_WIFI_SSID, sizeof(out_info->ssid) - 1);

    if (s_is_connected) {
        wifi_ap_record_t ap_info;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            out_info->rssi = ap_info.rssi;
        }
        memcpy(out_info->ip, &s_sta_ip.addr, 4);
    }
}

bool optifi_wifi_consume_events(bool *out_connected, bool *out_disconnected, int *out_reason, int *out_rssi, uint8_t out_ip[4]) {
    bool any = false;
    if (out_connected) *out_connected = false;
    if (out_disconnected) *out_disconnected = false;

    if (s_evt_conn_pending) {
        s_evt_conn_pending = false;
        any = true;
        if (out_connected) *out_connected = true;
        if (out_ip) memcpy(out_ip, &s_sta_ip.addr, 4);
        if (out_rssi) {
            wifi_ap_record_t ap_info;
            *out_rssi = (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) ? ap_info.rssi : 0;
        }
    }
    if (s_evt_disc_pending) {
        s_evt_disc_pending = false;
        any = true;
        if (out_disconnected) *out_disconnected = true;
        if (out_reason) *out_reason = s_last_reason;
    }
    return any;
}
