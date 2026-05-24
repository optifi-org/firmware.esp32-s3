#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_system.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "tusb.h"
#include "optifi_config.h"
#include "optifi_usb.h"
#include "wifi_status.h"
#include <stdatomic.h>

#include "lwip/netif.h"
#include "lwip/lwip_napt.h"
#include "lwip/etharp.h"
#include "lwip/icmp.h"
#include "lwip/ip.h"
#include "lwip/ip4_addr.h"
#include "lwip/pbuf.h"

static const char *TAG = "optifi_bridge";
static const uint32_t OPTIFI_MAX_CREDITS = 32;
static QueueHandle_t s_wifi_to_usb_queue = NULL;
static atomic_uint_fast32_t s_pending_credits = 32;
static uint32_t g_rx_cnt = 0;
static uint32_t g_tx_cnt = 0;

static struct netif *s_lwip_usb_netif = NULL;
static struct netif *s_lwip_wifi_netif = NULL;
static netif_linkoutput_fn s_original_wifi_output = NULL;
static netif_input_fn s_original_wifi_input = NULL;

static const uint8_t HOST_MAC[6] = { 0x02, 0x00, 0x00, 0x13, 0x37, 0x00 };
static const uint8_t USB_MAC[6] = { 0x02, 0x00, 0x00, 0x13, 0x37, 0x01 };
static const uint32_t USB_HOST_IP_BE = PP_HTONL(LWIP_MAKEU32(10, 137, 137, 1));

typedef struct {
    bool active;
    uint8_t proto;
    uint32_t remote_ip;
    uint16_t host_port;
    uint16_t remote_port;
} nat_mapping_t;

static nat_mapping_t s_nat_map[32];



static void restore_usb_tx_credit(void) {
    uint_fast32_t current = atomic_load(&s_pending_credits);
    while (current < OPTIFI_MAX_CREDITS &&
           !atomic_compare_exchange_weak(&s_pending_credits, &current, current + 1)) {}
}

static uint16_t checksum16(const void *data, size_t len) {
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t sum = 0;

    while (len > 1) {
        sum += ((uint16_t)bytes[0] << 8) | bytes[1];
        bytes += 2;
        len -= 2;
    }
    if (len) sum += ((uint16_t)bytes[0] << 8);

    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}

static uint16_t l4_checksum(const uint8_t *ip, size_t ip_len, uint8_t proto) {
    uint32_t sum = 0;
    uint16_t l4_len = ((uint16_t)ip[2] << 8) | ip[3];
    uint8_t ihl = (ip[0] & 0x0F) * 4;
    l4_len -= ihl;
    const uint8_t *l4 = ip + ihl;

    for (int i = 12; i < 20; i += 2) sum += ((uint16_t)ip[i] << 8) | ip[i + 1];
    sum += proto;
    sum += l4_len;

    for (uint16_t i = 0; i + 1 < l4_len; i += 2) sum += ((uint16_t)l4[i] << 8) | l4[i + 1];
    if (l4_len & 1) sum += ((uint16_t)l4[l4_len - 1] << 8);

    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}

static uint16_t read_be16(const uint8_t *p) {
    return ((uint16_t)p[0] << 8) | p[1];
}

static void write_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void remember_nat_mapping(uint8_t proto, uint32_t remote_ip, uint16_t host_port, uint16_t remote_port) {
    size_t slot = 0;
    for (size_t i = 0; i < sizeof(s_nat_map) / sizeof(s_nat_map[0]); i++) {
        if (s_nat_map[i].active &&
            s_nat_map[i].proto == proto &&
            s_nat_map[i].remote_ip == remote_ip &&
            s_nat_map[i].host_port == host_port &&
            s_nat_map[i].remote_port == remote_port) {
            return;
        }
        if (!s_nat_map[i].active) slot = i;
    }

    s_nat_map[slot] = (nat_mapping_t) {
        .active = true,
        .proto = proto,
        .remote_ip = remote_ip,
        .host_port = host_port,
        .remote_port = remote_port
    };
}

static bool find_nat_mapping(uint8_t proto, uint32_t remote_ip, uint16_t host_port, uint16_t remote_port) {
    for (size_t i = 0; i < sizeof(s_nat_map) / sizeof(s_nat_map[0]); i++) {
        if (s_nat_map[i].active &&
            s_nat_map[i].proto == proto &&
            s_nat_map[i].remote_ip == remote_ip &&
            s_nat_map[i].host_port == host_port &&
            s_nat_map[i].remote_port == remote_port) {
            return true;
        }
    }
    return false;
}

