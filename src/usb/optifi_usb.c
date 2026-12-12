/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include "optifi_usb.h"
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "tinyusb.h"
#include "tusb.h"
#include "class/vendor/vendor_device.h"
#include "driver/gpio.h"
#include "freertos/semphr.h"

static const char *TAG = "optifi_usb";
static QueueHandle_t s_receive_queue;
static QueueHandle_t s_hot_pool = NULL;
static QueueHandle_t s_burst_pool = NULL;
static optifi_usb_rx_batch_t *s_hot_slab = NULL;
static optifi_usb_rx_batch_t *s_burst_slab = NULL;
static SemaphoreHandle_t s_tx_mutex = NULL;
static SemaphoreHandle_t s_tx_cb_sem = NULL;
static volatile bool s_scan_requested = false;
static volatile bool s_forget_wifi_requested = false;
static volatile bool s_wifi_cfg_pending = false;
static optifi_bin_wifi_cfg_t s_pending_wifi_cfg = {0};
static portMUX_TYPE s_cfg_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_pending_mode_apply = false;
static volatile uint8_t s_pending_mode_val = OPTIFI_MODE_PERFORMANCE;
static volatile uint8_t s_power_mode = OPTIFI_MODE_PERFORMANCE;
static volatile uint16_t s_pending_bad_len = 0;
static volatile uint32_t s_pool_drop_count = 0;
static volatile uint32_t s_pool_drop_total = 0;

// --- USB Descriptors ---
static const tusb_desc_device_t descriptor_config = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0210, // USB 2.1 required so Windows queries MS OS 2.0 BOS descriptors (driverless WinUSB)
    .bDeviceClass = TUSB_CLASS_VENDOR_SPECIFIC,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = OPTIFI_USB_VID,
    .idProduct = OPTIFI_USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = 0x01,
    .iProduct = 0x02,
    .iSerialNumber = 0x03,
    .bNumConfigurations = 0x01
};

#define CONFIG_TOTAL_LEN     (TUD_CONFIG_DESC_LEN + TUD_VENDOR_DESC_LEN)
#define EPNUM_VENDOR_OUT     0x01
#define EPNUM_VENDOR_IN      0x81
#define MS_OS_20_VENDOR_CODE 0x01
#define MS_OS_20_DESC_LEN    0xB2
#define BOS_TOTAL_LEN        (TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN)

static const uint8_t config_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_TOTAL_LEN, 0, 100),
    TUD_VENDOR_DESCRIPTOR(0, 4, EPNUM_VENDOR_OUT, EPNUM_VENDOR_IN, 64)
};

static const uint8_t s_desc_bos[] = {
    TUD_BOS_DESCRIPTOR(BOS_TOTAL_LEN, 1),
    TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_DESC_LEN, MS_OS_20_VENDOR_CODE),
};

static const uint8_t s_desc_ms_os_20[] = {
    // Set header: length, type, Windows version (Win 8.1+ = 0x06030000), total length
    U16_TO_U8S_LE(0x000A), U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR),
    U32_TO_U8S_LE(0x06030000), U16_TO_U8S_LE(MS_OS_20_DESC_LEN),

    // Configuration subset header (config index 0)
    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_CONFIGURATION),
    0, 0, U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0A),

    // Function subset header (vendor interface 0)
    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
    0, 0, U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0A - 0x08),

    // MS OS 2.0 Compatible ID descriptor: WINUSB
    U16_TO_U8S_LE(0x0014), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
    'W', 'I', 'N', 'U', 'S', 'B', 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,

    // MS OS 2.0 Registry property descriptor: DeviceInterfaceGUIDs
    U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0A - 0x08 - 0x08 - 0x14), U16_TO_U8S_LE(MS_OS_20_FEATURE_REG_PROPERTY),
    U16_TO_U8S_LE(0x0007), U16_TO_U8S_LE(0x002A),
    'D', 0x00, 'e', 0x00, 'v', 0x00, 'i', 0x00, 'c', 0x00, 'e', 0x00, 'I', 0x00, 'n', 0x00, 't', 0x00, 'e', 0x00,
    'r', 0x00, 'f', 0x00, 'a', 0x00, 'c', 0x00, 'e', 0x00, 'G', 0x00, 'U', 0x00, 'I', 0x00, 'D', 0x00, 's', 0x00, 0x00, 0x00,
    U16_TO_U8S_LE(0x0050),
    '{', 0x00, '6', 0x00, 'D', 0x00, '2', 0x00, 'F', 0x00, '9', 0x00, 'A', 0x00, '4', 0x00, 'E', 0x00, '-', 0x00,
    '5', 0x00, 'B', 0x00, '1', 0x00, '7', 0x00, '-', 0x00, '4', 0x00, 'E', 0x00, '2', 0x00, 'A', 0x00, '-', 0x00,
    '9', 0x00, 'D', 0x00, '8', 0x00, '1', 0x00, '-', 0x00, '7', 0x00, 'C', 0x00, '3', 0x00, '0', 0x00, 'F', 0x00,
    '5', 0x00, '1', 0x00, 'E', 0x00, '8', 0x00, 'B', 0x00, '4', 0x00, '2', 0x00, '}', 0x00, 0x00, 0x00, 0x00, 0x00
};

