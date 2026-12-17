/******************************************************************************
* FILENAME : task_votador.c
*
* DESCRIPTION :
*   Tarea VOTADOR: implementa el TMR (redundancia modular triple). Compara las tres
*   lecturas, vota por mayoria bit a bit (solo sobre los bits de la mascara),
*   diagnostica que sensor discrepa (salud OK / AVISO / CRITICO) y envia al monitor el valor votado
*   junto con ese diagnostico. Enmascara el fallo de un sensor sin interrumpir el servicio.
*
* Sistemas Tolerantes a Fallos - Universidad de Cordoba
******************************************************************************/
// libc
#include <stdio.h>
#include <string.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// esp
#include <esp_system.h>
#include <esp_event.h>
#include <esp_log.h>

// propias
#include "config.h"
#include "sensor_model.h"

static const char *TAG = "STF_P2:task_votador";

// TMR con diagnostico (practica 1, punto 6).
//
// Cambios respecto a la practica 1: la salud del TMR ya no es un estado de la
// maquina del sistema (esa describe el enlace con el receptor). Se informa al
// monitor en cada mensaje (health / faulty_id) y alli se registra como evento.
// Solo el caso CRITICAL (los tres sensores discrepan) lleva al sistema a ERROR.
SYSTEM_TASK(TASK_VOTADOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG, "Task Votador running (TMR con diagnostico)");

    task_votador_args_t* ptr_args = (task_votador_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_vot = ptr_args->rbuf_votador;
    RingbufHandle_t* rbuf_mon = ptr_args->rbuf_monitor;
    uint16_t mask = ptr_args->mask;
    uint8_t N = ptr_args->N;

    size_t length;
    void *ptr_rx;
    void *ptr_tx;

    int i = 0;
    uint8_t faulty_sensor = 0;      // 0 = todos OK, 1..3 = sensor discrepante
    uint8_t health = TMR_OK;

    TASK_LOOP()
    {
        ptr_rx = xRingbufferReceive(*rbuf_vot, &length, pdMS_TO_TICKS(1000));

        if (ptr_rx != NULL)
        {
            votador_msg_t msg_in = *((votador_msg_t *) ptr_rx);
            vRingbufferReturnItem(*rbuf_vot, ptr_rx);

            uint16_t A = msg_in.lsb1;
            uint16_t B = msg_in.lsb2;
            uint16_t C = msg_in.lsb3;
            i++;

            // 1. Votacion logica mayoritaria aplicando la mascara
            uint16_t R = (((A & B) | (A & C) | (B & C)) & mask);

            // 2. Comprobacion del estado de los sensores cada N periodos
            if (i % N == 0)
            {
                uint16_t Am = A & mask;
                uint16_t Bm = B & mask;
                uint16_t Cm = C & mask;

                if (Am == Bm && Bm == Cm)
                {
                    // Caso i: los tres sensores coinciden dentro de la mascara
                    faulty_sensor = 0;
                    health = TMR_OK;
                }
                else if (Am == Bm && Am != Cm)
                {
                    faulty_sensor = 3;          // caso ii: discrepa el sensor 3
                    health = TMR_WARNING;
                }
                else if (Am == Cm && Am != Bm)
                {
                    faulty_sensor = 2;          // caso ii: discrepa el sensor 2
                    health = TMR_WARNING;
                }
                else if (Bm == Cm && Bm != Am)
                {
                    faulty_sensor = 1;          // caso ii: discrepa el sensor 1
                    health = TMR_WARNING;
                }
                else
                {
                    // Caso iii: discrepancias significativas entre los tres sensores
                    health = TMR_CRITICAL;
                    if (GET_ST_FROM_TASK() != ERROR)
                        SWITCH_ST_FROM_TASK(ERROR);
                }
            }

            // 3. Envia al monitor el valor votado (mascara), el valor central
            //    (resolucion completa) y el diagnostico
            if (xRingbufferSendAcquire(*rbuf_mon, &ptr_tx, sizeof(monitor_msg_t), pdMS_TO_TICKS(100)) == pdTRUE)
            {
                monitor_msg_t msg_out;
                memset(&msg_out, 0, sizeof(msg_out));
                msg_out.source = SRC_SENSOR;
                msg_out.voted_lsb = R;
                msg_out.median_lsb = median3_u16(A, B, C);
                msg_out.faulty_id = faulty_sensor;
                msg_out.health = health;
                memcpy(ptr_tx, &msg_out, sizeof(monitor_msg_t));
                xRingbufferSendComplete(*rbuf_mon, ptr_tx);
            }
        }
    }

    ESP_LOGI(TAG, "Deteniendo la tarea Votador...");
    TASK_END();
}
