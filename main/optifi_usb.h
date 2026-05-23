#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "optifi_config.h"

typedef struct {
    size_t length;
    uint8_t bytes[OPTIFI_USB_MAX_RX_BATCH_SIZE];
} optifi_usb_rx_batch_t;

esp_err_t optifi_usb_start(QueueHandle_t receive_queue);
