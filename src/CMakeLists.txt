# Todos los .c de src/ se compilan como un unico componente.
FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)

idf_component_register(SRCS ${app_sources}
                       INCLUDE_DIRS "../include"
                       REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_partition
                                esp_adc driver lwip esp_timer freertos esp_system log)
