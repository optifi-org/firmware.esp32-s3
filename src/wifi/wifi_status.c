/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include "wifi_status.h"
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "optifi_config.h"

#define OPTIFI_WIFI_NVS_NS "optifi_wifi"
#define OPTIFI_WIFI_NVS_KEY_SSID "ssid"
#define OPTIFI_WIFI_NVS_KEY_PASS "pass"

static volatile bool s_is_connected = false;
static volatile int s_last_reason = 0;
static volatile bool s_scan_done_pending = false;
static volatile bool s_scan_in_progress = false;
static volatile bool s_evt_conn_pending = false;
static volatile bool s_evt_disc_pending = false;
static volatile bool s_auto_connect_enabled = false;
static volatile bool s_initial_scan_needed = false;
static uint8_t s_cred_source = OPTIFI_CRED_SRC_NONE;
static char s_active_ssid[33] = {0};
static esp_netif_t *s_sta_netif = NULL;
static esp_ip4_addr_t s_sta_ip = {0};

static void build_wifi_sta_config(const char *ssid, const char *password, wifi_config_t *out_cfg) {
    memset(out_cfg, 0, sizeof(*out_cfg));
    if (ssid) {
        strncpy((char *)out_cfg->sta.ssid, ssid, sizeof(out_cfg->sta.ssid) - 1);
    }
    if (password && password[0] != '\0') {
        strncpy((char *)out_cfg->sta.password, password, sizeof(out_cfg->sta.password) - 1);
        out_cfg->sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        out_cfg->sta.threshold.authmode = WIFI_AUTH_OPEN;
    }
    out_cfg->sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    out_cfg->sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
#if CONFIG_ESP_WIFI_ENABLE_WPA3_SAE
    if (password && password[0] != '\0') {
        out_cfg->sta.pmf_cfg.capable = true;
        out_cfg->sta.pmf_cfg.required = false;
        out_cfg->sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    } else {
        out_cfg->sta.pmf_cfg.capable = false;
        out_cfg->sta.pmf_cfg.required = false;
    }
#else
    out_cfg->sta.pmf_cfg.capable = false;
    out_cfg->sta.pmf_cfg.required = false;
#endif
    out_cfg->sta.failure_retry_cnt = 3;
}

