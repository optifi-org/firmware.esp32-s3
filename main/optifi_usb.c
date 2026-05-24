#include "optifi_usb.h"
#include <string.h>
#include "esp_log.h"
#include "tinyusb.h"
#include "tusb.h"
#include "class/vendor/vendor_device.h"
#include "driver/gpio.h"
#include "freertos/semphr.h"

static const char *TAG = "optifi_usb";
static QueueHandle_t s_receive_queue;
static SemaphoreHandle_t s_tx_mutex;

// --- USB Descriptors ---
static const tusb_desc_device_t descriptor_config = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_VENDOR_SPECIFIC,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A,
    .idProduct = 0x4001,
    .bcdDevice = 0x0100,
    .iManufacturer = 0x01,
    .iProduct = 0x02,
    .iSerialNumber = 0x03,
    .bNumConfigurations = 0x01
};

#define CONFIG_TOTAL_LEN  (TUD_CONFIG_DESC_LEN + TUD_VENDOR_DESC_LEN)
#define EPNUM_VENDOR_OUT  0x01
#define EPNUM_VENDOR_IN   0x81

static const uint8_t config_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_TOTAL_LEN, 0, 100),
    TUD_VENDOR_DESCRIPTOR(0, 4, EPNUM_VENDOR_OUT, EPNUM_VENDOR_IN, 64)
};

static const char* string_desc_arr [] = {
    (const char[]) { 0x09, 0x04 }, 
    "OptiFi",                     
    "OptiFi Hardware Bridge",     
    "123456",                     
    "OptiFi Vendor Interface",    
};

optifi_usb_rx_batch_t* optifi_alloc_batch(void) {
    return malloc(sizeof(optifi_usb_rx_batch_t));
}

void optifi_free_batch(optifi_usb_rx_batch_t* batch) {
    free(batch);
}

void optifi_usb_send_credit(void) {
    if (!tud_ready()) return;

    uint8_t pkt_type = OPTIFI_PKT_CREDIT;
    if (s_tx_mutex) xSemaphoreTake(s_tx_mutex, portMAX_DELAY);
    tud_vendor_n_write(0, &pkt_type, sizeof(pkt_type));
    tud_vendor_n_write_flush(0);
    if (s_tx_mutex) xSemaphoreGive(s_tx_mutex);
}

void optifi_usb_send_data_frame(const uint8_t *data, size_t len) {
    if (!tud_ready() || len > UINT16_MAX) return;

    uint8_t hdr[3] = {
        OPTIFI_PKT_DATA,
        (uint8_t)(len & 0xFF),
        (uint8_t)((len >> 8) & 0xFF)
    };

    if (s_tx_mutex) xSemaphoreTake(s_tx_mutex, portMAX_DELAY);
    tud_vendor_n_write(0, hdr, sizeof(hdr));
    tud_vendor_n_write(0, data, len);
    tud_vendor_n_write_flush(0);
    if (s_tx_mutex) xSemaphoreGive(s_tx_mutex);
}

static uint8_t s_rx_state = 0; // 0=TYPE, 1=LEN_LO, 2=LEN_HI, 3=PAYLOAD
static uint16_t s_expected_len = 0;
static uint16_t s_current_len = 0;
static uint8_t s_reassembly_buffer[OPTIFI_USB_MAX_RX_BATCH_SIZE];

void tud_vendor_rx_cb(uint8_t itf, uint8_t const* buffer, uint16_t bufsize) {
    if (!s_receive_queue) return;
    
    uint32_t available = tud_vendor_n_available(itf);
    if (available == 0) return;

    uint8_t temp_buf[64];
    while (available > 0) {
        uint32_t to_read = (available > sizeof(temp_buf)) ? sizeof(temp_buf) : available;
        uint32_t actually_read = tud_vendor_n_read(itf, temp_buf, to_read);
        
        for (uint32_t i = 0; i < actually_read; i++) {
            uint8_t byte = temp_buf[i];
            switch (s_rx_state) {
                case 0: // USB_RX_WAIT_TYPE
                    if (byte == OPTIFI_PKT_DATA) {
                        s_expected_len = 0;
                        s_current_len = 0;
                        s_rx_state = 1;
                    }
                    break;
                case 1: // USB_RX_WAIT_LEN_LO
                    s_expected_len = byte;
                    s_rx_state = 2;
                    break;
                case 2: // USB_RX_WAIT_LEN_HI
                    s_expected_len |= ((uint16_t)byte << 8);
                    if (s_expected_len == 0 || s_expected_len > sizeof(s_reassembly_buffer)) {
                        ESP_LOGW(TAG, "Dropping invalid USB frame length: %u", s_expected_len);
                        optifi_usb_send_credit();
                        s_rx_state = 0;
                    } else {
                        s_rx_state = 3;
                    }
                    break;
                case 3: // USB_RX_WAIT_PAYLOAD
                    s_reassembly_buffer[s_current_len++] = byte;
                    if (s_current_len >= s_expected_len) {
                        optifi_usb_rx_batch_t* batch = optifi_alloc_batch();
                        if (batch) {
                            memcpy(batch->bytes, s_reassembly_buffer, s_expected_len);
                            batch->length = s_expected_len;
                            if (xQueueSend(s_receive_queue, &batch, 0) != pdTRUE) {
                                optifi_free_batch(batch);
                            }
                        }
                        s_rx_state = 0;
                    }
                    break;
            }
        }
        available = tud_vendor_n_available(itf);
    }
}

esp_err_t optifi_usb_start(QueueHandle_t receive_queue) {
    ESP_LOGI(TAG, "Initializing Software TinyUSB Stack with Custom Descriptors...");
    s_receive_queue = receive_queue;
    if (!s_tx_mutex) s_tx_mutex = xSemaphoreCreateMutex();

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
