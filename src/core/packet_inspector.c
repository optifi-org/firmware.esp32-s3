/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include "packet_inspector.h"

#include <inttypes.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "tusb.h"

static const char *TAG = "packet_inspector";
static uint32_t s_receive_count;

static const char *protocol_name(uint8_t protocol)
{
    switch (protocol) {
    case 1:
        return "ICMP";
    case 6:
        return "TCP";
    case 17:
        return "UDP";
    default:
        return "OTHER";
    }
}

void optifi_inspect_usb_batch(const optifi_usb_rx_batch_t *batch)
{
    if ((batch == NULL) || (batch->length == 0)) {
        return;
    }

    const int64_t start_us = esp_timer_get_time();
    s_receive_count++;

    if ((batch->length < 20) || ((batch->bytes[0] >> 4) != 4)) {
        ESP_LOGI(TAG, "USB RX #%" PRIu32 ": %u bytes, not an IPv4 header",
                 s_receive_count, (unsigned)batch->length);
        return;
    }

    const uint8_t header_length = (batch->bytes[0] & 0x0F) * 4;
    if ((header_length < 20) || (batch->length < header_length)) {
        ESP_LOGW(TAG, "USB RX #%" PRIu32 ": invalid IPv4 header length %u",
                 s_receive_count, header_length);
        return;
    }

    const uint8_t protocol = batch->bytes[9];
    const int64_t elapsed_us = esp_timer_get_time() - start_us;

    ESP_LOGI(TAG,
             "USB RX #%" PRIu32 ": IPv4 %s | %u.%u.%u.%u -> %u.%u.%u.%u | batch=%u bytes | inspect=%lld us",
             s_receive_count,
             protocol_name(protocol),
             batch->bytes[12], batch->bytes[13], batch->bytes[14], batch->bytes[15],
             batch->bytes[16], batch->bytes[17], batch->bytes[18], batch->bytes[19],
             (unsigned)batch->length,
             elapsed_us);
}