static bool load_wifi_nvs(char *ssid_out, size_t ssid_cap, char *pass_out, size_t pass_cap) {
    if (!ssid_out || ssid_cap == 0 || !pass_out || pass_cap == 0) {
        return false;
    }
    ssid_out[0] = '\0';
    pass_out[0] = '\0';

    nvs_handle_t h = 0;
    if (nvs_open(OPTIFI_WIFI_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t slen = ssid_cap;
    esp_err_t err_s = nvs_get_str(h, OPTIFI_WIFI_NVS_KEY_SSID, ssid_out, &slen);
    size_t plen = pass_cap;
    esp_err_t err_p = nvs_get_str(h, OPTIFI_WIFI_NVS_KEY_PASS, pass_out, &plen);
    if (err_p != ESP_OK) {
        pass_out[0] = '\0';
    }
    nvs_close(h);
    return err_s == ESP_OK && ssid_out[0] != '\0';
}

static esp_err_t save_wifi_nvs(const char *ssid, const char *password) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(OPTIFI_WIFI_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, OPTIFI_WIFI_NVS_KEY_SSID, ssid ? ssid : "");
    if (err == ESP_OK) {
        err = nvs_set_str(h, OPTIFI_WIFI_NVS_KEY_PASS, password ? password : "");
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static esp_err_t erase_wifi_nvs(void) {
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(OPTIFI_WIFI_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    nvs_erase_key(h, OPTIFI_WIFI_NVS_KEY_SSID);
    nvs_erase_key(h, OPTIFI_WIFI_NVS_KEY_PASS);
    err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static uint8_t map_auth_mode(wifi_auth_mode_t mode) {
    switch (mode) {
    case WIFI_AUTH_OPEN: return 0;
    case WIFI_AUTH_WEP: return 1;
    case WIFI_AUTH_WPA_PSK: return 2;
    case WIFI_AUTH_WPA2_PSK: return 3;
    case WIFI_AUTH_WPA_WPA2_PSK: return 4;
    case WIFI_AUTH_WPA2_ENTERPRISE: return 5;
    case WIFI_AUTH_WPA3_PSK: return 6;
    case WIFI_AUTH_WPA2_WPA3_PSK: return 7;
    default: return 8;
    }
}

bool optifi_wifi_is_connected(void) {
    return s_is_connected;
}

bool optifi_wifi_needs_initial_scan(void) {
    if (!s_initial_scan_needed) {
        return false;
    }
    s_initial_scan_needed = false;
    return true;
}

uint8_t optifi_wifi_get_channel(void) {
    if (!s_is_connected) {
        return 0;
    }
    wifi_ap_record_t ap_info;
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
        return ap_info.primary;
    }
    return 0;
}

uint8_t optifi_wifi_get_cred_source(void) {
    return s_cred_source;
}

esp_netif_t* optifi_wifi_get_netif(void) {
    return s_sta_netif;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        if (s_auto_connect_enabled && s_active_ssid[0] != '\0') {
            esp_wifi_connect();
        } else {
            s_initial_scan_needed = true;
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *event = (wifi_event_sta_disconnected_t *)event_data;
        s_is_connected = false;
        s_sta_ip.addr = 0;
        s_last_reason = event ? event->reason : -1;
        s_evt_disc_pending = true;
        if (s_auto_connect_enabled && !s_scan_in_progress && s_active_ssid[0] != '\0') {
            esp_wifi_connect();
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) {
        s_scan_in_progress = false;
        s_scan_done_pending = true;
        if (s_auto_connect_enabled && !s_is_connected && s_active_ssid[0] != '\0') {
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

    char init_ssid[33] = {0};
    char init_pass[65] = {0};
    if (load_wifi_nvs(init_ssid, sizeof(init_ssid), init_pass, sizeof(init_pass))) {
        s_cred_source = OPTIFI_CRED_SRC_NVS;
        s_auto_connect_enabled = true;
    } else if (OPTIFI_WIFI_SSID[0] != '\0') {
        strncpy(init_ssid, OPTIFI_WIFI_SSID, sizeof(init_ssid) - 1);
        strncpy(init_pass, OPTIFI_WIFI_PASSWORD, sizeof(init_pass) - 1);
        s_cred_source = OPTIFI_CRED_SRC_BUILD;
        s_auto_connect_enabled = true;
    } else {
        s_cred_source = OPTIFI_CRED_SRC_NONE;
        s_auto_connect_enabled = false;
    }

    strncpy(s_active_ssid, init_ssid, sizeof(s_active_ssid) - 1);
    s_active_ssid[sizeof(s_active_ssid) - 1] = '\0';

    wifi_config_t wifi_config;
    build_wifi_sta_config(init_ssid, init_pass, &wifi_config);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    return ESP_OK;
}

esp_err_t optifi_wifi_connect_dynamic(const char *ssid, const char *password, bool save_nvs) {
    if (!ssid || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_scan_in_progress) {
        esp_wifi_scan_stop();
        s_scan_in_progress = false;
    }

    s_auto_connect_enabled = false;
    esp_wifi_disconnect();

    strncpy(s_active_ssid, ssid, sizeof(s_active_ssid) - 1);
    s_active_ssid[sizeof(s_active_ssid) - 1] = '\0';
    s_is_connected = false;
    s_sta_ip.addr = 0;
    s_last_reason = 0;

    if (save_nvs && save_wifi_nvs(ssid, password) == ESP_OK) {
        s_cred_source = OPTIFI_CRED_SRC_NVS;
    } else {
        s_cred_source = OPTIFI_CRED_SRC_RUNTIME;
    }

    wifi_config_t wifi_config;
    build_wifi_sta_config(ssid, password, &wifi_config);
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (err == ESP_OK) {
        s_auto_connect_enabled = true;
        err = esp_wifi_connect();
    }
    return err;
}

esp_err_t optifi_wifi_forget_saved(void) {
    erase_wifi_nvs();
    s_auto_connect_enabled = false;
    s_cred_source = OPTIFI_CRED_SRC_NONE;
    s_active_ssid[0] = '\0';
    s_last_reason = 0;
    s_sta_ip.addr = 0;
    s_is_connected = false;
    return esp_wifi_disconnect();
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

    uint16_t fetch = ap_count > 12 ? 12 : ap_count;
    wifi_ap_record_t *records = (wifi_ap_record_t *)heap_caps_malloc(
        (size_t)fetch * sizeof(wifi_ap_record_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!records) {
        records = (wifi_ap_record_t *)heap_caps_malloc((size_t)fetch * sizeof(wifi_ap_record_t), MALLOC_CAP_DEFAULT);
    }
    if (!records || esp_wifi_scan_get_ap_records(&fetch, records) != ESP_OK) {
        if (records) heap_caps_free(records);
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
    heap_caps_free(records);
    return true;
}

bool optifi_wifi_consume_scan_results_bin(uint8_t *out_buf, size_t out_cap, size_t *out_len) {
    if (!s_scan_done_pending || !out_buf || !out_len || out_cap < 2) {
        return false;
    }
    s_scan_done_pending = false;
    *out_len = 0;

    uint16_t ap_count = 0;
    if (esp_wifi_scan_get_ap_num(&ap_count) != ESP_OK || ap_count == 0) {
        out_buf[0] = 0;
        out_buf[1] = 0;
        *out_len = 2;
        return true;
    }

    uint16_t fetch = ap_count > OPTIFI_MAX_SCAN_AP ? OPTIFI_MAX_SCAN_AP : ap_count;
    wifi_ap_record_t *records = (wifi_ap_record_t *)heap_caps_malloc(
        (size_t)fetch * sizeof(wifi_ap_record_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!records) {
        records = (wifi_ap_record_t *)heap_caps_malloc((size_t)fetch * sizeof(wifi_ap_record_t), MALLOC_CAP_DEFAULT);
    }
    optifi_bin_scan_entry_t *entries = (optifi_bin_scan_entry_t *)heap_caps_malloc(
        OPTIFI_MAX_SCAN_AP * sizeof(optifi_bin_scan_entry_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!entries) {
        entries = (optifi_bin_scan_entry_t *)heap_caps_malloc(
            OPTIFI_MAX_SCAN_AP * sizeof(optifi_bin_scan_entry_t), MALLOC_CAP_DEFAULT);
    }

    if (!records || !entries || esp_wifi_scan_get_ap_records(&fetch, records) != ESP_OK) {
        if (records) heap_caps_free(records);
        if (entries) heap_caps_free(entries);
        out_buf[0] = 0;
        out_buf[1] = 0;
        *out_len = 2;
        return true;
    }

    uint8_t unique_count = 0;
    for (uint16_t i = 0; i < fetch; i++) {
        if (records[i].ssid[0] == '\0') {
            continue;
        }
        const char *ssid_ptr = (const char *)records[i].ssid;
        bool merged = false;
        for (uint8_t j = 0; j < unique_count; j++) {
            if (strncmp(entries[j].ssid, ssid_ptr, 32) == 0) {
                if (records[i].rssi > entries[j].rssi) {
                    entries[j].rssi = records[i].rssi;
                    entries[j].channel = records[i].primary;
                    entries[j].authmode = map_auth_mode(records[i].authmode);
                }
                merged = true;
                break;
            }
        }
        if (!merged && unique_count < OPTIFI_MAX_SCAN_AP) {
            optifi_bin_scan_entry_t *dst = &entries[unique_count++];
            memset(dst, 0, sizeof(*dst));
            dst->rssi = records[i].rssi;
            dst->channel = records[i].primary;
            dst->authmode = map_auth_mode(records[i].authmode);
            strncpy(dst->ssid, ssid_ptr, sizeof(dst->ssid) - 1);
            dst->ssid_len = (uint8_t)strlen(dst->ssid);
        }
    }

    for (uint8_t i = 0; i < unique_count; i++) {
        for (uint8_t j = i + 1; j < unique_count; j++) {
            if (entries[j].rssi > entries[i].rssi) {
                optifi_bin_scan_entry_t tmp = entries[i];
                entries[i] = entries[j];
                entries[j] = tmp;
            }
        }
    }

    size_t max_entries = (out_cap - 2) / sizeof(optifi_bin_scan_entry_t);
    if (unique_count > max_entries) {
        unique_count = (uint8_t)max_entries;
    }
    out_buf[0] = unique_count;
    out_buf[1] = 0;
    if (unique_count > 0) {
        memcpy(out_buf + 2, entries, (size_t)unique_count * sizeof(optifi_bin_scan_entry_t));
    }
    *out_len = 2 + (size_t)unique_count * sizeof(optifi_bin_scan_entry_t);
    heap_caps_free(records);
    heap_caps_free(entries);
    return true;
}

void optifi_wifi_get_info(optifi_wifi_info_t *out_info) {
    if (!out_info) {
        return;
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->connected = s_is_connected;
    out_info->last_reason = s_last_reason;
    strncpy(out_info->ssid, s_active_ssid, sizeof(out_info->ssid) - 1);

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
    strncpy(out_info->ssid, s_active_ssid, sizeof(out_info->ssid) - 1);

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
