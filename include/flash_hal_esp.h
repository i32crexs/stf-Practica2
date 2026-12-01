/* HAL de flashlog para el ESP32: esp_partition (log) + NVS (metadatos). */
#ifndef __FLASH_HAL_ESP_H__
#define __FLASH_HAL_ESP_H__

#include "esp_err.h"
#include "flashlog.h"

/* Localiza la particion de datos 'name' (subtipo 'subtype') y rellena la HAL. */
esp_err_t flash_hal_esp_open(flash_hal_t *hal, const char *name, uint8_t subtype);

#endif