static bool translate_outbound_wifi_frame(struct pbuf *p) {
    if (!s_lwip_wifi_netif || p->tot_len > OPTIFI_USB_MAX_RX_BATCH_SIZE) return false;

    uint8_t frame[OPTIFI_USB_MAX_RX_BATCH_SIZE];
    pbuf_copy_partial(p, frame, p->tot_len, 0);
    if (p->tot_len < 34 || frame[12] != 0x08 || frame[13] != 0x00) return false;

    uint8_t *ip = &frame[14];
    uint8_t ihl = (ip[0] & 0x0F) * 4;
    uint16_t ip_len = read_be16(&ip[2]);
    if (ihl < 20 || p->tot_len < 14 + ip_len) return false;

    uint8_t proto = ip[9];
    uint32_t src_ip;
    memcpy(&src_ip, &ip[12], sizeof(src_ip));
    if (src_ip != USB_HOST_IP_BE) return false;

    uint16_t host_port = 0;
    uint16_t remote_port = 0;
    uint32_t remote_ip;
    memcpy(&remote_ip, &ip[16], sizeof(remote_ip));

    uint8_t *l4 = ip + ihl;
    if (proto == IP_PROTO_ICMP && ip_len >= ihl + 8) {
        host_port = read_be16(&l4[4]);
    } else if ((proto == IP_PROTO_TCP || proto == IP_PROTO_UDP) && ip_len >= ihl + 8) {
        host_port = read_be16(&l4[0]);
        remote_port = read_be16(&l4[2]);
    } else {
        return false;
    }

    remember_nat_mapping(proto, remote_ip, host_port, remote_port);
    memcpy(&ip[12], netif_ip4_addr(s_lwip_wifi_netif), sizeof(uint32_t));
    ip[10] = 0;
    ip[11] = 0;
    write_be16(&ip[10], checksum16(ip, ihl));

    if (proto == IP_PROTO_ICMP) {
        l4[2] = 0;
        l4[3] = 0;
        write_be16(&l4[2], checksum16(l4, ip_len - ihl));
    } else if (proto == IP_PROTO_TCP) {
        l4[16] = 0;
        l4[17] = 0;
        write_be16(&l4[16], l4_checksum(ip, ip_len, proto));
    } else if (proto == IP_PROTO_UDP) {
        l4[6] = 0;
        l4[7] = 0;
        write_be16(&l4[6], l4_checksum(ip, ip_len, proto));
    }

    pbuf_take(p, frame, p->tot_len);
    return true;
}

