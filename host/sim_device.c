/******************************************************************************
* FILENAME : sim_device.c
*
* DESCRIPTION :
*   Simulador del ESP32 para el PC. Compila EXACTAMENTE el mismo nucleo que el
*   firmware (flashlog.c, fwd.c, protocol.c, sensor_model.c, crc32.c) y lo
*   conecta por TCP real con tools/Receiver.java, usando un fichero como flash
*   (host/hal_file.c). Reproduce el flujo de las tareas SENSOR y COMMS y el
*   formato de log del monitor, de modo que permite:
*       - probar el protocolo extremo a extremo sin hardware,
*       - cortar el receptor (o usar el boton "cortar enlace" del dashboard)
*         y comprobar que se acumula en "flash" y se vuelca al volver,
*       - simular un corte de alimentacion (--crash-after N) y comprobar la
*         recuperacion desde el fichero de flash al relanzar.
*
*   Uso:  sim_device.exe [--host 127.0.0.1] [--port 5000] [--flash flash_sim.bin]
*                        [--period 500] [--delta 50] [--seed-ms 0]
*                        [--duration S] [--crash-after N] [--reset-flash]
*
* Sistemas Tolerantes a Fallos - Universidad de Cordoba
******************************************************************************/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  typedef SOCKET sock_t;
  #define SOCK_INVALID INVALID_SOCKET
  #define sock_close closesocket
  static void sleep_ms_host(unsigned ms) { Sleep(ms); }
  static uint64_t ms_now(void)
  {
      LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
      return (uint64_t)(c.QuadPart * 1000LL / f.QuadPart);
  }
  static int sock_would_block(void) { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
#else
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <fcntl.h>
  #include <unistd.h>
  #include <errno.h>
  #include <time.h>
  typedef int sock_t;
  #define SOCK_INVALID (-1)
  #define sock_close close
  static void sleep_ms_host(unsigned ms) { usleep(ms * 1000u); }
  static uint64_t ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + t.tv_nsec / 1000000u; }
  static int sock_would_block(void) { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS; }
#endif

#include "flashlog.h"
#include "fwd.h"
#include "protocol.h"
#include "sensor_model.h"
#include "hal_file.h"

#define DEVICE_ID   "esp32-sim"
#define SENSOR_ID   1
#define FLASH_SIZE  (256u * 1024u)
#define SECTOR      4096u
#define BACKOFF_MIN 1000u
#define BACKOFF_MAX 8000u

/* Reloj del dispositivo simulado: milisegundos desde el arranque, como en el ESP32. */
static uint64_t t_boot;
static uint32_t uptime_ms(void) { return (uint32_t)(ms_now() - t_boot); }

/* ---- log con el mismo aspecto que la consola del ESP32 ---- */
static void elog(char lvl, const char *tag, const char *fmt, ...)
{
    char msg[300];
    va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    printf("%c (%lu) %s: %s\n", lvl, (unsigned long)uptime_ms(), tag, msg);
    fflush(stdout);
}

/* ---- enlace TCP no bloqueante (equivalente a src/link.c) ---- */
typedef struct { sock_t fd; char rx[192]; size_t rxlen; } link_t;

static void link_close(link_t *l)
{
    if (l->fd != SOCK_INVALID) sock_close(l->fd);
    l->fd = SOCK_INVALID; l->rxlen = 0;
}

static int link_connect_begin(link_t *l, const char *ip, int port)
{
    link_close(l);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = inet_addr(ip);
    sock_t fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == SOCK_INVALID) return -1;
#ifdef _WIN32
    u_long nb = 1; ioctlsocket(fd, FIONBIO, &nb);
#else
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
#endif
    int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    int rc = connect(fd, (struct sockaddr *)&a, sizeof a);
    if (rc != 0 && !sock_would_block()) { sock_close(fd); return -1; }
    l->fd = fd; l->rxlen = 0;
    return 0;
}

