/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#pragma once

#include "esp_err.h"
#include "esp_err.h"
#include "esp_netif.h"

esp_err_t optifi_wifi_start(void);
bool optifi_wifi_is_connected(void);
esp_err_t optifi_wifi_scan(void);
esp_netif_t* optifi_wifi_get_netif(void);
