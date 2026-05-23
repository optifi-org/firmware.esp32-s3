#include "optifi_usb.h"

#include <inttypes.h>
#include <string.h>

#include "esp_log.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tusb.h"

static const char *TAG = "optifi_usb";
static QueueHandle_t s_receive_queue;
static uint32_t s_dropped_batches;

#define OPTIFI_USB_INTERFACE_NUMBER 0
#define OPTIFI_USB_INTERFACE_STRING_INDEX 4
#define OPTIFI_USB_CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_VENDOR_DESC_LEN)

static const tusb_desc_device_t s_device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_UNSPECIFIED,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = OPTIFI_USB_VID,
    .idProduct = OPTIFI_USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = 0x01,
    .iProduct = 0x02,
    .iSerialNumber = 0x03,
    .bNumConfigurations = 0x01,
};

static const char *s_string_descriptor[] = {
    (const char[]){0x09, 0x04},
    "Espressif Systems",
    "OptiFi Hardware Bridge",
    "OPTIFI-ESP32S3-001",
    "OptiFi Packet Interface",
};

static const uint8_t s_configuration_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, OPTIFI_USB_CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_VENDOR_DESCRIPTOR(OPTIFI_USB_INTERFACE_NUMBER,
                          OPTIFI_USB_INTERFACE_STRING_INDEX,
                          OPTIFI_USB_EP_OUT,
                          OPTIFI_USB_EP_IN,
                          64),
};

static void usb_event_callback(tinyusb_event_t *event, void *arg)
{
    (void)arg;

    if (event->id == TINYUSB_EVENT_ATTACHED) {
        ESP_LOGI(TAG, "USB mounted by host (VID=0x%04X PID=0x%04X, OUT=0x%02X)",
                 OPTIFI_USB_VID, OPTIFI_USB_PID, OPTIFI_USB_EP_OUT);
    } else if (event->id == TINYUSB_EVENT_DETACHED) {
        ESP_LOGW(TAG, "USB host disconnected");
    }
}

void tud_vendor_rx_cb(uint8_t interface_number, const uint8_t *buffer, uint16_t buffer_size)
{
    (void)interface_number;

    optifi_usb_rx_batch_t batch = {0};
    batch.length = buffer_size > sizeof(batch.bytes) ? sizeof(batch.bytes) : buffer_size;
    memcpy(batch.bytes, buffer, batch.length);

    if (xQueueSend(s_receive_queue, &batch, 0) != pdTRUE) {
        s_dropped_batches++;
        if ((s_dropped_batches == 1) || ((s_dropped_batches % 100) == 0)) {
            ESP_LOGW(TAG, "RX queue full; dropped %" PRIu32 " USB receive batches",
                     s_dropped_batches);
        }
    }
}

esp_err_t optifi_usb_start(QueueHandle_t receive_queue)
{
    if (receive_queue == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    s_receive_queue = receive_queue;

    tinyusb_config_t usb_config = TINYUSB_DEFAULT_CONFIG();
    usb_config.event_cb = usb_event_callback;
    usb_config.descriptor.device = &s_device_descriptor;
    usb_config.descriptor.full_speed_config = s_configuration_descriptor;
    usb_config.descriptor.string = s_string_descriptor;
    usb_config.descriptor.string_count = sizeof(s_string_descriptor) / sizeof(s_string_descriptor[0]);

    esp_err_t result = tinyusb_driver_install(&usb_config);
    if (result == ESP_OK) {
        ESP_LOGI(TAG, "Vendor USB ready: host sends raw data on endpoint 0x%02X",
                 OPTIFI_USB_EP_OUT);
    }

    return result;
}