/* 0 = conectando, 1 = OK, -1 = fallo */
static int link_connect_poll(link_t *l)
{
    if (l->fd == SOCK_INVALID) return -1;
    fd_set wr, ex; FD_ZERO(&wr); FD_ZERO(&ex); FD_SET(l->fd, &wr); FD_SET(l->fd, &ex);
    struct timeval tv = { 0, 0 };
    int r = select((int)l->fd + 1, NULL, &wr, &ex, &tv);
    if (r == 0) return 0;
    if (r < 0 || FD_ISSET(l->fd, &ex)) return -1;
    int err = 0; socklen_t len = sizeof err;
    if (getsockopt(l->fd, SOL_SOCKET, SO_ERROR, (char *)&err, &len) < 0 || err) return -1;
    return 1;
}

/* Envia por el socket TCP (no bloqueante); devuelve <0 si el enlace se ha caido. */
static int link_send(void *ctx, const char *buf, size_t len)
{
    link_t *l = (link_t *)ctx;
    if (l->fd == SOCK_INVALID) return -1;
    size_t sent = 0; int stalls = 0;
    while (sent < len)
    {
        int n = send(l->fd, buf + sent, (int)(len - sent), 0);
        if (n > 0) { sent += (size_t)n; stalls = 0; continue; }
        if (n < 0 && sock_would_block() && stalls++ < 50) { sleep_ms_host(2); continue; }
        return -1;
    }
    return (int)sent;
}

static int link_recv_line(void *ctx, char *buf, size_t max)
{
    link_t *l = (link_t *)ctx;
    if (l->fd == SOCK_INVALID) return -1;
    if (l->rxlen < sizeof l->rx)
    {
        int n = recv(l->fd, l->rx + l->rxlen, (int)(sizeof l->rx - l->rxlen), 0);
        if (n > 0) l->rxlen += (size_t)n;
        else if (n == 0) return -1;
        else if (!sock_would_block()) return -1;
    }
    for (size_t i = 0; i < l->rxlen; i++)
        if (l->rx[i] == '\n')
        {
            size_t n = i < max - 1 ? i : max - 1;
            memcpy(buf, l->rx, n); buf[n] = 0;
            memmove(l->rx, l->rx + i + 1, l->rxlen - i - 1);
            l->rxlen -= i + 1;
            return (int)(n ? n : 1);
        }
    if (l->rxlen >= sizeof l->rx) l->rxlen = 0;
    return 0;
}

/* ---- contexto de comunicaciones (equivalente a comms_t) ---- */
typedef enum { NET_IDLE, NET_CONNECTING, NET_HANDSHAKE, NET_UP } net_phase_t;
typedef struct {
    link_t lnk; net_phase_t phase;
    uint32_t t0, next_try, backoff, attempt;
    flashlog_t *fl; fwd_t *fwd;
    const char *host; int port;
} comms_t;

/* Funciones de entrada/salida que se le pasan al motor fwd (fwd_io_t): enviar, recibir
 * una linea, leer el reloj, dormir y avisar de los cambios de modo. */
static uint32_t cb_now(void *c) { (void)c; return uptime_ms(); }
static void cb_sleep(void *c, uint32_t ms) { (void)c; sleep_ms_host(ms < 1 ? 1 : ms); }
static int comms_send(void *c, const char *b, size_t l) { return link_send(&((comms_t *)c)->lnk, b, l); }
static int comms_recv(void *c, char *b, size_t m) { return link_recv_line(&((comms_t *)c)->lnk, b, m); }
static void cb_mode(void *c, fwd_mode_t from, fwd_mode_t to)
{
    comms_t *cm = (comms_t *)c;
    elog('W', "STF_P2:task_comms", ">>> %s -> %s   (pendientes en flash: %lu)",
         fwd_mode_name(from), fwd_mode_name(to), (unsigned long)flashlog_pending(cm->fl));
}

/* Fallo de red: cierra el socket y programa el siguiente intento con espera
 * exponencial (1 -> 8 s), igual que task_comms.c en el ESP32. */
static void net_fail(comms_t *cm, const char *why)
{
    link_close(&cm->lnk);
    cm->phase = NET_IDLE;
    cm->next_try = uptime_ms() + cm->backoff;
    elog('W', "STF_P2:task_comms", "Enlace con el receptor no disponible (%s). Reintento en %lu ms", why, (unsigned long)cm->backoff);
    cm->backoff = cm->backoff * 2 > BACKOFF_MAX ? BACKOFF_MAX : cm->backoff * 2;
}

