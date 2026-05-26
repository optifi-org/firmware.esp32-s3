file(GLOB_RECURSE SRC_FILES "../src/*.c")
idf_component_register(
    SRCS ${SRC_FILES}
    INCLUDE_DIRS "../include/core" "../include/usb" "../include/wifi" "../include/network"
    PRIV_REQUIRES esp_event esp_netif esp_timer esp_wifi nvs_flash esp_tinyusb lwip)

target_compile_definitions(${COMPONENT_LIB} PUBLIC 
 
)
