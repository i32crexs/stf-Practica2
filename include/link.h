/* Enlace TCP no bloqueante hacia el receptor. */
#ifndef __LINK_H__
#define __LINK_H__

#include <stdint.h>
#include <stddef.h>

typedef struct {
    int    fd;              /* -1 = cerrado */
    char   rx[192];         /* acumulador de bytes recibidos */
    size_t rxlen;
} link_t;

typedef enum { LINK_CONNECTING = 0, LINK_OK = 1, LINK_FAIL = -1 } link_state_t;

void         link_init(link_t *l);
int          link_connect_begin(link_t *l, const char *ip, uint16_t port); /* 0 OK, <0 error */
link_state_t link_connect_poll(link_t *l);
void         link_close(link_t *l);

/* Firmas compatibles con fwd_io_t */
int link_send(void *ctx, const char *buf, size_t len);          /* >=0 OK, <0 error */
int link_recv_line(void *ctx, char *buf, size_t max);           /* >0 linea, 0 nada, <0 cerrado/error */

#endif
