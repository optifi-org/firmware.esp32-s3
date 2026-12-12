/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include "bridge.h"
#include "nat.h"
#include "optifi_usb.h"
#include "esp_log.h"
#include <string.h>

#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/icmp.h"
#include "lwip/ip.h"
#include "lwip/ip4_addr.h"
#include "lwip/pbuf.h"

QueueHandle_t s_wifi_to_usb_queue = NULL;
uint32_t g_rx_cnt = 0;
uint32_t g_tx_cnt = 0;

static struct netif *s_lwip_usb_netif = NULL;
static struct netif *s_lwip_wifi_netif = NULL;
static netif_linkoutput_fn s_original_wifi_output = NULL;
static netif_input_fn s_original_wifi_input = NULL;

static const uint8_t HOST_MAC[6] = { 0x02, 0x00, 0x00, 0x13, 0x37, 0x00 };
static const uint8_t USB_MAC[6] = { 0x02, 0x00, 0x00, 0x13, 0x37, 0x01 };
static const uint32_t USB_HOST_IP_BE = PP_HTONL(LWIP_MAKEU32(10, 137, 137, 1));

static uint16_t read_be16(const uint8_t *p) {
    return ((uint16_t)p[0] << 8) | p[1];
}

static void write_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

// RFC 1624 O(1) incremental checksum update when rewriting a 4-byte IPv4 address.
static uint16_t rfc1624_replace_ipv4(uint16_t old_cksum, const uint8_t old_ip[4], const uint8_t new_ip[4]) {
    uint32_t sum = (uint16_t)(~old_cksum);
    sum += (uint16_t)(~read_be16(&old_ip[0]));
    sum += read_be16(&new_ip[0]);
    sum += (uint16_t)(~read_be16(&old_ip[2]));
    sum += read_be16(&new_ip[2]);
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (uint16_t)(~sum);
}

static void rewrite_nat_ipv4_in_frame(uint8_t *ip, uint8_t ihl, uint8_t proto, size_t addr_offset, const uint8_t new_ip[4]) {
    uint8_t old_ip[4];
    memcpy(old_ip, &ip[addr_offset], sizeof(old_ip));
    memcpy(&ip[addr_offset], new_ip, 4);

    const uint16_t old_ip_cksum = read_be16(&ip[10]);
    write_be16(&ip[10], rfc1624_replace_ipv4(old_ip_cksum, old_ip, new_ip));

    uint8_t *l4 = ip + ihl;
    if (proto == IP_PROTO_TCP) {
        const uint16_t old_tcp_cksum = read_be16(&l4[16]);
        write_be16(&l4[16], rfc1624_replace_ipv4(old_tcp_cksum, old_ip, new_ip));
    } else if (proto == IP_PROTO_UDP) {
        const uint16_t old_udp_cksum = read_be16(&l4[6]);
        if (old_udp_cksum != 0) {
            uint16_t updated = rfc1624_replace_ipv4(old_udp_cksum, old_ip, new_ip);
            if (updated == 0) {
                updated = 0xFFFF;
            }
            write_be16(&l4[6], updated);
        }
    }
}

static bool translate_outbound_wifi_frame(struct pbuf *p) {
    if (!s_lwip_wifi_netif || p->tot_len > OPTIFI_USB_MAX_RX_BATCH_SIZE || p->tot_len < 34) return false;

    const bool single_pbuf = (p->next == NULL && p->len == p->tot_len);
    optifi_usb_rx_batch_t *scratch = NULL;
    uint8_t *frame = (uint8_t *)p->payload;
    if (!single_pbuf) {
        scratch = optifi_alloc_batch();
        if (!scratch) return false;
        frame = scratch->bytes;
        pbuf_copy_partial(p, frame, p->tot_len, 0);
    }
    if (frame[12] != 0x08 || frame[13] != 0x00) {
        if (scratch) optifi_free_batch(scratch);
        return false;
    }

    uint8_t *ip = &frame[14];
    uint8_t ihl = (ip[0] & 0x0F) * 4;
    uint16_t ip_len = read_be16(&ip[2]);
    if (ihl < 20 || p->tot_len < (uint16_t)(14 + ip_len)) {
        if (scratch) optifi_free_batch(scratch);
        return false;
    }

    uint8_t proto = ip[9];
    uint32_t src_ip;
    memcpy(&src_ip, &ip[12], sizeof(src_ip));
    if (src_ip != USB_HOST_IP_BE) {
        if (scratch) optifi_free_batch(scratch);
        return false;
    }

    uint16_t host_port = 0;
    uint16_t remote_port = 0;
    uint32_t remote_ip;
    memcpy(&remote_ip, &ip[16], sizeof(remote_ip));

    uint8_t *l4 = ip + ihl;
    if (proto == IP_PROTO_ICMP && ip_len >= ihl + 8) {
        host_port = read_be16(&l4[4]);
    } else if ((proto == IP_PROTO_TCP && ip_len >= ihl + 20) ||
               (proto == IP_PROTO_UDP && ip_len >= ihl + 8)) {
        host_port = read_be16(&l4[0]);
        remote_port = read_be16(&l4[2]);
    } else {
        if (scratch) optifi_free_batch(scratch);
        return false;
    }

    remember_nat_mapping(proto, remote_ip, host_port, remote_port);
    const uint8_t *wifi_ip_bytes = (const uint8_t *)netif_ip4_addr(s_lwip_wifi_netif);
    rewrite_nat_ipv4_in_frame(ip, ihl, proto, 12, wifi_ip_bytes);

    if (scratch) {
        pbuf_take(p, frame, p->tot_len);
        optifi_free_batch(scratch);
    }
    return true;
}

