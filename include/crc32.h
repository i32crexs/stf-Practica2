/******************************************************************************
* FILENAME : crc32.h
*
* DESCRIPTION : CRC-32 (IEEE 802.3, polinomio 0xEDB88320). Es el mismo CRC que
*               calcula zlib.crc32() y java.util.zip.CRC32 (el receptor), por lo que
*               ESP32 y receptor pueden verificarse mutuamente.
*               Modulo portable: no depende de ESP-IDF (se prueba en el PC).
******************************************************************************/
#ifndef __CRC32_H__
#define __CRC32_H__

#include <stdint.h>
#include <stddef.h>

uint32_t crc32_calc(const void *data, size_t len);

#endif
