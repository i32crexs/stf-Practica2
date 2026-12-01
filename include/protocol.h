/******************************************************************************
* FILENAME : protocol.h
*
* DESCRIPTION :
*   Protocolo de aplicacion ESP32 <-> receptor sobre TCP. Tramas de texto, una
*   por linea, terminadas en '\n', con CRC-32 en hexadecimal:
*
*       <TIPO>,<campo1>,<campo2>,...*<CRC32 en 8 digitos hex>\n
*
*   El CRC se calcula sobre todo el texto anterior al '*'.
*
*   ESP32 -> receptor
*       HELLO,<id>,<boot>,<uptime_ms>,<next_seq>,<pendientes>
*       LOG,<seq>,<boot>,<ts_ms>,<tipo>,<src>,<valor>,<aux>
*       PING,<uptime_ms>
*   receptor -> ESP32
*       READY,<ultima_seq_almacenada>      (respuesta a HELLO)
*       ACK,<seq>                          (confirmacion acumulativa)
*       NAK,<seq>                          (CRC erroneo: reenviar)
*       PONG,<uptime_ms>
*
*   Modulo portable: no depende de ESP-IDF.
******************************************************************************/
#ifndef __PROTOCOL_H__
#define __PROTOCOL_H__

#include <stdint.h>
#include <stddef.h>
#include "flashlog.h"

typedef enum { P_NONE = 0, P_HELLO, P_LOG, P_READY, P_ACK, P_NAK, P_PING, P_PONG } proto_type_t;

typedef struct {
    proto_type_t type;
    int          n;          /* numero de campos numericos tras el tipo */
    long         v[8];       /* campos numericos (con signo)            */
    char         id[24];     /* HELLO: identificador del dispositivo    */
} proto_msg_t;

/* Todas devuelven la longitud escrita (incluye '\n') o <0 si no cabe. */
int proto_encode_log  (char *out, size_t max, const log_record_t *r);
int proto_encode_hello(char *out, size_t max, const char *id, uint32_t boot,
                       uint32_t uptime_ms, uint32_t next_seq, uint32_t pending);
int proto_encode_u32  (char *out, size_t max, const char *tag, uint32_t value);

/* Valida CRC y descompone una linea (con o sin '\r\n' final).
 * 0 = OK, -1 = formato incorrecto, -2 = CRC incorrecto. */
int proto_parse(const char *line, proto_msg_t *m);

#endif
