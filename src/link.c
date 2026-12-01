/******************************************************************************
* FILENAME : link.c
*
* DESCRIPTION : Capa TCP sobre sockets BSD de lwIP.
*   - connect() no bloqueante con sondeo (la tarea comms sigue atendiendo
*     eventos mientras se conecta).
*   - TCP keep-alive del sistema operativo, como segunda red de seguridad
*     ademas del PING/PONG de la aplicacion.
*   - Recepcion por lineas ('\n') sin bloquear.
******************************************************************************/
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>

#include "link.h"

void link_init(link_t *l)
{
    l->fd = -1;
    l->rxlen = 0;
}

void link_close(link_t *l)
{
    if (l->fd >= 0)
    {
        shutdown(l->fd, SHUT_RDWR);
        close(l->fd);
    }
    l->fd = -1;
    l->rxlen = 0;
}

int link_connect_begin(link_t *l, const char *ip, uint16_t port)
{
    link_close(l);

    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1)
        return -1;

    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (fd < 0)
        return -1;

    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

    int on = 1, idle = 5, intvl = 2, cnt = 3;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));   /* tramas pequenas: sin retardo de Nagle */

    int rc = connect(fd, (struct sockaddr *)&a, sizeof(a));
    if (rc < 0 && errno != EINPROGRESS)
    {
        close(fd);
        return -1;
    }
    l->fd = fd;
    l->rxlen = 0;
    return 0;
}

link_state_t link_connect_poll(link_t *l)
{
    if (l->fd < 0)
        return LINK_FAIL;

    fd_set wr;
    FD_ZERO(&wr);
    FD_SET(l->fd, &wr);
    struct timeval tv = { 0, 0 };
    int r = select(l->fd + 1, NULL, &wr, NULL, &tv);
    if (r == 0)
        return LINK_CONNECTING;
    if (r < 0)
        return LINK_FAIL;

    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(l->fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0)
        return LINK_FAIL;
    return LINK_OK;
}

int link_send(void *ctx, const char *buf, size_t len)
{
    link_t *l = (link_t *)ctx;
    if (l->fd < 0)
        return -1;

    size_t sent = 0;
    int stalls = 0;
    while (sent < len)
    {
        int n = send(l->fd, buf + sent, len - sent, 0);
        if (n > 0) { sent += (size_t)n; stalls = 0; continue; }
        if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN) && stalls++ < 50)
        {
            vTaskDelay(1);                 /* buffer de envio lleno: se espera un poco */
            continue;
        }
        return -1;
    }
    return (int)sent;
}

int link_recv_line(void *ctx, char *buf, size_t max)
{
    link_t *l = (link_t *)ctx;
    if (l->fd < 0)
        return -1;

    /* 1) traer lo que haya */
    if (l->rxlen < sizeof(l->rx))
    {
        int n = recv(l->fd, l->rx + l->rxlen, sizeof(l->rx) - l->rxlen, MSG_DONTWAIT);
        if (n > 0)
            l->rxlen += (size_t)n;
        else if (n == 0)
            return -1;                                   /* el receptor cerro */
        else if (errno != EWOULDBLOCK && errno != EAGAIN)
            return -1;                                   /* error de socket */
    }

    /* 2) extraer una linea completa si la hay */
    for (size_t i = 0; i < l->rxlen; i++)
    {
        if (l->rx[i] == '\n')
        {
            size_t n = i < max - 1 ? i : max - 1;
            memcpy(buf, l->rx, n);
            buf[n] = '\0';
            memmove(l->rx, l->rx + i + 1, l->rxlen - i - 1);
            l->rxlen -= i + 1;
            return (int)(n ? n : 1);
        }
    }
    if (l->rxlen >= sizeof(l->rx))
        l->rxlen = 0;                                    /* basura sin '\n': se descarta */
    return 0;
}
