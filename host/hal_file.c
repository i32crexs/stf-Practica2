#include <stdlib.h>
#include <string.h>
#include "hal_file.h"

static int h_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    hal_file_t *h = (hal_file_t *)ctx;
    if (off + len > h->size) return -1;
    memcpy(buf, h->mem + off, len);
    return 0;
}

static int h_write(void *ctx, uint32_t off, const void *buf, uint32_t len)
{
    hal_file_t *h = (hal_file_t *)ctx;
    const uint8_t *p = (const uint8_t *)buf;
    if (off + len > h->size || h->dead) return -1;

    for (uint32_t i = 0; i < len; i++)
    {
        if (h->tear_after == 0)         /* se ha ido la luz a mitad de escritura */
        {
            h->torn = 1;
            h->dead = 1;                /* la CPU tampoco puede reintentar: no hay energia */
            h->tear_after = -1;
            hal_file_sync(h);
            return -1;
        }
        if (h->tear_after > 0) h->tear_after--;
        h->mem[off + i] &= p[i];        /* NOR: solo 1 -> 0 */
    }
    h->write_count++;
    hal_file_sync(h);
    return 0;
}

static int h_erase(void *ctx, uint32_t off, uint32_t len)
{
    hal_file_t *h = (hal_file_t *)ctx;
    if (off % h->sector || len % h->sector || off + len > h->size || h->dead) return -1;
    memset(h->mem + off, 0xFF, len);
    h->erase_count += len / h->sector;
    hal_file_sync(h);
    return 0;
}

static int h_meta_load(void *ctx, fl_meta_t *m)
{
    hal_file_t *h = (hal_file_t *)ctx;
    if (h->meta_path[0])
    {
        FILE *f = fopen(h->meta_path, "rb");
        if (f)
        {
            size_t n = fread(&h->meta, sizeof(h->meta), 1, f);
            fclose(f);
            if (n != 1) return -1;
        }
    }
    *m = h->meta;
    return 0;
}

static int h_meta_store(void *ctx, const fl_meta_t *m)
{
    hal_file_t *h = (hal_file_t *)ctx;
    if (h->dead) return -1;
    h->meta = *m;
    if (h->meta_path[0])
    {
        FILE *f = fopen(h->meta_path, "wb");
        if (!f) return -1;
        fwrite(&h->meta, sizeof(h->meta), 1, f);
        fclose(f);
    }
    return 0;
}

int hal_file_open(hal_file_t *h, const char *path, uint32_t size, uint32_t sector)
{
    memset(h, 0, sizeof(*h));
    h->size = size;
    h->sector = sector;
    h->tear_after = -1;
    h->mem = (uint8_t *)malloc(size);
    if (!h->mem) return -1;
    memset(h->mem, 0xFF, size);

    if (path && path[0])
    {
        strncpy(h->path, path, sizeof(h->path) - 1);
        snprintf(h->meta_path, sizeof(h->meta_path), "%s.meta", h->path);
        FILE *f = fopen(h->path, "rb");
        if (f)
        {
            size_t n = fread(h->mem, 1, size, f);
            (void)n;
            fclose(f);
        }
    }
    return 0;
}

void hal_file_sync(hal_file_t *h)
{
    if (!h->path[0]) return;
    FILE *f = fopen(h->path, "wb");
    if (!f) return;
    fwrite(h->mem, 1, h->size, f);
    fclose(f);
}

void hal_file_close(hal_file_t *h)
{
    hal_file_sync(h);
    free(h->mem);
    h->mem = NULL;
}

flash_hal_t hal_file_make(hal_file_t *h)
{
    flash_hal_t hal;
    memset(&hal, 0, sizeof(hal));
    hal.read = h_read;
    hal.write = h_write;
    hal.erase = h_erase;
    hal.meta_load = h_meta_load;
    hal.meta_store = h_meta_store;
    hal.size = h->size;
    hal.sector = h->sector;
    hal.ctx = h;
    return hal;
}
