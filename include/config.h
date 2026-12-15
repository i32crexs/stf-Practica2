/******************************************************************************
* FILENAME : config.h
*
* DESCRIPTION : Configuracion global de la Practica 2 (STF): sistema TMR de
*               temperatura (3 termistores + votador, de la practica 1) que
*               registra sus CAMBIOS y los envia por Wi-Fi a un dispositivo con
*               respaldo en flash (store & forward) si se corta la comunicacion.
*
* Base: system.h del Dr. Fernando Leon (Universidad de Cordoba).
******************************************************************************/

#ifndef __CONFIG_H__
#define __CONFIG_H__

// libc
#include <stdint.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>

// esp
#include <hal/adc_types.h>

// propias
#include "system.h"
#include "therm.h"
#include "fwd.h"

// Macro para obtener el estado actual de la maquina desde una tarea
#ifndef GET_ST_FROM_TASK
#define GET_ST_FROM_TASK() __task->system->sys_state
#endif

// Abstracciones para facilitar la legibilidad
#define CORE0 0
#define CORE1 1

// =========================================================================
// MAQUINA DE ESTADOS DEL SISTEMA (system.h)
//   INIT -> OFFLINE <-> SYNC -> ONLINE      ERROR -> reinicio
// Describe el ENLACE con el receptor. La salud de los sensores (TMR) la
// diagnostica TASK_VOTADOR y se registra como evento (EVT_FAULT); solo la
// discrepancia entre los tres sensores (CRITICAL) lleva al estado ERROR.
// =========================================================================
#define SYS_NAME "STF P2 System"
enum{
    INIT,       // arranque: NVS, tareas
    OFFLINE,    // sin enlace: los eventos van a la flash
    SYNC,       // enlace recuperado: se vuelca el log guardado en la flash
    ONLINE,     // enlace OK y sin atrasos: los eventos se envian directos
    ERROR,      // fallo grave (flash inutilizable o sensores en discrepancia)
    // Modos heredados de la practica 1 (los usa task_comprobador.c); no se registran
    SENSOR_LOOP,
    NORMAL_MODE,
    DEGRADED_MODE,
    WARNING_MODE,
    CRITICAL_ERROR
};

// Salud del TMR (compartida entre votador y monitor; no es un estado del sistema)
enum { TMR_OK = 0, TMR_WARNING = 1, TMR_CRITICAL = 2 };

// Configuracion por defecto del ADC
#define THERMISTOR_ADC_UNIT    ADC_UNIT_1
#define THERMISTOR_ADC_CHANNEL ADC_CHANNEL_6

// Pines de los 3 termistores (GPIO de lectura, GPIO de alimentacion), como en la practica 1
#define THERM1_GPIO 35
#define THERM1_PWR  15
#define THERM2_GPIO 26
#define THERM2_PWR  14
#define THERM3_GPIO 25
#define THERM3_PWR  19

// Configuracion del buffer ciclico
#define BUFFER_SIZE  2048
#define BUFFER_TYPE  RINGBUF_TYPE_NOSPLIT

// =========================================================================
// SENSORES: 1 = temperatura simulada (sin termistores); 0 = termistores reales
// =========================================================================
#ifndef SENSOR_SIMULATED
#define SENSOR_SIMULATED 0
#endif
#ifndef SENSOR_SIM_FAULT
#define SENSOR_SIM_FAULT 0      // 1 = en la simulacion el sensor 3 se desvia a ratos (demo del WARNING)
#endif
#define SENSOR_PERIOD_HZ      1         // frecuencia de muestreo (1 Hz)
#define SENSOR_DELTA_CENTI    50        // solo se registra si la T votada cambia >= 0,50 C
#define SENSOR_ID             1

// =========================================================================
// RED. Credenciales y direcciones en include/secrets.h (no se sube a git)
// Dos modos de Wi-Fi:
//   AP  (por defecto): el ESP32 crea la red WIFI_AP_SSID y el PC se une a ella.
//       El receptor suele quedar en 192.168.4.2.
//   STA (-DWIFI_USE_STA=1): el ESP32 se une a un router; SERVER_IP es la IP del PC.
// =========================================================================
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_USE_STA
#define WIFI_USE_STA 0
#endif
// Nombre, clave y canal propios de esta practica, para no coincidir con las redes
// de otros ESP32 que haya en el mismo aula (clave WPA2: minimo 8 caracteres).
#ifndef WIFI_AP_SSID
#define WIFI_AP_SSID "STF-P2-LogFlash"
#endif
#ifndef WIFI_AP_PASS
#define WIFI_AP_PASS "LogFlash-STF2026"
#endif
#ifndef WIFI_AP_CHANNEL
#define WIFI_AP_CHANNEL 6
#endif
#ifndef WIFI_SSID
#define WIFI_SSID   "CAMBIAR_SSID"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS   "CAMBIAR_CLAVE"
#endif
#ifndef SERVER_IP
#if WIFI_USE_STA
#define SERVER_IP   "192.168.1.100"
#else
#define SERVER_IP   "192.168.4.2"
#endif
#endif
#ifndef SERVER_PORT
#define SERVER_PORT 5000
#endif
#define DEVICE_ID   "esp32-stf"

#define LINK_CONNECT_TIMEOUT_MS   3000
#define LINK_HANDSHAKE_TIMEOUT_MS 2000
#define LINK_BACKOFF_MIN_MS       1000
#define LINK_BACKOFF_MAX_MS       8000