static bool forward_inbound_wifi_reply(struct pbuf *p) {
    if (!s_lwip_wifi_netif || p->tot_len > OPTIFI_USB_MAX_RX_BATCH_SIZE) return false;

    uint8_t frame[OPTIFI_USB_MAX_RX_BATCH_SIZE];
    pbuf_copy_partial(p, frame, p->tot_len, 0);
    if (p->tot_len < 34 || frame[12] != 0x08 || frame[13] != 0x00) return false;

    uint8_t *ip = &frame[14];
    uint8_t ihl = (ip[0] & 0x0F) * 4;
    uint16_t ip_len = read_be16(&ip[2]);
    if (ihl < 20 || p->tot_len < 14 + ip_len) return false;

    uint32_t wifi_ip;
    memcpy(&wifi_ip, netif_ip4_addr(s_lwip_wifi_netif), sizeof(wifi_ip));
    uint32_t dst_ip;
    memcpy(&dst_ip, &ip[16], sizeof(dst_ip));
    if (dst_ip != wifi_ip) return false;

    uint8_t proto = ip[9];
    uint8_t *l4 = ip + ihl;
    uint16_t host_port = 0;
    uint16_t remote_port = 0;
    uint32_t remote_ip;
    memcpy(&remote_ip, &ip[12], sizeof(remote_ip));

    if (proto == IP_PROTO_ICMP && ip_len >= ihl + 8) {
        host_port = read_be16(&l4[4]);
    } else if ((proto == IP_PROTO_TCP || proto == IP_PROTO_UDP) && ip_len >= ihl + 8) {
        remote_port = read_be16(&l4[0]);
        host_port = read_be16(&l4[2]);
    } else {
        return false;
    }

    ESP_LOGI("WIFI_IN", "RX Proto=%d %d.%d.%d.%d -> %d.%d.%d.%d",
             proto,
             ip4_addr1((const ip4_addr_t *)&remote_ip),
             ip4_addr2((const ip4_addr_t *)&remote_ip),
             ip4_addr3((const ip4_addr_t *)&remote_ip),
             ip4_addr4((const ip4_addr_t *)&remote_ip),
             ip4_addr1((const ip4_addr_t *)&dst_ip),
             ip4_addr2((const ip4_addr_t *)&dst_ip),
             ip4_addr3((const ip4_addr_t *)&dst_ip),
             ip4_addr4((const ip4_addr_t *)&dst_ip));

    if (!find_nat_mapping(proto, remote_ip, host_port, remote_port)) return false;

    memcpy(&frame[0], HOST_MAC, sizeof(HOST_MAC));
    memcpy(&frame[6], USB_MAC, sizeof(USB_MAC));
    memcpy(&ip[16], &USB_HOST_IP_BE, sizeof(USB_HOST_IP_BE));
    ip[10] = 0;
    ip[11] = 0;
    write_be16(&ip[10], checksum16(ip, ihl));

    if (proto == IP_PROTO_ICMP) {
        l4[2] = 0;
        l4[3] = 0;
        write_be16(&l4[2], checksum16(l4, ip_len - ihl));
    } else if (proto == IP_PROTO_TCP) {
        l4[16] = 0;
        l4[17] = 0;
        write_be16(&l4[16], l4_checksum(ip, ip_len, proto));
    } else if (proto == IP_PROTO_UDP) {
        l4[6] = 0;
        l4[7] = 0;
        write_be16(&l4[6], l4_checksum(ip, ip_len, proto));
    }

    optifi_usb_rx_batch_t *batch = optifi_alloc_batch();
    if (!batch) return false;
    memcpy(batch->bytes, frame, p->tot_len);
    batch->length = p->tot_len;
    if (xQueueSend(s_wifi_to_usb_queue, &batch, 0) == pdTRUE) {
        g_tx_cnt++;
        ESP_LOGI("WIFI_IN", "Forwarded reply to USB");
    } else {
        optifi_free_batch(batch);
    }
    return true;
}

static err_t wifi_input_hook(struct pbuf *p, struct netif *netif) {
    if (forward_inbound_wifi_reply(p)) {
        pbuf_free(p);
        return ERR_OK;
    }
    return s_original_wifi_input(p, netif);
}

// Sniff OUTGOING WiFi
static err_t wifi_linkoutput_hook(struct netif *netif, struct pbuf *p) {
    bool translated = translate_outbound_wifi_frame(p);
    if (p->len >= 34) {
        uint8_t *data = (uint8_t *)p->payload;
        if (data[12] == 0x08 && data[13] == 0x00) { 
            uint8_t *sip = &data[14 + 12];
            uint8_t *dip = &data[14 + 16];
            uint8_t proto = data[14 + 9];
            ESP_LOGI("WIFI_OUT", "%s Proto=%d %d.%d.%d.%d -> %d.%d.%d.%d", 
                     translated ? "NAT" : "PASS",
                     proto, sip[0], sip[1], sip[2], sip[3], dip[0], dip[1], dip[2], dip[3]);
        }
    }
    return s_original_wifi_output(netif, p);
}

static void find_lwip_netifs(void) {
    struct netif *curr = netif_list;
    while (curr) {
        ESP_LOGI(TAG, "LwIP Netif Scan: %c%c%d %d.%d.%d.%d", 
                 curr->name[0], curr->name[1], curr->num,
                 ip4_addr1(netif_ip4_addr(curr)), ip4_addr2(netif_ip4_addr(curr)),
                 ip4_addr3(netif_ip4_addr(curr)), ip4_addr4(netif_ip4_addr(curr)));
        
        if (curr->name[0] == 'e' && curr->name[1] == 'n') s_lwip_usb_netif = curr;
        if (curr->name[0] == 's' && curr->name[1] == 't') {
            s_lwip_wifi_netif = curr;
            if (!s_original_wifi_output) {
                s_original_wifi_output = curr->linkoutput;
                curr->linkoutput = wifi_linkoutput_hook;
            }
            if (!s_original_wifi_input) {
                s_original_wifi_input = curr->input;
                curr->input = wifi_input_hook;
            }
        }
        curr = curr->next;
    }
}

