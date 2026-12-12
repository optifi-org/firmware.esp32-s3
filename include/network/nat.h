/*
 * Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
 * Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
 * External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
 */

#ifndef OPTIFI_NAT_H
#define OPTIFI_NAT_H

#include <stdint.h>
#include <stdbool.h>

void remember_nat_mapping(uint8_t proto, uint32_t remote_ip, uint16_t host_port, uint16_t remote_port);
bool find_nat_mapping(uint8_t proto, uint32_t remote_ip, uint16_t host_port, uint16_t remote_port);
uint16_t nat_active_count(void);

#endif // OPTIFI_NAT_H
