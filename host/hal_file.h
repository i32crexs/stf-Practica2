/* HAL de flash basado en un fichero (PC). Emula la semantica de una NOR:
 *  - borrar pone los bytes a 0xFF (por sectores)
 *  - escribir solo puede poner bits a 0 (AND con el contenido previo)
 * Incluye inyeccion de fallos para las pruebas:
 *  - tear_after: tras N bytes escritos "se va la luz" (escritura incompleta)
 *  - flip: invierte un bit en una direccion dada */
#ifndef __HAL_FILE_H__
#define __HAL_FILE_H__

#include <stdint.h>
#include <stdio.h>
#include "flashlog.h"

typedef struct {
    uint8_t *mem;           /* imagen de la flash en RAM */
    uint32_t size, sector;
    char     path[260];     /* fichero de persistencia ("" = solo RAM) */
    fl_meta_t meta;         /* "NVS" simulada */
    char     meta_path[270];
    long     tear_after;    /* <0 = desactivado */
    int      torn;          /* se ha producido una escritura interrumpida */
    int      dead;          /* "sin alimentacion": toda operacion falla hasta el reinicio */
    uint32_t erase_count;
    uint32_t write_count;
} hal_file_t;

/* Crea la flash (si 'path' existe la carga, si no la deja borrada a 0xFF). */
int  hal_file_open(hal_file_t *h, const char *path, uint32_t size, uint32_t sector);
void hal_file_close(hal_file_t *h);
void hal_file_sync(hal_file_t *h);              /* vuelca a fichero */
flash_hal_t hal_file_make(hal_file_t *h);

#endif
