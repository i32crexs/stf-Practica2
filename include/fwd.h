/******************************************************************************
* FILENAME : fwd.h
*
* DESCRIPTION :
*   Motor "store & forward" (almacenar y reenviar) del log de cambios.
*
*   Tres modos, que se corresponden con los estados del sistema (system.h):
*
*     FWD_ONLINE  : hay enlace y no hay atrasos. Cada evento se envia directo
*                   por TCP y espera su ACK dentro de una ventana deslizante.
*     FWD_OFFLINE : no hay enlace. Cada evento se guarda en la flash.
*     FWD_SYNC    : el enlace ha vuelto. Se "expulsa" al receptor todo el log
*                   guardado en flash (en orden), mientras los eventos nuevos
*                   siguen guardandose en flash para no desordenar. Al
*                   vaciarse la flash se pasa a FWD_ONLINE.
*
*   Deteccion de fallos del enlace: error de envio/recepcion, ACK que no llega
*   en FWD_ACK_TIMEOUT_MS, silencio total mas de FWD_DEAD_MS (PING/PONG),
*   o el aviso externo fwd_link_down() (p. ej. Wi-Fi perdido).
*   Al caer el enlace, los eventos enviados y no confirmados se vuelcan a la
*   flash, de modo que no se pierde ninguno (entrega "al menos una vez";
*   el receptor elimina duplicados por numero de secuencia).
*
*   El motor es independiente del hardware: usa fwd_io_t para enviar/recibir/
*   medir tiempo, y flashlog_t para persistir. Por eso se prueba en el PC.
*
* Sistemas Tolerantes a Fallos - Universidad de Cordoba
******************************************************************************/
#ifndef __FWD_H__
#define __FWD_H__

#include <stdint.h>
#include <stdbool.h>
#include "flashlog.h"

#ifndef FWD_WINDOW
#define FWD_WINDOW          8       /* registros en vuelo sin confirmar        */
#endif
#ifndef FWD_ACK_TIMEOUT_MS
#define FWD_ACK_TIMEOUT_MS  3000    /* sin ACK en este tiempo -> enlace caido  */
#endif
#ifndef FWD_PING_MS
#define FWD_PING_MS         5000    /* keep-alive si no se ha transmitido nada */
#endif
#ifndef FWD_DEAD_MS
#define FWD_DEAD_MS         9000    /* sin recibir nada -> enlace caido        */
#endif
#ifndef FWD_COMMIT_EVERY
#define FWD_COMMIT_EVERY    64      /* persistir el ACK cada N confirmaciones  */
#endif

typedef enum { FWD_OFFLINE = 0, FWD_SYNC = 1, FWD_ONLINE = 2 } fwd_mode_t;

const char *fwd_mode_name(fwd_mode_t m);

typedef struct {
    int      (*send)(void *ctx, const char *buf, size_t len);   /* >=0 OK, <0 error      */
    int      (*recv_line)(void *ctx, char *buf, size_t max);    /* >0 linea, 0 nada, <0 cerrado/error */
    uint32_t (*now_ms)(void *ctx);
    void     (*sleep_ms)(void *ctx, uint32_t ms);
    void     (*on_mode)(void *ctx, fwd_mode_t from, fwd_mode_t to);   /* puede ser NULL */
    void     *ctx;
} fwd_io_t;

typedef struct {
    uint32_t sent;          /* tramas LOG enviadas (incluye reenvios)        */
    uint32_t acked;         /* registros confirmados                          */
    uint32_t stored;        /* registros guardados en flash                   */
    uint32_t drained;       /* registros enviados desde flash (fase SYNC)     */
    uint32_t retx;          /* reenvios por NAK                               */
    uint32_t link_downs;    /* caidas de enlace detectadas                    */
    uint32_t bad_frames;    /* tramas recibidas con CRC/formato erroneo       */
    uint32_t flash_errors;  /* fallos de escritura en flash                   */
    uint32_t flash_fail_consec;
} fwd_stats_t;

typedef struct {
    log_record_t rec;
    uint32_t     sent_ms;
} fwd_slot_t;

typedef struct {
    flashlog_t *log;
    fwd_io_t    io;
    fwd_mode_t  mode;
    fwd_slot_t  win[FWD_WINDOW];
    uint8_t     wn;                 /* ocupacion de la ventana */
    uint32_t    sync_sent_seq;      /* mayor seq ya enviada desde flash en SYNC */
    uint32_t    max_sent;           /* mayor seq enviada (y confirmada si la ventana esta vacia) */
    uint32_t    last_rx_ms, last_tx_ms;
    uint32_t    last_commit_ack;
    bool        in_overflow;
    fwd_stats_t st;
} fwd_t;

void fwd_init(fwd_t *f, flashlog_t *log, const fwd_io_t *io);

/* Genera un evento con la marca temporal actual y lo encamina segun el modo. */
int  fwd_push(fwd_t *f, uint8_t type, uint8_t src, int16_t value, int32_t aux);
/* Igual, pero con marca temporal propia (el evento nacio antes: p. ej. sensor). */
int  fwd_push_ts(fwd_t *f, uint32_t ts_ms, uint8_t type, uint8_t src, int16_t value, int32_t aux);

/* Enlace TCP establecido y handshake completado. 'receiver_last_seq' es la
 * ultima secuencia que el receptor declara tener (0 si ninguna). */
void fwd_link_up(fwd_t *f, uint32_t receiver_last_seq);

/* El enlace ha caido (o se sospecha). Vuelca la ventana a flash y pasa a OFFLINE. */
void fwd_link_down(fwd_t *f);

/* Debe llamarse con frecuencia (~20-50 ms): procesa ACK/NAK/PONG, vigila
 * tiempos, drena la flash en SYNC y emite keep-alives. */
void fwd_poll(fwd_t *f);

#endif
