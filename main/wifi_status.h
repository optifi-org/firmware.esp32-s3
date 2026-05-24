#pragma once

#include "esp_err.h"
#include "esp_err.h"
#include "esp_netif.h"

esp_err_t optifi_wifi_start(void);
bool optifi_wifi_is_connected(void);
esp_err_t optifi_wifi_scan(void);
esp_netif_t* optifi_wifi_get_netif(void);
