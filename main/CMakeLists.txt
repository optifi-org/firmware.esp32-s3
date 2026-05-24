idf_component_register(SRCS "main.c"
                            "optifi_usb.c"
                            "packet_inspector.c"
                            "wifi_status.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_event esp_netif esp_timer esp_wifi nvs_flash esp_tinyusb lwip)

target_compile_definitions(${COMPONENT_LIB} PUBLIC 
 
)