void enable_napt(esp_netif_t* wifi_netif) {
    if (wifi_netif) {
        esp_netif_set_default_netif(wifi_netif);
        find_lwip_netifs();

        struct netif *lwip_netif = netif_list;
        while (lwip_netif) {
            // Force Link Up and UP flags
            lwip_netif->flags |= NETIF_FLAG_UP | NETIF_FLAG_LINK_UP | NETIF_FLAG_ETHARP;
#ifdef NETIF_FLAG_ETHERNET
            lwip_netif->flags |= NETIF_FLAG_ETHERNET;
#endif
            
            // Enable NAPT on EVERY interface. LwIP will NAT anything that isn't for the local IP.
            lwip_netif->napt = 1;
            ip_napt_enable_netif(lwip_netif, 1);
            
            ESP_LOGI(TAG, "NAPT active on: %c%c%d (IP=%d.%d.%d.%d, Default=%s)", 
                     lwip_netif->name[0], lwip_netif->name[1], lwip_netif->num,
                     ip4_addr1(netif_ip4_addr(lwip_netif)), ip4_addr2(netif_ip4_addr(lwip_netif)),
                     ip4_addr3(netif_ip4_addr(lwip_netif)), ip4_addr4(netif_ip4_addr(lwip_netif)),
                     (lwip_netif == netif_default) ? "YES" : "NO");
            lwip_netif = lwip_netif->next;
        }
        ESP_LOGI(TAG, "Bridge NAT Engine Started.");
    }
}

static esp_err_t usb_netif_transmit(void *h, void *buffer, size_t len) {
    if (len > OPTIFI_USB_MAX_RX_BATCH_SIZE) {
        ESP_LOGW(TAG, "Dropping oversize LwIP TX frame: %u", (unsigned)len);
        return ESP_ERR_INVALID_SIZE;
    }

    if (s_wifi_to_usb_queue) {
        optifi_usb_rx_batch_t *batch = optifi_alloc_batch();
        if (batch) {
            memcpy(batch->bytes, buffer, len);
            batch->length = len;
            
            if (len >= 34) {
                uint8_t *data = (uint8_t *)buffer;
                if (data[12] == 0x08 && data[13] == 0x00) { // IPv4
                    uint8_t *sip = &data[14 + 12];
                    uint8_t *dip = &data[14 + 16];
                    uint8_t proto = data[14 + 9];
                    ESP_LOGI(TAG, "LwIP >> USB: Proto=%d %d.%d.%d.%d -> %d.%d.%d.%d", 
                             proto, sip[0], sip[1], sip[2], sip[3], dip[0], dip[1], dip[2], dip[3]);
                }
            }

            if (xQueueSend(s_wifi_to_usb_queue, &batch, 0) == pdTRUE) g_tx_cnt++;
            else optifi_free_batch(batch);
        }
    }
    return ESP_OK;
}

static void usb_netif_free(void *h, void *buffer) {
    optifi_usb_rx_batch_t *batch = (optifi_usb_rx_batch_t *)((uint8_t *)buffer - offsetof(optifi_usb_rx_batch_t, bytes));
    optifi_free_batch(batch);
}

static esp_err_t usb_netif_post_attach(esp_netif_t *esp_netif, void *args) {
    esp_netif_driver_ifconfig_t driver_ifconfig = {
        .handle = (void*)1,
        .transmit = usb_netif_transmit,
        .driver_free_rx_buffer = usb_netif_free
    };
    return esp_netif_set_driver_config(esp_netif, &driver_ifconfig);
}

