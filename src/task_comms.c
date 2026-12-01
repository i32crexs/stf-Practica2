/**********************************************************************
* FILENAME : task_comms.c
*
* DESCRIPTION : Tarea COMMS: el corazon del sistema.
*
*   Cada iteracion (~50 ms):
*     1. Recoge los eventos que ha generado el sensor (RingBuffer) y los
*        encamina con el motor store&forward (fwd.c):
*          ONLINE  -> se envian por TCP y esperan su ACK
*          OFFLINE -> se guardan en la flash (flashlog.c)
*          SYNC    -> se guardan en la flash tras el atraso pendiente
*     2. Supervisa el enlace: espera al Wi-Fi, abre el socket sin bloquear,
*        hace el handshake HELLO/READY y reintenta con espera exponencial.
*     3. Ejecuta fwd_poll(): ACK/NAK, timeouts, vaciado de la flash, PING.
*     4. Cada 2 s manda un resumen de estado al monitor.
*
*   Los cambios de modo se trasladan a la maquina de estados del sistema
*   (system.h) con SWITCH_ST().
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
**********************************************************************/

#include <stdio.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <esp_log.h>
#include <esp_timer.h>
#include <esp_system.h>

#include "config.h"
#include "flashlog.h"
#include "flash_hal_esp.h"
#include "fwd.h"
#include "link.h"
#include "protocol.h"
#include "wifi.h"

static const char *TAG = "STF_P2:task_comms";

typedef enum { NET_IDLE, NET_CONNECTING, NET_HANDSHAKE, NET_UP } net_phase_t;

typedef struct {
    system_t   *sys;
    link_t      lnk;
    net_phase_t phase;
    uint32_t    t0;            // inicio de la fase actual
    uint32_t    next_try;      // no reintentar antes de este instante
    uint32_t    backoff;
    uint32_t    attempt;
    flashlog_t *fl;
    fwd_t      *fwd;
} comms_t;

/* --------------------------------------------- callbacks hacia el motor fwd */
/* fwd llama a estas funciones con io.ctx = comms_t*; el link_t esta dentro. */
static int comms_send(void *c, const char *b, size_t l)
{
    return link_send(&((comms_t *)c)->lnk, b, l);
}

static int comms_recv(void *c, char *b, size_t m)
{
    return link_recv_line(&((comms_t *)c)->lnk, b, m);
}

