#ifndef OPTIFI_NAT_H
#define OPTIFI_NAT_H

#include <stdint.h>
#include <stdbool.h>

void remember_nat_mapping(uint8_t proto, uint32_t remote_ip, uint16_t host_port, uint16_t remote_port);
bool find_nat_mapping(uint8_t proto, uint32_t remote_ip, uint16_t host_port, uint16_t remote_port);

#endif // OPTIFI_NAT_H