TU_VERIFY_STATIC(sizeof(s_desc_ms_os_20) == MS_OS_20_DESC_LEN, "Incorrect MS OS 2.0 descriptor length");

uint8_t const *tud_descriptor_bos_cb(void) {
    return s_desc_bos;
}

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
    if (stage != CONTROL_STAGE_SETUP) return true;
    if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR &&
        request->bRequest == MS_OS_20_VENDOR_CODE &&
        request->wIndex == 7) {
        return tud_control_xfer(rhport, request, (void *)(uintptr_t)s_desc_ms_os_20, MS_OS_20_DESC_LEN);
    }
    return false;
}

static const char* string_desc_arr [] = {
    (const char[]) { 0x09, 0x04 },
    "OptiFi",
    "OptiFi Hardware Bridge",
    "123456",
    "OptiFi Vendor Interface",
};

static void init_pool_tier(QueueHandle_t *out_q, optifi_usb_rx_batch_t **out_slab, uint16_t slots, uint32_t caps) {
    if (*out_q || slots == 0) return;
    QueueHandle_t q = xQueueCreate(slots, sizeof(optifi_usb_rx_batch_t *));
    if (!q) return;

    const size_t total_bytes = (size_t)slots * sizeof(optifi_usb_rx_batch_t);
    optifi_usb_rx_batch_t *slab = (optifi_usb_rx_batch_t *)heap_caps_malloc(total_bytes, caps);
    if (!slab) {
        slab = (optifi_usb_rx_batch_t *)heap_caps_malloc(total_bytes, MALLOC_CAP_DEFAULT);
    }
    if (!slab) {
        vQueueDelete(q);
        return;
    }

    for (uint16_t i = 0; i < slots; i++) {
        optifi_usb_rx_batch_t *slot = &slab[i];
        xQueueSend(q, &slot, 0);
    }
    *out_q = q;
    *out_slab = slab;
}