// LED de estado (el azul de la placa): ONLINE fijo, SYNC rapido, OFFLINE lento, ERROR doble
#define LED_GPIO              2

// Flash: particion del log (ver partitions.csv)
#define LOG_PARTITION_NAME    "logstore"
#define LOG_PARTITION_SUBTYPE 0x40

// =========================================================================
// MENSAJES ENTRE TAREAS
// =========================================================================

// Fuente del mensaje (usado por task_comprobador.c de la parte 2 de la practica 1)
typedef enum {
    SRC_SENSOR,
    SRC_COMPROBADOR
} msg_source_t;

// Sensor -> Votador: valores en binario crudo del ADC
typedef struct {
    uint16_t lsb1;
    uint16_t lsb2;
    uint16_t lsb3;
} votador_msg_t;

// Votador -> Monitor
typedef struct {
    msg_source_t source;  // compatibilidad parte 2
    float value;          // compatibilidad parte 2
    uint16_t voted_lsb;   // resultado binario votado con mascara (diagnostico)
    uint16_t median_lsb;  // valor central de los 3 sensores (resolucion completa)
    uint8_t faulty_id;    // 0: ninguno, 1..3: sensor discrepante
    uint8_t health;       // TMR_OK / TMR_WARNING / TMR_CRITICAL
} monitor_msg_t;

// Compatibilidad con task_comprobador.c
typedef struct {
    float t1;
    float t2;
} comprobador_msg_t;

// Monitor -> Comms: evento a registrar (el comms le asigna numero de secuencia)
typedef struct {
    uint32_t ts_ms;
    uint8_t  type;      // EVT_*
    uint8_t  src;
    int16_t  value;
    int32_t  aux;
} event_msg_t;

// Comms -> Monitor: instantanea de estado del enlace y la flash
typedef struct {
    uint8_t     mode;       // fwd_mode_t
    uint32_t    pending;    // registros en flash sin confirmar
    uint32_t    capacity;   // registros que caben en la flash
    int8_t      rssi;       // AP: 0
    uint8_t     stations;   // AP: estaciones asociadas
    fwd_stats_t st;
} status_msg_t;

// =========================================================================
// TAREAS
// =========================================================================

// 1. SENSOR (3 termistores, practica 1)
SYSTEM_TASK(TASK_SENSOR);
typedef struct
{
    RingbufHandle_t* rbuf;             // generico
    RingbufHandle_t* rbuf_votador;     // buffer hacia el votador
    RingbufHandle_t* rbuf_monitor;     // (practica 1, parte 2)
    RingbufHandle_t* rbuf_comprobador; // (practica 1, parte 2)
    uint8_t freq;                      // frecuencia de muestreo
    uint8_t N;                         // (practica 1, parte 2)
} task_sensor_args_t;
#define TASK_SENSOR_TIMEOUT_MS 2000
#define TASK_SENSOR_STACK_SIZE 4096

// 2. VOTADOR (TMR con diagnostico)
SYSTEM_TASK(TASK_VOTADOR);
typedef struct
{
    RingbufHandle_t* rbuf_votador;     // entrada (desde sensor)
    RingbufHandle_t* rbuf_monitor;     // salida (hacia monitor)
    uint16_t mask;                     // mascara binaria
    uint8_t N;                         // periodos entre diagnosticos
} task_votador_args_t;
#define TASK_VOTADOR_TIMEOUT_MS 2000
#define TASK_VOTADOR_STACK_SIZE 4096

// 3. COMPROBADOR (practica 1, parte 2; no se usa en la practica 2)
SYSTEM_TASK(TASK_COMPROBADOR);
typedef struct
{
    RingbufHandle_t* rbuf_comprobador;
    RingbufHandle_t* rbuf_monitor;
} task_comprobador_args_t;
#define TASK_COMPROBADOR_TIMEOUT_MS 2000
#define TASK_COMPROBADOR_STACK_SIZE 4096

// 4. MONITOR: consola, LED y detector de cambios que alimenta el log
SYSTEM_TASK(TASK_MONITOR);
typedef struct
{
    RingbufHandle_t* rbuf;             // generico
    RingbufHandle_t* rbuf_monitor;     // entrada (desde el votador)
    RingbufHandle_t* rbuf_status;      // entrada (desde comms)
    RingbufHandle_t* rbuf_events;      // salida hacia comms: eventos a registrar
} task_monitor_args_t;
#define TASK_MONITOR_TIMEOUT_MS 2000
#define TASK_MONITOR_STACK_SIZE 4096

// 5. WIFI: levanta el AP o la estacion y mantiene el indicador de enlace
SYSTEM_TASK(TASK_WIFI);
#define TASK_WIFI_TIMEOUT_MS 2000
#define TASK_WIFI_STACK_SIZE 4096

// 6. COMMS: TCP + motor store & forward + log en flash
SYSTEM_TASK(TASK_COMMS);
typedef struct
{
    RingbufHandle_t* rb_events;        // entrada: eventos del monitor
    RingbufHandle_t* rb_status;        // salida: estado hacia el monitor
    system_t*        sys;              // para cambiar el estado del sistema
} task_comms_args_t;
#define TASK_COMMS_TIMEOUT_MS 2000
#define TASK_COMMS_STACK_SIZE 6144

#endif
