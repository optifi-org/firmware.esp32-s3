/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#pragma once

#include <stdint.h>

#ifdef OPTIFI_HAS_BUILD_OVERRIDES
#include "optifi_build_overrides.h"
#endif

#ifndef OPTIFI_BUILD_SERIES
#define OPTIFI_BUILD_SERIES "Standalone"
#endif

#ifndef OPTIFI_WIFI_SSID
#define OPTIFI_WIFI_SSID ""
#endif

#ifndef OPTIFI_WIFI_PASSWORD
#define OPTIFI_WIFI_PASSWORD ""
#endif

#ifndef OPTIFI_USB_VID
#define OPTIFI_USB_VID 0x303A
#endif

#ifndef OPTIFI_USB_PID
#define OPTIFI_USB_PID 0x4001
#endif

// === Hot Data-Plane Constants (Core 1 / Internal SRAM / Zero-Copy Path) ===
#define OPTIFI_DATA_CORE_ID 1
#define OPTIFI_DATA_TASK_PRIO 20
#define OPTIFI_URX_TASK_STACK 5120
#define OPTIFI_UTX_TASK_STACK 4096
#define OPTIFI_USB_EP_OUT 0x01
#define OPTIFI_USB_EP_IN 0x81
#define OPTIFI_USB_MAX_RX_BATCH_SIZE 1536
#define OPTIFI_USB_HOT_POOL_SLOTS 16
#define OPTIFI_USB_TX_BATCH_BYTES 6144
#define OPTIFI_USB_TX_BATCH_MAX_FRAMES 8

// === Cold / On-Demand Control & Burst Plane (Core 0 / Octal PSRAM) ===
#define OPTIFI_CTRL_CORE_ID 0
#define OPTIFI_CTRL_TASK_PRIO 4
#define OPTIFI_CTRL_TASK_STACK 5120
#define OPTIFI_CTRL_TICK_MS 250
#define OPTIFI_CTRL_WIFI_INTERVAL_MS 1000
#define OPTIFI_CTRL_SYS_INTERVAL_MS 2000
#define OPTIFI_CTRL_LOG_INTERVAL_MS 5000
#define OPTIFI_USB_BURST_POOL_SLOTS 256
#define OPTIFI_USB_POOL_SLOTS (OPTIFI_USB_HOT_POOL_SLOTS + OPTIFI_USB_BURST_POOL_SLOTS)

// Protocol Packet Types
#define OPTIFI_PKT_DATA     0x00
#define OPTIFI_PKT_CONTROL  0x01
#define OPTIFI_PKT_STATUS   0x02
#define OPTIFI_PKT_CREDIT   0x03
#define OPTIFI_PKT_LOG_BIN  0x04
#define OPTIFI_PKT_WIFI_BIN 0x05
#define OPTIFI_PKT_SYS_BIN  0x06
#define OPTIFI_PKT_WIFI_CFG 0x07
#define OPTIFI_PKT_SCAN_BIN 0x08

// Control Sub-types
#define OPTIFI_CTRL_SCAN        0x10
#define OPTIFI_CTRL_CONNECT     0x11
#define OPTIFI_CTRL_SET_MODE    0x12
#define OPTIFI_CTRL_FORGET_WIFI 0x13

// Throughput Modes
#define OPTIFI_MODE_PERFORMANCE 0x00
#define OPTIFI_MODE_BALANCED    0x01
#define OPTIFI_MODE_SAVER       0x02

// Credential Sources
#define OPTIFI_CRED_SRC_NONE    0
#define OPTIFI_CRED_SRC_BUILD   1
#define OPTIFI_CRED_SRC_NVS     2
#define OPTIFI_CRED_SRC_RUNTIME 3

#define OPTIFI_MAX_SCAN_AP 16