/* Maquina de estados de la conexion: IDLE -> CONNECTING -> HANDSHAKE (HELLO enviado, espera
 * READY) -> UP. Al recibir READY se avisa a fwd_link_up() y empieza la fase SYNC. */
static void net_step(comms_t *cm)
{
    uint32_t now = uptime_ms(); fwd_t *f = cm->fwd;
    switch (cm->phase)
    {
    case NET_IDLE:
        if (f->mode == FWD_OFFLINE && now >= cm->next_try)
        {
            cm->attempt++;
            elog('I', "STF_P2:task_comms", "Conectando con %s:%d (intento %lu)...", cm->host, cm->port, (unsigned long)cm->attempt);
            if (link_connect_begin(&cm->lnk, cm->host, cm->port) == 0) { cm->phase = NET_CONNECTING; cm->t0 = now; }
            else net_fail(cm, "no se pudo crear el socket");
        }
        break;
    case NET_CONNECTING:
    {
        int s = link_connect_poll(&cm->lnk);
        if (s == 1)
        {
            char line[96];
            int n = proto_encode_hello(line, sizeof line, DEVICE_ID, cm->fl->boot, now, cm->fl->next_seq, flashlog_pending(cm->fl));
            if (n > 0 && link_send(&cm->lnk, line, (size_t)n) >= 0)
            { elog('I', "STF_P2:task_comms", "TCP establecido. HELLO enviado, esperando READY..."); cm->phase = NET_HANDSHAKE; cm->t0 = now; }
            else net_fail(cm, "fallo al enviar HELLO");
        }
        else if (s < 0) net_fail(cm, "conexion rechazada");
        else if (now - cm->t0 > 3000) net_fail(cm, "tiempo de conexion agotado");
        break;
    }
    case NET_HANDSHAKE:
    {
        char line[160];
        int n = link_recv_line(&cm->lnk, line, sizeof line);
        if (n < 0) net_fail(cm, "el receptor cerro la conexion");
        else if (n > 0)
        {
            proto_msg_t m;
            if (proto_parse(line, &m) == 0 && m.type == P_READY && m.n >= 1)
            {
                elog('I', "STF_P2:task_comms", "READY: el receptor tiene hasta seq=%ld", m.v[0]);
                cm->phase = NET_UP; cm->backoff = BACKOFF_MIN; cm->attempt = 0;
                fwd_link_up(f, (uint32_t)m.v[0]);
            }
            else net_fail(cm, "respuesta de handshake invalida");
        }
        else if (now - cm->t0 > 2000) net_fail(cm, "el receptor no contesta al HELLO");
        break;
    }
    case NET_UP:
        if (f->mode == FWD_OFFLINE)
        { link_close(&cm->lnk); cm->phase = NET_IDLE; cm->next_try = now + cm->backoff; }
        break;
    }
}

/* ------------------------------------------------------------------ main */
int main(int argc, char **argv)
{
    const char *host = "127.0.0.1", *flash_path = "flash_sim.bin";
    int port = 5000, period = 500, delta = 50, crash_after = 0, duration = 0, reset_flash = 0;
    uint32_t seed_ms = 0;
    for (int i = 1; i < argc; i++)
    {
        if      (!strcmp(argv[i], "--host") && i + 1 < argc)        host = argv[++i];
        else if (!strcmp(argv[i], "--port") && i + 1 < argc)        port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--flash") && i + 1 < argc)       flash_path = argv[++i];
        else if (!strcmp(argv[i], "--period") && i + 1 < argc)      period = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--delta") && i + 1 < argc)       delta = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seed-ms") && i + 1 < argc)     seed_ms = (uint32_t)atol(argv[++i]);
        else if (!strcmp(argv[i], "--crash-after") && i + 1 < argc) crash_after = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--duration") && i + 1 < argc)    duration = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--reset-flash"))                 reset_flash = 1;
    }