static bool forward_inbound_wifi_reply(struct pbuf *p) {
    if (!s_lwip_wifi_netif || p->tot_len > OPTIFI_USB_MAX_RX_BATCH_SIZE || p->tot_len < 34) return false;

    // Inspect only up to Ethernet + max IPv4 header + L4 ports before touching full payload.
    uint8_t hdr_probe[84];
    const uint16_t probe_len = p->tot_len < sizeof(hdr_probe) ? p->tot_len : (uint16_t)sizeof(hdr_probe);
    pbuf_copy_partial(p, hdr_probe, probe_len, 0);
    if (hdr_probe[12] != 0x08 || hdr_probe[13] != 0x00) return false;

    const uint8_t *ip_probe = &hdr_probe[14];
    const uint8_t ihl = (ip_probe[0] & 0x0F) * 4;
    const uint16_t ip_len = read_be16(&ip_probe[2]);
    if (ihl < 20 || p->tot_len < (uint16_t)(14 + ip_len) || (size_t)(14 + ihl + 8) > probe_len) return false;

    uint32_t wifi_ip;
    memcpy(&wifi_ip, netif_ip4_addr(s_lwip_wifi_netif), sizeof(wifi_ip));
    uint32_t dst_ip;
    memcpy(&dst_ip, &ip_probe[16], sizeof(dst_ip));
    if (dst_ip != wifi_ip) return false;

    const uint8_t proto = ip_probe[9];
    const uint8_t *l4_probe = ip_probe + ihl;
    uint16_t host_port = 0;
    uint16_t remote_port = 0;
    uint32_t remote_ip;
    memcpy(&remote_ip, &ip_probe[12], sizeof(remote_ip));

    if (proto == IP_PROTO_ICMP) {
        // Single-host NAT: forward ICMP directly to host.
    } else if ((proto == IP_PROTO_TCP && ip_len >= ihl + 20) ||
               (proto == IP_PROTO_UDP && ip_len >= ihl + 8)) {
        remote_port = read_be16(&l4_probe[0]);
        host_port = read_be16(&l4_probe[2]);
        if (!find_nat_mapping(proto, remote_ip, host_port, remote_port)) return false;
    } else {
        return false;
    }

    optifi_usb_rx_batch_t *batch = optifi_alloc_batch();
    if (!batch) return false;
    pbuf_copy_partial(p, batch->bytes, p->tot_len, 0);
    batch->length = p->tot_len;

    uint8_t *frame = batch->bytes;
    uint8_t *ip = &frame[14];
    memcpy(&frame[0], HOST_MAC, sizeof(HOST_MAC));
    memcpy(&frame[6], USB_MAC, sizeof(USB_MAC));
    rewrite_nat_ipv4_in_frame(ip, ihl, proto, 16, (const uint8_t *)&USB_HOST_IP_BE);

    if (xQueueSend(s_wifi_to_usb_queue, &batch, 0) == pdTRUE) {
        g_tx_cnt++;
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
    translate_outbound_wifi_frame(p);
    return s_original_wifi_output(netif, p);
}

void find_lwip_netifs(void) {
    struct netif *curr = netif_list;
    while (curr) {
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

static esp_err_t usb_netif_transmit(void *h, void *buffer, size_t len) {
    (void)h;
    if (len > OPTIFI_USB_MAX_RX_BATCH_SIZE) {
        optifi_usb_send_log_bin(OPTIFI_LOG_LVL_WARN, OPTIFI_LOG_TAG_NET, OPTIFI_EVT_ESP_LWIP_OVERSIZE, (int32_t)len, 0, 0);
        return ESP_ERR_INVALID_SIZE;
    }

    if (s_wifi_to_usb_queue) {
        optifi_usb_rx_batch_t *batch = optifi_alloc_batch();
        if (batch) {
            memcpy(batch->bytes, buffer, len);
            batch->length = len;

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
            optifi_free_batch(batch);
        }
    }
}

void usb_tx_task(void *pvParameters) {
    (void)pvParameters;
    optifi_usb_rx_batch_t *batch = NULL;
    while (1) {
        if (xQueueReceive(s_wifi_to_usb_queue, &batch, portMAX_DELAY) == pdTRUE) {
            size_t batched_bytes = batch->length;
            uint32_t batched_frames = 1;
            bool more_waiting = (uxQueueMessagesWaiting(s_wifi_to_usb_queue) > 0);
            optifi_usb_send_data_frame_batched(batch->bytes, batch->length, !more_waiting);
            optifi_free_batch(batch);

            while (more_waiting &&
                   batched_frames < OPTIFI_USB_TX_BATCH_MAX_FRAMES &&
                   batched_bytes < OPTIFI_USB_TX_BATCH_BYTES &&
                   xQueueReceive(s_wifi_to_usb_queue, &batch, 0) == pdTRUE) {
                batched_bytes += batch->length;
                batched_frames++;
                more_waiting = (uxQueueMessagesWaiting(s_wifi_to_usb_queue) > 0) &&
                               (batched_frames < OPTIFI_USB_TX_BATCH_MAX_FRAMES) &&
                               (batched_bytes < OPTIFI_USB_TX_BATCH_BYTES);
                optifi_usb_send_data_frame_batched(batch->bytes, batch->length, !more_waiting);
                optifi_free_batch(batch);
            }
        }
    }
}