static void optifi_usb_init_pool(void) {
    // Segregated Tiers: Hot data-plane pool in zero-wait Internal SRAM; deep overflow burst pool in Octal PSRAM.
    init_pool_tier(&s_hot_pool, &s_hot_slab, OPTIFI_USB_HOT_POOL_SLOTS, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    init_pool_tier(&s_burst_pool, &s_burst_slab, OPTIFI_USB_BURST_POOL_SLOTS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

optifi_usb_rx_batch_t* optifi_alloc_batch(void) {
    optifi_usb_rx_batch_t *batch = NULL;
    if (s_hot_pool && xQueueReceive(s_hot_pool, &batch, 0) == pdTRUE) {
        return batch;
    }
    if (s_burst_pool && xQueueReceive(s_burst_pool, &batch, 0) == pdTRUE) {
        return batch;
    }
    s_pool_drop_count++;
    s_pool_drop_total++;
    return NULL;
}

void optifi_free_batch(optifi_usb_rx_batch_t* batch) {
    if (!batch) return;
    const bool is_hot = s_hot_slab &&
                        batch >= s_hot_slab &&
                        batch < (s_hot_slab + OPTIFI_USB_HOT_POOL_SLOTS);
    QueueHandle_t target_q = is_hot ? s_hot_pool : s_burst_pool;
    if (!target_q || xQueueSend(target_q, &batch, 0) != pdTRUE) {
        s_pool_drop_count++;
        s_pool_drop_total++;
    }
}

void tud_vendor_tx_cb(uint8_t itf, uint32_t sent_bytes) {
    (void)itf;
    (void)sent_bytes;
    if (s_tx_cb_sem) {
        xSemaphoreGive(s_tx_cb_sem);
    }
}

static void optifi_usb_write_chunked(const uint8_t *buf, size_t len) {
    uint32_t written = 0;
    while (written < len && tud_ready()) {
        uint32_t avail = tud_vendor_n_write_available(0);
        if (avail > 0) {
            uint32_t to_write = (len - written > avail) ? avail : (uint32_t)(len - written);
            written += tud_vendor_n_write(0, buf + written, to_write);
        } else {
            tud_vendor_n_write_flush(0);
            xSemaphoreTake(s_tx_cb_sem, pdMS_TO_TICKS(1));
        }
    }
}

static void optifi_usb_send_frame_ex(uint8_t pkt_type, const uint8_t *data, size_t len, bool flush_now) {
    if (!tud_ready() || !data || len == 0 || len > UINT16_MAX) return;

    uint8_t hdr[7] = {
        'O', 'P', 'T', 'I',
        pkt_type,
        (uint8_t)(len & 0xFF),
        (uint8_t)((len >> 8) & 0xFF)
    };

    if (s_tx_mutex) xSemaphoreTake(s_tx_mutex, portMAX_DELAY);

    optifi_usb_write_chunked(hdr, sizeof(hdr));
    optifi_usb_write_chunked(data, len);
    if (flush_now && tud_ready()) {
        tud_vendor_n_write_flush(0);
    }

    if (s_tx_mutex) xSemaphoreGive(s_tx_mutex);
}

void optifi_usb_send_data_frame(const uint8_t *data, size_t len) {
    optifi_usb_send_frame_ex(OPTIFI_PKT_DATA, data, len, true);
}

void optifi_usb_send_data_frame_batched(const uint8_t *data, size_t len, bool flush_now) {
    optifi_usb_send_frame_ex(OPTIFI_PKT_DATA, data, len, flush_now);
}

void optifi_usb_flush(void) {
    if (!tud_ready()) return;
    if (s_tx_mutex) xSemaphoreTake(s_tx_mutex, portMAX_DELAY);
    if (tud_ready()) {
        tud_vendor_n_write_flush(0);
    }
    if (s_tx_mutex) xSemaphoreGive(s_tx_mutex);
}

void optifi_usb_send_status_frame(const char *status_text) {
    if (!status_text) return;
    optifi_usb_send_frame_ex(OPTIFI_PKT_STATUS, (const uint8_t *)status_text, strlen(status_text), true);
}

void optifi_usb_send_log_bin(uint8_t level, uint8_t tag_id, uint16_t event_id,
                             int32_t arg0, int32_t arg1, int32_t arg2) {
    if (!tud_ready()) return;
    optifi_bin_log_t rec = {
        .ts_ms = (uint32_t)(esp_timer_get_time() / 1000ULL),
        .event_id = event_id,
        .level = level,
        .tag_id = tag_id,
        .args = {arg0, arg1, arg2},
    };
    optifi_usb_send_frame_ex(OPTIFI_PKT_LOG_BIN, (const uint8_t *)&rec, sizeof(rec), true);
}

void optifi_usb_send_wifi_bin(const optifi_bin_wifi_status_t *wifi) {
    if (!wifi) return;
    optifi_usb_send_frame_ex(OPTIFI_PKT_WIFI_BIN, (const uint8_t *)wifi, sizeof(*wifi), true);
}

void optifi_usb_send_sys_bin(const optifi_bin_sys_stats_t *sys) {
    if (!sys) return;
    optifi_usb_send_frame_ex(OPTIFI_PKT_SYS_BIN, (const uint8_t *)sys, sizeof(*sys), true);
}

void optifi_usb_send_scan_bin(const uint8_t *payload, size_t len) {
    if (!payload || len == 0) return;
    optifi_usb_send_frame_ex(OPTIFI_PKT_SCAN_BIN, payload, len, true);
}

void optifi_usb_flush_pending_events(void) {
    if (s_pending_bad_len != 0) {
        uint16_t bad = s_pending_bad_len;
        s_pending_bad_len = 0;
        optifi_usb_send_log_bin(OPTIFI_LOG_LVL_WARN, OPTIFI_LOG_TAG_USB, OPTIFI_EVT_ESP_USB_BAD_LEN, bad, 0, 0);
    }
    if (s_pool_drop_count != 0) {
        uint32_t drops = s_pool_drop_count;
        s_pool_drop_count = 0;
        optifi_usb_send_log_bin(OPTIFI_LOG_LVL_WARN, OPTIFI_LOG_TAG_BRIDGE, OPTIFI_EVT_ESP_POOL_DROP, (int32_t)drops, 0, 0);
    }
}

bool optifi_usb_consume_power_mode(uint8_t *out_mode) {
    if (!s_pending_mode_apply) return false;
    s_pending_mode_apply = false;
    if (out_mode) {
        *out_mode = s_pending_mode_val;
    }
    return true;
}

bool optifi_usb_consume_scan_request(void) {
    if (!s_scan_requested) return false;
    s_scan_requested = false;
    return true;
}

bool optifi_usb_consume_wifi_cfg(optifi_bin_wifi_cfg_t *out_cfg) {
    if (!out_cfg) return false;
    bool got = false;
    portENTER_CRITICAL(&s_cfg_lock);
    if (s_wifi_cfg_pending) {
        *out_cfg = s_pending_wifi_cfg;
        s_wifi_cfg_pending = false;
        got = true;
    }
    portEXIT_CRITICAL(&s_cfg_lock);
    return got;
}

bool optifi_usb_consume_forget_wifi(void) {
    if (!s_forget_wifi_requested) return false;
    s_forget_wifi_requested = false;
    return true;
}

uint16_t optifi_usb_pool_free_slots(void) {
    uint16_t total = 0;
    if (s_hot_pool) total += (uint16_t)uxQueueMessagesWaiting(s_hot_pool);
    if (s_burst_pool) total += (uint16_t)uxQueueMessagesWaiting(s_burst_pool);
    return total;
}

uint32_t optifi_usb_pool_drops_total(void) {
    return s_pool_drop_total;
}

uint8_t optifi_usb_get_power_mode(void) {
    return s_power_mode;
}

static uint8_t s_rx_state = 0; // 0=M0, 1=M1, 2=M2, 3=M3, 4=TYPE, 5=CTRL_SUB, 6=CTRL_VAL, 7=LEN_LO, 8=LEN_HI, 9=PAYLOAD
static uint16_t s_expected_len = 0;
static uint16_t s_current_len = 0;
static uint8_t s_pending_type = 0;
static uint8_t s_ctrl_sub = 0;
static uint8_t s_reassembly_buffer[OPTIFI_USB_MAX_RX_BATCH_SIZE];

void tud_vendor_rx_cb(uint8_t itf, uint8_t const* buffer, uint16_t bufsize) {
    if (!s_receive_queue) return;

    uint32_t available = tud_vendor_n_available(itf);
    if (available == 0) return;

    uint8_t temp_buf[512];
    while (available > 0) {
        uint32_t to_read = (available > sizeof(temp_buf)) ? sizeof(temp_buf) : available;
        uint32_t actually_read = tud_vendor_n_read(itf, temp_buf, to_read);

        uint32_t i = 0;
        while (i < actually_read) {
            if (s_rx_state == 9) {
                uint32_t needed = (uint32_t)(s_expected_len - s_current_len);
                uint32_t avail_chunk = actually_read - i;
                uint32_t copy_len = (avail_chunk < needed) ? avail_chunk : needed;
                memcpy(s_reassembly_buffer + s_current_len, temp_buf + i, copy_len);
                s_current_len += (uint16_t)copy_len;
                i += copy_len;
                if (s_current_len >= s_expected_len) {
                    if (s_pending_type == OPTIFI_PKT_WIFI_CFG) {
                        if (s_expected_len == sizeof(optifi_bin_wifi_cfg_t)) {
                            portENTER_CRITICAL(&s_cfg_lock);
                            memcpy(&s_pending_wifi_cfg, s_reassembly_buffer, sizeof(s_pending_wifi_cfg));
                            s_pending_wifi_cfg.ssid[sizeof(s_pending_wifi_cfg.ssid) - 1] = '\0';
                            s_pending_wifi_cfg.password[sizeof(s_pending_wifi_cfg.password) - 1] = '\0';
                            s_wifi_cfg_pending = true;
                            portEXIT_CRITICAL(&s_cfg_lock);
                        } else {
                            s_pending_bad_len = s_expected_len;
                        }
                    } else {
                        optifi_usb_rx_batch_t* batch = optifi_alloc_batch();
                        if (batch) {
                            memcpy(batch->bytes, s_reassembly_buffer, s_expected_len);
                            batch->length = s_expected_len;
                            if (xQueueSend(s_receive_queue, &batch, 0) != pdTRUE) {
                                optifi_free_batch(batch);
                            }
                        }
                    }
                    s_rx_state = 0;
                }
                continue;
            }

            uint8_t byte = temp_buf[i++];
            switch (s_rx_state) {
                case 0: if (byte == 'O') s_rx_state = 1; break;
                case 1: s_rx_state = (byte == 'P') ? 2 : 0; break;
                case 2: s_rx_state = (byte == 'T') ? 3 : 0; break;
                case 3: s_rx_state = (byte == 'I') ? 4 : 0; break;
                case 4: // TYPE
                    s_pending_type = byte;
                    if (s_pending_type == OPTIFI_PKT_CONTROL) {
                        s_rx_state = 5;
                    } else if (s_pending_type == OPTIFI_PKT_DATA || s_pending_type == OPTIFI_PKT_WIFI_CFG) {
                        s_rx_state = 7;
                    } else {
                        s_rx_state = 0;
                    }
                    break;
                case 5: // CTRL_SUB
                    s_ctrl_sub = byte;
                    s_rx_state = 6;
                    break;
                case 6: // CTRL_VAL
                    if (s_ctrl_sub == OPTIFI_CTRL_SET_MODE) {
                        s_power_mode = byte;
                        s_pending_mode_val = byte;
                        s_pending_mode_apply = true;
                    } else if (s_ctrl_sub == OPTIFI_CTRL_SCAN) {
                        s_scan_requested = true;
                    } else if (s_ctrl_sub == OPTIFI_CTRL_FORGET_WIFI) {
                        s_forget_wifi_requested = true;
                    }
                    s_rx_state = 0;
                    break;
                case 7: // LEN_LO
                    s_expected_len = byte;
                    s_rx_state = 8;
                    break;
                case 8: // LEN_HI
                    s_expected_len |= ((uint16_t)byte << 8);
                    if (s_expected_len == 0 || s_expected_len > sizeof(s_reassembly_buffer)) {
                        s_pending_bad_len = s_expected_len;
                        s_rx_state = 0;
                    } else {
                        s_current_len = 0;
                        s_rx_state = 9;
                    }
                    break;
            }
        }
        available = tud_vendor_n_available(itf);
    }
}

esp_err_t optifi_usb_start(QueueHandle_t receive_queue) {
    ESP_LOGI(TAG, "Initializing TinyUSB Stack (Hot=%d SRAM, Burst=%d PSRAM)...",
             OPTIFI_USB_HOT_POOL_SLOTS, OPTIFI_USB_BURST_POOL_SLOTS);
    s_receive_queue = receive_queue;
    optifi_usb_init_pool();
    if (!s_tx_mutex) s_tx_mutex = xSemaphoreCreateMutex();
    if (!s_tx_cb_sem) s_tx_cb_sem = xSemaphoreCreateBinary();

    // --- PHY KICK ---
    ESP_LOGI(TAG, "Kicking USB PHY...");
    gpio_reset_pin(GPIO_NUM_19);
    gpio_reset_pin(GPIO_NUM_20);
    gpio_set_direction(GPIO_NUM_19, GPIO_MODE_OUTPUT);
    gpio_set_direction(GPIO_NUM_20, GPIO_MODE_OUTPUT);
    gpio_set_level(GPIO_NUM_19, 0);
    gpio_set_level(GPIO_NUM_20, 0);
    vTaskDelay(pdMS_TO_TICKS(500)); // Longer delay to ensure PC sees the disconnect

    const tinyusb_config_t tusb_cfg = {
        .port = TINYUSB_PORT_FULL_SPEED_0,
        .phy = {
            .skip_setup = false,
            .self_powered = false,
            .vbus_monitor_io = -1
        },
        .task = {
            .size = 4096,
            .priority = 20,
            .xCoreID = 0
        },
        .descriptor = {
            .device = &descriptor_config,
            .string = string_desc_arr,
            .string_count = sizeof(string_desc_arr) / sizeof(string_desc_arr[0]),
            .full_speed_config = config_descriptor,
        }
    };

    esp_err_t ret = tinyusb_driver_install(&tusb_cfg);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "TinyUSB Driver installed successfully.");
    }
    return ret;
}
