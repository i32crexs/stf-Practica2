#include "crc32.h"

/* CRC-32 bit a bit: es lento pero ocupa 0 bytes de tabla y los datos son
 * minusculos (32 B por registro, < 150 B por trama). */
uint32_t crc32_calc(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = 0xFFFFFFFFu;

    while (len--)
    {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1u)));
    }
    return ~c;
}
