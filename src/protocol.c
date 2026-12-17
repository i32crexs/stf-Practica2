/******************************************************************************
* FILENAME : protocol.c
*
* DESCRIPTION : Codificacion y decodificacion de tramas. Ver protocol.h.
******************************************************************************/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "protocol.h"
#include "crc32.h"

/* Construye la trama final: "<payload>*<CRC32 en 8 digitos hex>\n".
 * Devuelve la longitud escrita, o -1 si no cabe en el buffer de salida. El CRC
 * detecta tramas alteradas en el camino (deteccion de errores por redundancia). */
static int frame(char *out, size_t max, const char *payload)
{
    uint32_t c = crc32_calc(payload, strlen(payload));
    int n = snprintf(out, max, "%s*%08lX\n", payload, (unsigned long)c);
    return (n < 0 || (size_t)n >= max) ? -1 : n;
}

/* Trama LOG: un registro del log (evento) listo para enviarlo al receptor. */
int proto_encode_log(char *out, size_t max, const log_record_t *r)
{
    char p[120];
    snprintf(p, sizeof(p), "LOG,%lu,%lu,%lu,%u,%u,%d,%ld",
             (unsigned long)r->seq, (unsigned long)r->boot, (unsigned long)r->ts_ms,
             (unsigned)r->type, (unsigned)r->src, (int)r->value, (long)r->aux);
    return frame(out, max, p);
}

/* Trama HELLO: saludo al conectar. Dice quien es el dispositivo, cuantos
 * registros tiene pendientes en la flash y cual sera su proxima secuencia; el
 * receptor contesta con READY indicando que es lo ultimo que tiene guardado. */
int proto_encode_hello(char *out, size_t max, const char *id, uint32_t boot,
                       uint32_t uptime_ms, uint32_t next_seq, uint32_t pending)
{
    char p[96];
    snprintf(p, sizeof(p), "HELLO,%.20s,%lu,%lu,%lu,%lu", id,
             (unsigned long)boot, (unsigned long)uptime_ms,
             (unsigned long)next_seq, (unsigned long)pending);
    return frame(out, max, p);
}

/* Trama generica de una etiqueta y un numero: PING, PONG, ACK, NAK o READY. */
int proto_encode_u32(char *out, size_t max, const char *tag, uint32_t value)
{
    char p[40];
    snprintf(p, sizeof(p), "%.8s,%lu", tag, (unsigned long)value);
    return frame(out, max, p);
}

/* Valida y descompone una linea recibida. Pasos: (1) quita el salto de linea,
 * (2) separa el CRC tras el ultimo '*', (3) recalcula el CRC del texto y lo
 * compara (-2 si no coincide: trama danada, el receptor pedira reenvio con NAK),
 * (4) trocea los campos por comas y (5) identifica el tipo de mensaje. */
int proto_parse(const char *line, proto_msg_t *m)
{
    char buf[160];
    size_t len = strlen(line);
    while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        len--;
    if (len == 0 || len >= sizeof(buf))
        return -1;

    memcpy(buf, line, len);
    buf[len] = '\0';

    char *star = strrchr(buf, '*');
    if (!star || strlen(star + 1) != 8)
        return -1;

    char *end = NULL;
    unsigned long crc = strtoul(star + 1, &end, 16);
    if (!end || *end != '\0')
        return -1;

    *star = '\0';
    if (crc32_calc(buf, strlen(buf)) != (uint32_t)crc)
        return -2;

    memset(m, 0, sizeof(*m));

    /* separa por comas */
    char *tok = buf;
    int idx = 0;
    char *tag = NULL;
    while (tok)
    {
        char *comma = strchr(tok, ',');
        if (comma) *comma = '\0';

        if (idx == 0)
            tag = tok;
        else if (idx == 1 && strcmp(tag, "HELLO") == 0)
            strncpy(m->id, tok, sizeof(m->id) - 1);
        else if (m->n < 8)
            m->v[m->n++] = strtol(tok, NULL, 10);

        idx++;
        tok = comma ? comma + 1 : NULL;
    }

    /* identifica el tipo de mensaje por su etiqueta */
    if      (!strcmp(tag, "HELLO")) m->type = P_HELLO;
    else if (!strcmp(tag, "LOG"))   m->type = P_LOG;
    else if (!strcmp(tag, "READY")) m->type = P_READY;
    else if (!strcmp(tag, "ACK"))   m->type = P_ACK;
    else if (!strcmp(tag, "NAK"))   m->type = P_NAK;
    else if (!strcmp(tag, "PING"))  m->type = P_PING;
    else if (!strcmp(tag, "PONG"))  m->type = P_PONG;
    else return -1;
    return 0;
}