static uint32_t cb_now(void *c)
{
    (void)c;
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static void cb_sleep(void *c, uint32_t ms)
{
    (void)c;
    vTaskDelay(ms < 10 ? 1 : pdMS_TO_TICKS(ms));
}

static void cb_mode(void *c, fwd_mode_t from, fwd_mode_t to)
{
    comms_t *cm = (comms_t *)c;
    static const uint8_t st[] = { OFFLINE, SYNC, ONLINE };    // indexado por fwd_mode_t
    ESP_LOGW(TAG, ">>> %s -> %s   (pendientes en flash: %lu)",
             fwd_mode_name(from), fwd_mode_name(to),
             (unsigned long)(cm->fl ? flashlog_pending(cm->fl) : 0));
    SWITCH_ST(cm->sys, st[to]);
}

/* --------------------------------------------------- supervisor del enlace */
static void net_fail(comms_t *cm, const char *why)
{
    uint32_t now = cb_now(NULL);
    link_close(&cm->lnk);
    cm->phase = NET_IDLE;
    cm->next_try = now + cm->backoff;
    ESP_LOGW(TAG, "Enlace con el receptor no disponible (%s). Reintento en %lu ms", why, (unsigned long)cm->backoff);
    cm->backoff = cm->backoff * 2 > LINK_BACKOFF_MAX_MS ? LINK_BACKOFF_MAX_MS : cm->backoff * 2;
}

static void net_step(comms_t *cm)
{
    uint32_t now = cb_now(NULL);
    fwd_t *f = cm->fwd;

    switch (cm->phase)
    {
        case NET_IDLE:
            if (f->mode == FWD_OFFLINE && wifi_up() && now >= cm->next_try)
            {
                cm->attempt++;
                ESP_LOGI(TAG, "Conectando con %s:%d (intento %lu)...", SERVER_IP, SERVER_PORT, (unsigned long)cm->attempt);
                if (link_connect_begin(&cm->lnk, SERVER_IP, SERVER_PORT) == 0)
                {
                    cm->phase = NET_CONNECTING;
                    cm->t0 = now;
                }
                else
                    net_fail(cm, "no se pudo crear el socket");
            }
            break;

        case NET_CONNECTING:
        {
            link_state_t s = link_connect_poll(&cm->lnk);
            if (s == LINK_OK)
            {
                char line[96];
                int n = proto_encode_hello(line, sizeof(line), DEVICE_ID, cm->fl->boot, now,
                                           cm->fl->next_seq, flashlog_pending(cm->fl));
                if (n > 0 && link_send(&cm->lnk, line, (size_t)n) >= 0)
                {
                    ESP_LOGI(TAG, "TCP establecido. HELLO enviado, esperando READY...");
                    cm->phase = NET_HANDSHAKE;
                    cm->t0 = now;
                }
                else
                    net_fail(cm, "fallo al enviar HELLO");
            }
            else if (s == LINK_FAIL)
                net_fail(cm, "conexion rechazada");
            else if (now - cm->t0 > LINK_CONNECT_TIMEOUT_MS)
                net_fail(cm, "tiempo de conexion agotado");
            break;
        }

        case NET_HANDSHAKE:
        {
            char line[160];
            int n = link_recv_line(&cm->lnk, line, sizeof(line));
            if (n < 0)
                net_fail(cm, "el receptor cerro la conexion");
            else if (n > 0)
            {
                proto_msg_t m;
                if (proto_parse(line, &m) == 0 && m.type == P_READY && m.n >= 1)
                {
                    ESP_LOGI(TAG, "READY: el receptor tiene hasta seq=%ld", m.v[0]);
                    cm->phase = NET_UP;
                    cm->backoff = LINK_BACKOFF_MIN_MS;
                    cm->attempt = 0;
                    fwd_link_up(f, (uint32_t)m.v[0]);          // -> SYNC u ONLINE
                }
                else
                    net_fail(cm, "respuesta de handshake invalida");
            }
            else if (now - cm->t0 > LINK_HANDSHAKE_TIMEOUT_MS)
                net_fail(cm, "el receptor no contesta al HELLO");
            break;
        }

        case NET_UP:
            if (f->mode == FWD_OFFLINE)
            {
                // fwd detecto la caida (error de socket, ACK perdido, silencio...)
                link_close(&cm->lnk);
                cm->phase = NET_IDLE;
                cm->next_try = now + cm->backoff;
            }
            else if (!wifi_up())
            {
                ESP_LOGW(TAG, "Wi-Fi caido: se declara el enlace perdido");
                fwd_link_down(f);
                link_close(&cm->lnk);
                cm->phase = NET_IDLE;
                cm->next_try = now + cm->backoff;
            }
            break;
    }
}

/* --------------------------------------------------------------------- tarea */
SYSTEM_TASK(TASK_COMMS)
{
    TASK_BEGIN();
    ESP_LOGI(TAG, "Task Comms running");

    task_comms_args_t *args = (task_comms_args_t *) TASK_ARGS;
    RingbufHandle_t *rb_ev  = args->rb_events;
    RingbufHandle_t *rb_mon = args->rb_status;

    // --- flash: log circular + metadatos ---
    static flashlog_t fl;           // estaticos: viven mientras viva la tarea (pila pequena)
    static fwd_t      fwd;
    static comms_t    cm;

    flash_hal_t hal;
    if (flash_hal_esp_open(&hal, LOG_PARTITION_NAME, LOG_PARTITION_SUBTYPE) != ESP_OK ||
        flashlog_init(&fl, &hal) != FL_OK)
    {
        ESP_LOGE(TAG, "No se pudo abrir el log en flash");
        SWITCH_ST_FROM_TASK(ERROR);
        while (uxSemaphoreGetCount(__task->sys_task_stop)) vTaskDelay(pdMS_TO_TICKS(100));
        TASK_END();
    }
    ESP_LOGI(TAG, "Log en flash: arranque #%lu, %lu registros, recuperados=%lu pendientes=%lu corruptos=%lu siguiente_seq=%lu",
             (unsigned long)fl.boot, (unsigned long)fl.nslots, (unsigned long)fl.st_recovered,
             (unsigned long)fl.pending, (unsigned long)fl.st_corrupt, (unsigned long)fl.next_seq);

    SWITCH_ST_FROM_TASK(OFFLINE);       // aun sin enlace: los eventos van a la flash

    memset(&cm, 0, sizeof(cm));
    cm.sys = args->sys;
    cm.fl = &fl;
    cm.fwd = &fwd;
    cm.backoff = LINK_BACKOFF_MIN_MS;
    link_init(&cm.lnk);

    fwd_io_t io = {
        .send = comms_send, .recv_line = comms_recv,
        .now_ms = cb_now, .sleep_ms = cb_sleep, .on_mode = cb_mode, .ctx = &cm
    };
    fwd_init(&fwd, &fl, &io);

    // marca de arranque en el log (aux = motivo de reset)
    fwd_push(&fwd, EVT_BOOT, 0, 0, (int32_t)esp_reset_reason());

    uint32_t last_report = 0;

    TASK_LOOP()
    {
        // 1) eventos del sensor
        size_t len;
        void *ptr = xRingbufferReceive(*rb_ev, &len, pdMS_TO_TICKS(50));
        for (int n = 0; ptr != NULL && n < 32; n++)
        {
            event_msg_t e = *((event_msg_t *) ptr);
            vRingbufferReturnItem(*rb_ev, ptr);

            fwd_mode_t before = fwd.mode;
            fwd_push_ts(&fwd, e.ts_ms, e.type, e.src, e.value, e.aux);
            if (e.type == EVT_TEMP)
            {
                if (before == FWD_ONLINE)
                    ESP_LOGI(TAG, "T=%.2f C -> enviado por Wi-Fi", e.value / 100.0f);
                else
                    ESP_LOGW(TAG, "T=%.2f C -> GUARDADO EN FLASH (pendientes: %lu)", e.value / 100.0f,
                             (unsigned long)flashlog_pending(&fl));
            }
            else if (e.type == EVT_FAULT)
                ESP_LOGW(TAG, "Fallo de sensor registrado en el log (sensor %d, salud %ld)", (int)e.value, (long)e.aux);
            ptr = xRingbufferReceive(*rb_ev, &len, 0);
        }

        // 2) enlace  3) protocolo
        net_step(&cm);
        fwd_poll(&fwd);

        // 4) salud de la flash: 3 fallos de escritura seguidos = flash inutilizable
        if (fwd.st.flash_fail_consec >= 3)
        {
            ESP_LOGE(TAG, "Fallos repetidos de escritura en flash");
            SWITCH_ST_FROM_TASK(ERROR);
            fwd.st.flash_fail_consec = 0;
        }

        // 5) informe al monitor
        uint32_t now = cb_now(NULL);
        if (now - last_report >= 2000)
        {
            last_report = now;
            status_msg_t mm = {
                .mode = (uint8_t)fwd.mode,
                .pending = flashlog_pending(&fl),
                .capacity = flashlog_capacity(&fl),
                .rssi = (int8_t)wifi_rssi(),
                .stations = wifi_stations(),
                .st = fwd.st
            };
            xRingbufferSend(*rb_mon, &mm, sizeof(mm), 0);
        }
    }

    ESP_LOGI(TAG, "Deteniendo la tarea...");
    link_close(&cm.lnk);
    TASK_END();
}

