/******************************************************************************
* FILENAME : main.c
*
* DESCRIPTION : Practica 2 (STF): TMR de temperatura (3 termistores + votador, de
*               la practica 1) cuyo log de CAMBIOS se envia por Wi-Fi a un
*               dispositivo, con respaldo en flash si se corta la comunicacion.
*
*   Maquina de estados (system.h) que describe el ENLACE con el receptor:
*
*       INIT --> OFFLINE <--------------------+
*                  | enlace recuperado        | enlace perdido
*                  v                          |
*                 SYNC --(flash vaciada)--> ONLINE
*
*       (cualquier estado) --(flash inutilizable o sensores en discrepancia)--> ERROR
*
*   Tareas:
*       TASK_WIFI     (core 0)  AP "STF-P2-LogFlash" o estacion con router
*       TASK_SENSOR   (core 0)  lee los 3 termistores (o los simula)
*       TASK_VOTADOR  (core 0)  voto mayoritario con mascara y diagnostico
*       TASK_MONITOR  (core 1)  consola, LED y detector de cambios -> eventos
*       TASK_COMMS    (core 1)  TCP + log en flash + reenvio (store & forward)
*
*   Flujo de datos:
*       sensor --rbuf_votador--> votador --rbuf_monitor--> monitor
*       monitor --rbuf_events--> comms --rbuf_status--> monitor
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* BASE :     codigo del Dr. Fernando Leon (fernando.leon@uco.es), Univ. de Cordoba
******************************************************************************/

#include <stdio.h>
#include <assert.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/ringbuf.h>
#include <freertos/semphr.h>
#include <esp_log.h>
#include <esp_event.h>
#include <esp_system.h>
#include <nvs_flash.h>

#include "config.h"
#include "system.h"

static const char *TAG = "STF_P2:main";

void app_main(void)
{
    system_t sys_stf_p2;
    ESP_LOGI(TAG, "Starting STF_P2 system (TMR + log por Wi-Fi con respaldo en flash)");
    system_create(&sys_stf_p2, SYS_NAME);

    // Estados del enlace con el receptor
    system_register_state(&sys_stf_p2, INIT);
    system_register_state(&sys_stf_p2, OFFLINE);
    system_register_state(&sys_stf_p2, SYNC);
    system_register_state(&sys_stf_p2, ONLINE);
    system_register_state(&sys_stf_p2, ERROR);
    system_set_default_state(&sys_stf_p2, INIT);

    system_task_t task_wifi;
    system_task_t task_sensor;
    system_task_t task_votador;
    system_task_t task_monitor;
    system_task_t task_comms;

    RingbufHandle_t rbuf_votador = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);   // sensor  -> votador
    RingbufHandle_t rbuf_monitor = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);   // votador -> monitor
    RingbufHandle_t rbuf_events  = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);   // monitor -> comms
    RingbufHandle_t rbuf_status  = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);   // comms   -> monitor

    task_sensor_args_t task_sensor_args = {
        .rbuf_votador = &rbuf_votador,
        .freq = SENSOR_PERIOD_HZ
    };

    // NOTA SOBRE LA MASCARA:
    // El ADC de 12 bits devuelve valores entre 0 y 4095 (0x0000 - 0x0FFF).
    // Con 0x0F00 comparamos solo los 4 bits mas altos del rango de 12 bits,
    // evitando que pequenas variaciones termicas normales disparen un aviso.
    task_votador_args_t task_votador_args = {
        .rbuf_votador = &rbuf_votador,
        .rbuf_monitor = &rbuf_monitor,
        .mask = 0x0F00,
        .N = 5
    };

    task_monitor_args_t task_monitor_args = {
        .rbuf_monitor = &rbuf_monitor,
        .rbuf_status = &rbuf_status,
        .rbuf_events = &rbuf_events
    };

    task_comms_args_t task_comms_args = {
        .rb_events = &rbuf_events,
        .rb_status = &rbuf_status,
        .sys = &sys_stf_p2
    };

    esp_err_t ret;

    STATE_MACHINE(sys_stf_p2)
    {
        STATE_MACHINE_BEGIN();

        STATE(INIT)
        {
            STATE_BEGIN();
            ESP_LOGI(TAG, "State: INIT");

            // NVS: la usa el Wi-Fi y los metadatos del log (reserva de secuencia, ultimo ACK, arranques)
            ret = nvs_flash_init();
            if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
            {
                ESP_ERROR_CHECK(nvs_flash_erase());
                ESP_ERROR_CHECK(nvs_flash_init());
            }

            ESP_LOGI(TAG, "starting wifi task...");
            system_task_start_in_core(&sys_stf_p2, &task_wifi, TASK_WIFI, "TASK_WIFI", TASK_WIFI_STACK_SIZE, NULL, 0, CORE0);

            ESP_LOGI(TAG, "starting comms task...");
            system_task_start_in_core(&sys_stf_p2, &task_comms, TASK_COMMS, "TASK_COMMS", TASK_COMMS_STACK_SIZE, &task_comms_args, 1, CORE1);

            ESP_LOGI(TAG, "starting monitor task...");
            system_task_start_in_core(&sys_stf_p2, &task_monitor, TASK_MONITOR, "TASK_MONITOR", TASK_MONITOR_STACK_SIZE, &task_monitor_args, 0, CORE1);

            ESP_LOGI(TAG, "starting votador task...");
            system_task_start_in_core(&sys_stf_p2, &task_votador, TASK_VOTADOR, "TASK_VOTADOR", TASK_VOTADOR_STACK_SIZE, &task_votador_args, 0, CORE0);

            ESP_LOGI(TAG, "starting sensor task...");
            system_task_start_in_core(&sys_stf_p2, &task_sensor, TASK_SENSOR, "TASK_SENSOR", TASK_SENSOR_STACK_SIZE, &task_sensor_args, 0, CORE0);

            // El estado siguiente lo decide TASK_COMMS: OFFLINE si el log en flash abre bien
            // (todavia no hay enlace: los eventos van a la flash) o ERROR si no.
            STATE_END();
        }

        STATE(OFFLINE)
        {
            STATE_BEGIN();
            ESP_LOGW(TAG, "State: OFFLINE -> los cambios se guardan en la flash");
            STATE_END();
        }

        STATE(SYNC)
        {
            STATE_BEGIN();
            ESP_LOGW(TAG, "State: SYNC -> volcando el log guardado al receptor");
            STATE_END();
        }

        STATE(ONLINE)
        {
            STATE_BEGIN();
            ESP_LOGI(TAG, "State: ONLINE -> los cambios se envian en directo");
            STATE_END();
        }

        STATE(ERROR)
        {
            STATE_BEGIN();
            ESP_LOGE(TAG, "State: ERROR -> deteniendo tareas y reiniciando en 10 s");
            // Detencion controlada de las tareas (system_task_stop, ver system.h)
            system_task_stop(&sys_stf_p2, &task_sensor, TASK_SENSOR_TIMEOUT_MS);
            system_task_stop(&sys_stf_p2, &task_votador, TASK_VOTADOR_TIMEOUT_MS);
            system_task_stop(&sys_stf_p2, &task_comms, TASK_COMMS_TIMEOUT_MS);
            system_task_stop(&sys_stf_p2, &task_monitor, TASK_MONITOR_TIMEOUT_MS);
            vTaskDelay(pdMS_TO_TICKS(10000));
            esp_restart();
            STATE_END();
        }

        STATE_MACHINE_END();
    }
}
