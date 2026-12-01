/******************************************************************************
* FILENAME : flash_hal_esp.c
*
* DESCRIPTION : Implementacion de flash_hal_t para el ESP32.
*               - Datos del log: particion "logstore" (esp_partition_*), lectura,
*                 escritura y borrado por sectores de 4 KiB.
*               - Metadatos (reserva de secuencia, ultimo ACK, contador de
*                 arranques): NVS, que ya implementa nivelado de desgaste.
******************************************************************************/
#include <esp_log.h>
#include <esp_partition.h>
#include <nvs.h>

#include "flash_hal_esp.h"

static const char *TAG = "STF_P2:flash";

#define NVS_NS "flashlog"

static int h_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    return esp_partition_read((const esp_partition_t *)ctx, off, buf, len) == ESP_OK ? 0 : -1;
}

static int h_write(void *ctx, uint32_t off, const void *buf, uint32_t len)
{
    return esp_partition_write((const esp_partition_t *)ctx, off, buf, len) == ESP_OK ? 0 : -1;
}

static int h_erase(void *ctx, uint32_t off, uint32_t len)
{
    return esp_partition_erase_range((const esp_partition_t *)ctx, off, len) == ESP_OK ? 0 : -1;
}

static int h_meta_load(void *ctx, fl_meta_t *m)
{
    (void)ctx;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
        return -1;                       /* primer arranque: flashlog usa ceros */
    int rc = 0;
    if (nvs_get_u32(h, "rsv",  &m->reserved) != ESP_OK) rc = -1;
    if (nvs_get_u32(h, "ack",  &m->acked)    != ESP_OK) rc = -1;
    if (nvs_get_u32(h, "boot", &m->boot)     != ESP_OK) rc = -1;
    nvs_close(h);
    return rc;
}

static int h_meta_store(void *ctx, const fl_meta_t *m)
{
    (void)ctx;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
        return -1;
    esp_err_t e = nvs_set_u32(h, "rsv", m->reserved);
    if (e == ESP_OK) e = nvs_set_u32(h, "ack",  m->acked);
    if (e == ESP_OK) e = nvs_set_u32(h, "boot", m->boot);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK ? 0 : -1;
}

esp_err_t flash_hal_esp_open(flash_hal_t *hal, const char *name, uint8_t subtype)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                        (esp_partition_subtype_t)subtype, name);
    if (!p)
    {
        ESP_LOGE(TAG, "No existe la particion '%s' (revisa partitions.csv)", name);
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "Particion '%s': offset=0x%lx tamano=%lu KiB", name,
             (unsigned long)p->address, (unsigned long)(p->size / 1024));

    hal->read       = h_read;
    hal->write      = h_write;
    hal->erase      = h_erase;
    hal->meta_load  = h_meta_load;
    hal->meta_store = h_meta_store;
    hal->size       = p->size;
    hal->sector     = p->erase_size ? p->erase_size : 4096;
    hal->ctx        = (void *)p;
    return ESP_OK;
}
