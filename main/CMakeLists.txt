# Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
# Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
# External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.

file(GLOB_RECURSE SRC_FILES "../src/*.c")
idf_component_register(
    SRCS ${SRC_FILES}
    INCLUDE_DIRS "../include/core" "../include/control" "../include/usb" "../include/wifi" "../include/network"
    PRIV_REQUIRES esp_event esp_netif esp_timer esp_wifi nvs_flash esp_tinyusb lwip app_update bootloader_support spi_flash)

if(DEFINED OPTIFI_OVERRIDE_DIR AND NOT "${OPTIFI_OVERRIDE_DIR}" STREQUAL "")
    target_include_directories(${COMPONENT_LIB} PUBLIC "${OPTIFI_OVERRIDE_DIR}")
    target_compile_definitions(${COMPONENT_LIB} PUBLIC OPTIFI_HAS_BUILD_OVERRIDES=1)
else()
    if(DEFINED OPTIFI_BUILD_SERIES)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC OPTIFI_BUILD_SERIES="${OPTIFI_BUILD_SERIES}")
    endif()
    if(DEFINED OPTIFI_WIFI_SSID)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC OPTIFI_WIFI_SSID="${OPTIFI_WIFI_SSID}")
    endif()
    if(DEFINED OPTIFI_WIFI_PASSWORD)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC OPTIFI_WIFI_PASSWORD="${OPTIFI_WIFI_PASSWORD}")
    endif()
    if(DEFINED OPTIFI_USB_VID)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC OPTIFI_USB_VID=${OPTIFI_USB_VID})
    endif()
    if(DEFINED OPTIFI_USB_PID)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC OPTIFI_USB_PID=${OPTIFI_USB_PID})
    endif()
endif()
