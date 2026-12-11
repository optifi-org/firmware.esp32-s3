/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#pragma once

#ifdef OPTIFI_HAS_BUILD_OVERRIDES
#include "optifi_build_overrides.h"
#endif

#ifndef OPTIFI_BUILD_SERIES
#define OPTIFI_BUILD_SERIES "Standalone"
#endif

#ifndef OPTIFI_WIFI_SSID
#define OPTIFI_WIFI_SSID "breadOnLaptop"
#endif

#ifndef OPTIFI_WIFI_PASSWORD
#define OPTIFI_WIFI_PASSWORD "123456789p"
#endif

#ifndef OPTIFI_USB_VID
#define OPTIFI_USB_VID 0x303A
#endif

#ifndef OPTIFI_USB_PID
#define OPTIFI_USB_PID 0x4001
#endif

#define OPTIFI_USB_EP_OUT 0x01
#define OPTIFI_USB_EP_IN 0x81
#define OPTIFI_USB_MAX_RX_BATCH_SIZE 1536

// Protocol Packet Types
#define OPTIFI_PKT_DATA    0x00
#define OPTIFI_PKT_CONTROL 0x01
#define OPTIFI_PKT_STATUS  0x02
#define OPTIFI_PKT_CREDIT  0x03 // New: Credit return for flow control


// Control Sub-types
#define OPTIFI_CTRL_SCAN        0x10
#define OPTIFI_CTRL_CONNECT     0x11
#define OPTIFI_CTRL_SET_MODE    0x12

// Throughput Modes
#define OPTIFI_MODE_PERFORMANCE 0x00
#define OPTIFI_MODE_BALANCED    0x01
#define OPTIFI_MODE_SAVER       0x02
