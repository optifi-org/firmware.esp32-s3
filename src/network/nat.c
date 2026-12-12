/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#include "nat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include <stddef.h>

typedef struct {
    bool active;
    uint32_t last_used;
    uint8_t proto;
    uint32_t remote_ip;
    uint16_t host_port;
    uint16_t remote_port;
} nat_mapping_t;

#define MAX_NAT_ENTRIES 256
static nat_mapping_t s_nat_map[MAX_NAT_ENTRIES];
static uint32_t s_nat_lru_counter = 0;
static portMUX_TYPE s_nat_lock = portMUX_INITIALIZER_UNLOCKED;

void remember_nat_mapping(uint8_t proto, uint32_t remote_ip, uint16_t host_port, uint16_t remote_port) {
    portENTER_CRITICAL(&s_nat_lock);
    s_nat_lru_counter++;
    size_t slot = 0;
    uint32_t oldest = 0xFFFFFFFF;

    for (size_t i = 0; i < MAX_NAT_ENTRIES; i++) {
        if (s_nat_map[i].active &&
            s_nat_map[i].proto == proto &&
            s_nat_map[i].remote_ip == remote_ip &&
            s_nat_map[i].host_port == host_port &&
            s_nat_map[i].remote_port == remote_port) {
            s_nat_map[i].last_used = s_nat_lru_counter;
            portEXIT_CRITICAL(&s_nat_lock);
            return;
        }
        if (!s_nat_map[i].active) {
            slot = i;
            oldest = 0;
        } else if (oldest != 0 && s_nat_map[i].last_used < oldest) {
            oldest = s_nat_map[i].last_used;
            slot = i;
        }
    }

    s_nat_map[slot] = (nat_mapping_t) {
        .active = true,
        .last_used = s_nat_lru_counter,
        .proto = proto,
        .remote_ip = remote_ip,
        .host_port = host_port,
        .remote_port = remote_port
    };
    portEXIT_CRITICAL(&s_nat_lock);
}

bool find_nat_mapping(uint8_t proto, uint32_t remote_ip, uint16_t host_port, uint16_t remote_port) {
    portENTER_CRITICAL(&s_nat_lock);
    s_nat_lru_counter++;
    for (size_t i = 0; i < MAX_NAT_ENTRIES; i++) {
        if (s_nat_map[i].active &&
            s_nat_map[i].proto == proto &&
            s_nat_map[i].remote_ip == remote_ip &&
            s_nat_map[i].host_port == host_port &&
            s_nat_map[i].remote_port == remote_port) {
            s_nat_map[i].last_used = s_nat_lru_counter;
            portEXIT_CRITICAL(&s_nat_lock);
            return true;
        }
    }
    portEXIT_CRITICAL(&s_nat_lock);
    return false;
}

uint16_t nat_active_count(void) {
    uint16_t active = 0;
    portENTER_CRITICAL(&s_nat_lock);
    for (size_t i = 0; i < MAX_NAT_ENTRIES; i++) {
        if (s_nat_map[i].active) {
            active++;
        }
    }
    portEXIT_CRITICAL(&s_nat_lock);
    return active;
}
