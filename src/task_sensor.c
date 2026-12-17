/******************************************************************************
* FILENAME : task_sensor.c
*
* DESCRIPTION :
*   Tarea SENSOR (productor). Un temporizador periodico libera un semaforo y, en cada
*   periodo, lee los tres termistores (o genera valores simulados) y envia las lecturas
*   crudas del ADC (LSB) al votador por un ring buffer. Si el temporizador deja de
*   funcionar, un watchdog por software reinicia el sistema (recuperacion de un fallo).
*
* Sistemas Tolerantes a Fallos - Universidad de Cordoba
******************************************************************************/
// libc 
#include <time.h>
#include <stdio.h>
#include <math.h>
#include <sys/time.h>
#include <string.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// espidf
#include <esp_system.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_adc/adc_oneshot.h>

// propias
#include "config.h"
#include "therm.h"
#include "sensor_model.h"

static const char *TAG = "STF_P2:task_sensor";

static SemaphoreHandle_t semSample = NULL;
static void tmrSampleCallback(void* arg)
{
    xSemaphoreGive(semSample);
}

SYSTEM_TASK(TASK_SENSOR)
{   
    TASK_BEGIN();
    ESP_LOGI(TAG, "Task Sensor running (%s)", SENSOR_SIMULATED ? "TMR SIMULADO" : "3 termistores reales");

    // Desempaqueta los argumentos de configuración
    task_sensor_args_t* ptr_args = (task_sensor_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_vot = ptr_args->rbuf_votador; 
    uint8_t frequency = ptr_args->freq;
    uint64_t period_us = 1000000 / frequency;

    // Inicializa el semáforo y el temporizador periódico
    semSample = xSemaphoreCreateBinary();
    const esp_timer_create_args_t tmrSampleArgs = {
        .callback = &tmrSampleCallback,
        .name = "Timer Configuration"
    };

    esp_timer_handle_t tmrSample;
    ESP_ERROR_CHECK(esp_timer_create(&tmrSampleArgs, &tmrSample));
    ESP_ERROR_CHECK(esp_timer_start_periodic(tmrSample, period_us));
    
    void *ptr;
#if !SENSOR_SIMULATED
    therm_t t1, t2, t3;

    // Configuración de los 3 termistores (pines en config.h)
    therm_config(&t1, THERM1_GPIO, THERM1_PWR);
    therm_config(&t2, THERM2_GPIO, THERM2_PWR);
    therm_config(&t3, THERM3_GPIO, THERM3_PWR);
#endif

    TASK_LOOP()
    {
        if(xSemaphoreTake(semSample, ((1000/frequency)*1.2)/portTICK_PERIOD_MS))
        {   
            // Lectura en binario crudo (uint16_t) de los 3 termistores
            votador_msg_t msg;
#if SENSOR_SIMULATED
            // Los tres sensores simulados ven la misma temperatura; en la demo de fallo
            // (SENSOR_SIM_FAULT) el sensor 3 se desvía 8 °C durante 25 s de cada 120 s.
            uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
            uint32_t phase = (now_ms / 1000u) % 120u;
            int16_t tc = sim_temp_centi(now_ms);
            msg.lsb1 = sim_lsb_from_centi(tc);
            msg.lsb2 = sim_lsb_from_centi(tc);
            msg.lsb3 = sim_lsb_from_centi((int16_t)(tc + ((SENSOR_SIM_FAULT && phase >= 60u && phase < 85u) ? 800 : 0)));
#else
            msg.lsb1 = therm_read_lsb(t1);
            msg.lsb2 = therm_read_lsb(t2);
            msg.lsb3 = therm_read_lsb(t3);
#endif

            ESP_LOGI(TAG, "LSB medidos -> T1: %u | T2: %u | T3: %u", msg.lsb1, msg.lsb2, msg.lsb3);

            // Envía la estructura con los 3 valores crudos al RingBuffer del Votador
            if (xRingbufferSendAcquire(*rbuf_vot, &ptr, sizeof(votador_msg_t), pdMS_TO_TICKS(100)) != pdTRUE)
            {
                ESP_LOGW(TAG, "Buffer Votador lleno. Espacio disponible: %d", xRingbufferGetCurFreeSize(*rbuf_vot));
            }
            else 
            {
                memcpy(ptr, &msg, sizeof(votador_msg_t));
                xRingbufferSendComplete(*rbuf_vot, ptr);
            }
        }
        else
        {
            ESP_LOGE(TAG, "Watchdog (soft) failed");
            esp_restart();
        }
    }
    
    ESP_LOGI(TAG, "Deteniendo la tarea Sensor...");
    ESP_ERROR_CHECK(esp_timer_stop(tmrSample));
    ESP_ERROR_CHECK(esp_timer_delete(tmrSample));
    TASK_END();
}