#ifdef _WIN32
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    setvbuf(stdout, NULL, _IONBF, 0);
    t_boot = ms_now();

    if (reset_flash) { remove(flash_path); char m[300]; snprintf(m, sizeof m, "%s.meta", flash_path); remove(m); }

    elog('I', "STF_P2:main", "Starting STF_P2 system (SIMULADOR PC)  [%s -> %s:%d]", DEVICE_ID, host, port);

    static hal_file_t hf;
    hal_file_open(&hf, flash_path, FLASH_SIZE, SECTOR);
    flash_hal_t hal = hal_file_make(&hf);
    static flashlog_t fl; static fwd_t fwd; static comms_t cm;
    if (flashlog_init(&fl, &hal) != FL_OK) { elog('E', "STF_P2:task_comms", "No se pudo abrir el log en flash"); return 2; }
    elog('I', "STF_P2:flash", "Particion simulada '%s': %u KiB", flash_path, FLASH_SIZE / 1024);
    elog('I', "STF_P2:task_comms", "Log en flash: arranque #%lu, %lu registros, recuperados=%lu pendientes=%lu corruptos=%lu siguiente_seq=%lu",
         (unsigned long)fl.boot, (unsigned long)fl.nslots, (unsigned long)fl.st_recovered,
         (unsigned long)fl.pending, (unsigned long)fl.st_corrupt, (unsigned long)fl.next_seq);

    memset(&cm, 0, sizeof cm);
    cm.lnk.fd = SOCK_INVALID; cm.fl = &fl; cm.fwd = &fwd; cm.backoff = BACKOFF_MIN; cm.host = host; cm.port = port;
    fwd_io_t io = { comms_send, comms_recv, cb_now, cb_sleep, cb_mode, &cm };
    fwd_init(&fwd, &fl, &io);

    elog('W', "STF_P2:main", "State: OFFLINE -> los cambios se guardan en la flash");
    fwd_push(&fwd, EVT_BOOT, 0, 0, 1);

    chg_detector_t det = { false, 0 };
    uint64_t next_sample = ms_now(), last_report = 0;
    int16_t last_temp = 0; int events = 0;

    for (;;)
    {
        uint64_t t = ms_now();
        if (duration && uptime_ms() > (uint32_t)duration * 1000u) break;

        if (t >= next_sample)
        {
            next_sample += (uint64_t)period;
            int16_t centi = sim_temp_centi(uptime_ms() + seed_ms);
            if (chg_update(&det, centi, (int16_t)delta))
            {
                last_temp = centi;
                fwd_mode_t before = fwd.mode;
                elog('I', "STF_P2:task_sensor", "Cambio de temperatura: %.2f C -> evento", centi / 100.0f);
                fwd_push_ts(&fwd, uptime_ms(), EVT_TEMP, SENSOR_ID, centi, 0);
                if (before == FWD_ONLINE) elog('I', "STF_P2:task_comms", "T=%.2f C -> enviado por Wi-Fi", centi / 100.0f);
                else elog('W', "STF_P2:task_comms", "T=%.2f C -> GUARDADO EN FLASH (pendientes: %lu)", centi / 100.0f, (unsigned long)flashlog_pending(&fl));
                if (crash_after && ++events >= crash_after)
                {
                    elog('E', "STF_P2:main", "*** CORTE DE ALIMENTACION SIMULADO (%d eventos) ***", events);
                    hal_file_sync(&hf);
                    fflush(stdout);
                    _exit(3);
                }
            }
        }

        net_step(&cm);
        fwd_poll(&fwd);

        if (t - last_report >= 2000)
        {
            last_report = t;
            const fwd_stats_t *s = &fwd.st;
            const char *nm = fwd.mode == FWD_ONLINE ? "ONLINE " : fwd.mode == FWD_SYNC ? "SYNC   " : "OFFLINE";
            printf("[%s] T=%6.2f C | tx=%lu ack=%lu | flash: pend=%lu/%lu almac=%lu drenados=%lu | caidas=%lu retx=%lu\n",
                   nm, last_temp / 100.0f, (unsigned long)s->sent, (unsigned long)s->acked,
                   (unsigned long)flashlog_pending(&fl), (unsigned long)flashlog_capacity(&fl),
                   (unsigned long)s->stored, (unsigned long)s->drained, (unsigned long)s->link_downs, (unsigned long)s->retx);
        }
        sleep_ms_host(20);
    }

    flashlog_commit(&fl);
    hal_file_close(&hf);
    elog('I', "STF_P2:main", "Fin de la simulacion (--duration)");
    return 0;
}
