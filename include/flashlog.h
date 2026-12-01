/******************************************************************************
* FILENAME : flashlog.h
*
* DESCRIPTION :
*   Log circular tolerante a fallos sobre memoria flash (NOR) o similar.
*
*   - Registros de tamano fijo (32 B) con CRC-32 propio: un registro a medio
*     escribir (corte de alimentacion) se detecta y se ignora al arrancar.
*   - Escritura secuencial. Al entrar en un sector nuevo se borra (solo si no
*     esta ya en blanco). Cuando el anillo da la vuelta se sobrescribe lo mas
*     antiguo (politica "drop-oldest") y se contabilizan los registros
*     pendientes que se pierden (st_dropped).
*   - Cada registro lleva un numero de secuencia global estrictamente
*     creciente. Los numeros se reservan por bloques en la memoria de
*     metadatos (NVS) para que NUNCA se reutilice un numero tras un reinicio.
*   - Se recuerda hasta que secuencia ha confirmado (ACK) el receptor, de forma
*     que tras un reinicio solo se reenvia lo pendiente.
*   - Cada escritura se verifica leyendo de vuelta; si falla, se salta el slot.
*
*   El acceso al hardware se abstrae con flash_hal_t: en el ESP32 se implementa
*   con esp_partition + NVS (flash_hal_esp.c) y en el PC con un fichero
*   (host/hal_file.c), lo que permite probar el modulo con gcc.
*
* Sistemas Tolerantes a Fallos - Universidad de Cordoba
******************************************************************************/
#ifndef __FLASHLOG_H__
#define __FLASHLOG_H__

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define FL_REC_SIZE      32u
#define FL_SEQ_BLOCK     64u     /* numeros de secuencia reservados por bloque */

/* tipos de evento */
enum {
    EVT_BOOT     = 1,   /* arranque del sistema              aux = motivo de reset */
    EVT_TEMP     = 2,   /* cambio de temperatura             value = centesimas de grado */
    EVT_STATE    = 3,   /* cambio de estado del sistema      value = nuevo, aux = anterior */
    EVT_OVERFLOW = 4,    /* registros perdidos por flash llena aux = cantidad */
    EVT_FAULT    = 5    /* sensor del TMR discrepante  value = id (0 = ok), aux = salud */
};

/* Registro de log: 32 bytes exactos (128 por sector de 4 KiB) */
typedef struct __attribute__((packed)) {
    uint32_t seq;       /* numero de secuencia (>=1)                */
    uint32_t boot;      /* contador de arranques                     */
    uint32_t ts_ms;     /* ms desde el arranque (reloj monotono)     */
    uint8_t  type;      /* EVT_*                                     */
    uint8_t  src;       /* identificador del sensor/origen           */
    int16_t  value;     /* dato principal                            */
    int32_t  aux;       /* dato auxiliar                             */
    uint8_t  rsv[8];    /* reservado (0)                             */
    uint32_t crc;       /* CRC-32 de los 28 bytes anteriores         */
} log_record_t;

_Static_assert(sizeof(log_record_t) == FL_REC_SIZE, "log_record_t debe medir 32 bytes");

/* metadatos persistentes (NVS en el ESP32) */
typedef struct {
    uint32_t reserved;  /* limite superior de seq ya reservado     */
    uint32_t acked;     /* ultima seq confirmada por el receptor    */
    uint32_t boot;      /* contador de arranques                    */
} fl_meta_t;

/* Capa de abstraccion del hardware */
typedef struct {
    int (*read)(void *ctx, uint32_t off, void *buf, uint32_t len);          /* 0 = OK */
    int (*write)(void *ctx, uint32_t off, const void *buf, uint32_t len);   /* 0 = OK */
    int (*erase)(void *ctx, uint32_t off, uint32_t len);                    /* 0 = OK, alineado a sector */
    int (*meta_load)(void *ctx, fl_meta_t *m);                              /* 0 = OK */
    int (*meta_store)(void *ctx, const fl_meta_t *m);                       /* 0 = OK */
    uint32_t size;      /* tamano de la region de log en bytes */
    uint32_t sector;    /* tamano de sector de borrado (4096)  */
    void *ctx;
} flash_hal_t;

typedef struct {
    flash_hal_t hal;
    uint32_t nslots, sps, nsectors;   /* geometria */
    uint32_t head;                    /* siguiente slot a escribir          */
    uint32_t rd;                      /* cursor: primer registro sin enviar */
    uint32_t pending;                 /* registros validos sin confirmar    */
    uint32_t next_seq;                /* siguiente seq a asignar            */
    uint32_t reserved;                /* seq reservadas hasta este valor    */
    uint32_t acked;                   /* ultima seq confirmada              */
    uint32_t boot;                    /* arranque actual                    */
    uint32_t dropped_unreported;      /* perdidos aun sin anotar en el log  */
    /* estadisticas */
    uint32_t st_appended, st_dropped, st_corrupt, st_erased, st_write_err, st_recovered;
} flashlog_t;

#define FL_OK         0
#define FL_ERR_PARAM -1
#define FL_ERR_IO    -2

/* Abre el log: escanea la region, descarta registros corruptos, recupera
 * cabeza, cursor, numero de secuencia y pendientes. */
int  flashlog_init(flashlog_t *fl, const flash_hal_t *hal);

/* Reserva el siguiente numero de secuencia (persistiendo por bloques). */
uint32_t flashlog_alloc_seq(flashlog_t *fl);

/* Anade un registro (con seq ya asignada y creciente). Calcula el CRC. */
int  flashlog_append(flashlog_t *fl, const log_record_t *rec);

/* Devuelve (1) el primer registro pendiente con seq > after_seq; 0 si no hay. */
int  flashlog_peek_after(flashlog_t *fl, uint32_t after_seq, log_record_t *out);

/* Confirma todos los registros con seq <= 'seq' (ACK acumulativo). */
void flashlog_ack(flashlog_t *fl, uint32_t seq);

/* Persiste el ultimo ACK (y la reserva de seq) en los metadatos. */
int  flashlog_commit(flashlog_t *fl);

/* Garantiza que las proximas secuencias sean >= min_next (el receptor va por delante). */
void flashlog_bump_seq(flashlog_t *fl, uint32_t min_next);

/* Devuelve y pone a cero los registros perdidos por sobreescritura. */
uint32_t flashlog_take_dropped(flashlog_t *fl);

static inline uint32_t flashlog_pending(const flashlog_t *fl)  { return fl->pending; }
static inline uint32_t flashlog_capacity(const flashlog_t *fl) { return fl->nslots - fl->sps; }

#endif
