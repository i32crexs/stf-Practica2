/**********************************************************************
* FILENAME : task_monitor.c
*
* DESCRIPTION : TASK_MONITOR (practica 1, ampliada en la practica 2).
*   - Recibe del votador la temperatura votada y la salud del TMR y la muestra.
*   - DETECTOR DE CAMBIOS: convierte el valor central a grados y, si cambia
*     SENSOR_DELTA_CENTI o cambia la salud del TMR, genera un evento (EVT_TEMP /
*     EVT_FAULT) que se envia a TASK_COMMS para registrarlo.
*   - Recibe de TASK_COMMS el estado del enlace y la flash: lo imprime cada 2 s
*     y maneja el LED (ONLINE fijo, SYNC rapido, OFFLINE lento, ERROR doble).
**********************************************************************/
// libc
#include <time.h>
#include <stdio.h>
#include <sys/time.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// esp
#include <driver/gpio.h>
#include <esp_system.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_timer.h>

// propias
#include "config.h"
#include "therm.h"
#include "sensor_model.h"

static const char *TAG = "STF_P2:task_monitor";

static const char *state_name(uint8_t st)
{
    switch (st)
    {
        case INIT:    return "INIT   ";
        case OFFLINE: return "OFFLINE";
        case SYNC:    return "SYNC   ";
        case ONLINE:  return "ONLINE ";
        case ERROR:   return "ERROR  ";
    }
    return "?      ";
}

static void led_update(uint8_t st, uint32_t tick)      // tick cada ~100 ms
{
    int on = 0;
    switch (st)
    {
        case ONLINE:  on = 1; break;
        case SYNC:    on = (tick % 2) == 0; break;                 // ~5 Hz
        case OFFLINE: on = (tick % 10) < 5; break;                 // 1 Hz
        case ERROR:   on = ((tick % 16) == 0) || ((tick % 16) == 2); break;
        default:      on = 0; break;
    }
    gpio_set_level(LED_GPIO, on);
}

static void send_event(RingbufHandle_t *rb, uint8_t type, int16_t value, int32_t aux)
{
    event_msg_t ev = {
        .ts_ms = (uint32_t)(esp_timer_get_time() / 1000ULL),
        .type = type, .src = SENSOR_ID, .value = value, .aux = aux
    };
    if (xRingbufferSend(*rb, &ev, sizeof(ev), 0) != pdTRUE)
        ESP_LOGW(TAG, "Buffer de eventos lleno: evento perdido");
}

SYSTEM_TASK(TASK_MONITOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG, "Task Monitor running");

    task_monitor_args_t* ptr_args = (task_monitor_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_mon = ptr_args->rbuf_monitor;
    RingbufHandle_t* rbuf_sta = ptr_args->rbuf_status;
    RingbufHandle_t* rbuf_ev  = ptr_args->rbuf_events;

    gpio_config_t io = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << LED_GPIO),
    };
    gpio_config(&io);

    size_t length;
    void *ptr;
    chg_detector_t det = { .have = false, .last = 0 };
    uint8_t last_faulty = 0, last_health = TMR_OK;
    uint32_t tick = 0;
    int16_t last_centi = 0;

    TASK_LOOP()
    {
        // 1) temperatura votada y diagnostico del TMR (desde el votador)
        ptr = xRingbufferReceive(*rbuf_mon, &length, pdMS_TO_TICKS(100));
        if (ptr != NULL)
        {
            monitor_msg_t msg = *((monitor_msg_t *) ptr);
            vRingbufferReturnItem(*rbuf_mon, ptr);

            // Valor central de los 3 sensores -> grados centigrados
            float temp_c = _therm_v2t(_therm_lsb2v(msg.median_lsb));
            int16_t centi = (int16_t)(temp_c * 100.0f + (temp_c < 0 ? -0.5f : 0.5f));
            last_centi = centi;

            if (msg.health == TMR_CRITICAL)
                printf("CRITICAL_ERROR: discrepancia significativa entre los 3 sensores. Deteniendo sistema...\n");
            else if (msg.health == TMR_WARNING)
                printf("WARNING: T = %.2f C | AVISO: sustituir sensor %u por discrepancia.\n", temp_c, msg.faulty_id);

            // Cambio de salud del TMR -> evento EVT_FAULT
            if (msg.faulty_id != last_faulty || msg.health != last_health)
            {
                ESP_LOGW(TAG, "Salud del TMR: sensor discrepante=%u, salud=%u", msg.faulty_id, msg.health);
                send_event(rbuf_ev, EVT_FAULT, msg.faulty_id, msg.health);
                last_faulty = msg.faulty_id;
                last_health = msg.health;
            }

            // Cambio de temperatura >= umbral -> evento EVT_TEMP
            if (msg.health != TMR_CRITICAL && chg_update(&det, centi, SENSOR_DELTA_CENTI))
            {
                ESP_LOGI(TAG, "Cambio de temperatura: %.2f C -> evento", centi / 100.0f);
                send_event(rbuf_ev, EVT_TEMP, centi, 0);
            }
        }

        // 2) estado del enlace y de la flash (desde comms), cada 2 s
        ptr = xRingbufferReceive(*rbuf_sta, &length, 0);
        if (ptr != NULL)
        {
            status_msg_t m = *((status_msg_t *) ptr);
            vRingbufferReturnItem(*rbuf_sta, ptr);

            printf("[%s] T=%6.2f C | tx=%lu ack=%lu | flash: pend=%lu/%lu almac=%lu drenados=%lu | "
                   "caidas=%lu retx=%lu | wifi: est=%u rssi=%d\n",
                   state_name(GET_ST_FROM_TASK()), last_centi / 100.0f,
                   (unsigned long)m.st.sent, (unsigned long)m.st.acked,
                   (unsigned long)m.pending, (unsigned long)m.capacity,
                   (unsigned long)m.st.stored, (unsigned long)m.st.drained,
                   (unsigned long)m.st.link_downs, (unsigned long)m.st.retx, m.stations, m.rssi);
        }

        led_update(GET_ST_FROM_TASK(), tick++);
    }

    ESP_LOGI(TAG, "Deteniendo la tarea Monitor...");
    gpio_set_level(LED_GPIO, 0);
    TASK_END();
}
