/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct {
    TaskHandle_t urx_task;
    TaskHandle_t utx_task;
    uint32_t app_bytes;
    uint32_t part_bytes;
    uint32_t flash_bytes;
} optifi_ctrl_init_t;

esp_err_t optifi_control_start(const optifi_ctrl_init_t *init);