// Binary Log Levels & Tags (shared with core/engine & .oflog reader)
enum {
    OPTIFI_LOG_LVL_ERR   = 0,
    OPTIFI_LOG_LVL_WARN  = 1,
    OPTIFI_LOG_LVL_INFO  = 2,
    OPTIFI_LOG_LVL_DEBUG = 3,
};

enum {
    OPTIFI_LOG_TAG_CORE   = 0,
    OPTIFI_LOG_TAG_USB    = 1,
    OPTIFI_LOG_TAG_WIFI   = 2,
    OPTIFI_LOG_TAG_BRIDGE = 3,
    OPTIFI_LOG_TAG_NET    = 4,
};

enum {
    OPTIFI_EVT_ESP_BOOT            = 1,
    OPTIFI_EVT_ESP_STATS           = 2,
    OPTIFI_EVT_ESP_USB_MODE        = 3,
    OPTIFI_EVT_ESP_WIFI_SCAN_REQ   = 4,
    OPTIFI_EVT_ESP_WIFI_CONN       = 5,
    OPTIFI_EVT_ESP_WIFI_DISC       = 6,
    OPTIFI_EVT_ESP_USB_BAD_LEN     = 7,
    OPTIFI_EVT_ESP_POOL_DROP       = 8,
    OPTIFI_EVT_ESP_LWIP_OVERSIZE   = 9,
    OPTIFI_EVT_ESP_WIFI_CFG        = 10,
};

typedef struct __attribute__((packed)) {
    uint32_t ts_ms;
    uint16_t event_id;
    uint8_t  level;
    uint8_t  tag_id;
    int32_t  args[3];
} optifi_bin_log_t;

typedef struct __attribute__((packed)) {
    uint8_t  connected;
    int8_t   rssi;
    int16_t  last_reason;
    uint8_t  ip[4];
    uint32_t fw_rx;
    uint32_t fw_tx;
    char     ssid[33];
    uint8_t  reserved[3];
} optifi_bin_wifi_status_t;

typedef struct __attribute__((packed)) {
    uint32_t int_free;
    uint32_t int_total;
    uint32_t int_min_free;
    uint32_t int_largest_blk;
    uint32_t dma_free;
    uint32_t psram_free;
    uint32_t psram_total;
    uint32_t psram_min_free;
    uint32_t app_bytes;
    uint32_t part_bytes;
    uint32_t flash_bytes;
    uint32_t uptime_ms;
    uint16_t cpu_mhz;
    uint16_t urx_stack_hwm;
    uint16_t utx_stack_hwm;
    uint16_t main_stack_hwm;
    uint16_t usb_pool_free;
    uint16_t usb_pool_total;
    uint16_t nat_active;
    uint16_t pool_drops;
    uint8_t  power_mode;
    uint8_t  wifi_channel;
    uint8_t  cred_source;
    uint8_t  reserved;
} optifi_bin_sys_stats_t;

typedef struct __attribute__((packed)) {
    char    ssid[33];
    char    password[65];
    uint8_t save_nvs;
    uint8_t reserved[3];
} optifi_bin_wifi_cfg_t;

typedef struct __attribute__((packed)) {
    int8_t  rssi;
    uint8_t channel;
    uint8_t authmode;
    uint8_t ssid_len;
    char    ssid[33];
} optifi_bin_scan_entry_t;

_Static_assert(sizeof(optifi_bin_log_t) == 20, "optifi_bin_log_t size mismatch");
_Static_assert(sizeof(optifi_bin_wifi_status_t) == 52, "optifi_bin_wifi_status_t size mismatch");
_Static_assert(sizeof(optifi_bin_sys_stats_t) == 68, "optifi_bin_sys_stats_t size mismatch");
_Static_assert(sizeof(optifi_bin_wifi_cfg_t) == 102, "optifi_bin_wifi_cfg_t size mismatch");
_Static_assert(sizeof(optifi_bin_scan_entry_t) == 37, "optifi_bin_scan_entry_t size mismatch");