esp_netif_t* init_usb_netif(void) {
    esp_netif_inherent_config_t base_cfg = {
        .flags = ESP_NETIF_FLAG_AUTOUP,
        .if_key = "USB_NETIF",
        .if_desc = "usb_eth",
        .route_prio = 50 
    };
    esp_netif_config_t cfg = { .base = &base_cfg, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH };
    esp_netif_t *netif = esp_netif_new(&cfg);
    uint8_t usb_mac[6] = { 0x02, 0x00, 0x00, 0x13, 0x37, 0x01 };
    esp_netif_set_mac(netif, usb_mac);
    esp_netif_ip_info_t ip_info;
    IP4_ADDR(&ip_info.ip, 10, 137, 137, 2);
    IP4_ADDR(&ip_info.gw, 0, 0, 0, 0); 
    IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);
    esp_netif_dhcpc_stop(netif);
    esp_netif_set_ip_info(netif, &ip_info);
    esp_netif_driver_base_t *driver = calloc(1, sizeof(esp_netif_driver_base_t));
    driver->post_attach = usb_netif_post_attach;
    esp_netif_attach(netif, driver);
    esp_netif_action_start(netif, NULL, 0, NULL);
    esp_netif_action_connected(netif, NULL, 0, NULL);
    find_lwip_netifs();
    if (s_lwip_usb_netif) {
        s_lwip_usb_netif->flags |= NETIF_FLAG_UP | NETIF_FLAG_LINK_UP | NETIF_FLAG_ETHARP;
#ifdef NETIF_FLAG_ETHERNET
        s_lwip_usb_netif->flags |= NETIF_FLAG_ETHERNET;
#endif
    }
    return netif;
}

static void deliver_usb_frame_to_lwip(const uint8_t *frame, uint16_t len) {
    if (!s_lwip_usb_netif) return;

    if (len >= 34 && frame[12] == 0x08 && frame[13] == 0x00) {
        const uint8_t *sip = &frame[14 + 12];
        const uint8_t *dip = &frame[14 + 16];
        uint8_t proto = frame[14 + 9];
        ESP_LOGI(TAG, "USB >> LwIP: Proto=%d %d.%d.%d.%d -> %d.%d.%d.%d",
                 proto, sip[0], sip[1], sip[2], sip[3], dip[0], dip[1], dip[2], dip[3]);
    }

    struct pbuf *p = pbuf_alloc(PBUF_RAW, len, PBUF_POOL);
    if (p) {
        pbuf_take(p, frame, len);
#ifdef PBUF_FLAG_CHKSUM_OK
        p->flags |= PBUF_FLAG_CHKSUM_OK;
#endif
        if (s_lwip_usb_netif->input(p, s_lwip_usb_netif) != ERR_OK) pbuf_free(p);
        g_rx_cnt++;
    }
}

void usb_processing_task(void *pvParameters) {
    QueueHandle_t usb_rx_queue = (QueueHandle_t)pvParameters;
    optifi_usb_rx_batch_t *batch = NULL;

    while (!s_lwip_usb_netif) { find_lwip_netifs(); vTaskDelay(10); }
    while (1) {
        if (xQueueReceive(usb_rx_queue, &batch, portMAX_DELAY) == pdTRUE) {
            deliver_usb_frame_to_lwip(batch->bytes, batch->length);
            optifi_usb_send_credit();
            restore_usb_tx_credit();
            optifi_free_batch(batch);
        }
    }
}

void usb_tx_task(void *pvParameters) {
    optifi_usb_rx_batch_t *batch = NULL;
    while (1) {
        if (xQueueReceive(s_wifi_to_usb_queue, &batch, portMAX_DELAY) == pdTRUE) {
            while (atomic_load(&s_pending_credits) == 0) vTaskDelay(1);
            optifi_usb_send_data_frame(batch->bytes, batch->length);
            atomic_fetch_sub(&s_pending_credits, 1);
            optifi_free_batch(batch);
        }
    }
}

void app_main(void) {
    nvs_flash_init();
    esp_netif_init();
    esp_event_loop_create_default();
    QueueHandle_t rx_q = xQueueCreate(64, sizeof(void*));
    s_wifi_to_usb_queue = xQueueCreate(64, sizeof(void*));
    optifi_usb_start(rx_q);
    init_usb_netif();
    optifi_wifi_start();
    while (!optifi_wifi_is_connected()) vTaskDelay(100);
    enable_napt(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"));
    xTaskCreatePinnedToCore(usb_processing_task, "urx", 4096, rx_q, 20, NULL, 1);
    xTaskCreatePinnedToCore(usb_tx_task, "utx", 4096, NULL, 20, NULL, 1);
    while (1) {
        ESP_LOGI(TAG, "STATS | RX:%lu | TX:%lu | Credits:%lu", g_rx_cnt, g_tx_cnt, (uint32_t)atomic_load(&s_pending_credits));
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
