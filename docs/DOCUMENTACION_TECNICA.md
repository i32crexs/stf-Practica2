# Documentación técnica

[← Volver al README](../README.md) · [Tutorial de uso](TUTORIAL.md) · [Memoria completa (PDF)](Memoria%20Pr%C3%A1ctica%202%20-%20STF.pdf)

Este documento describe cómo está construido el sistema: módulos, modelo de datos, máquina de estados,
formato del log en flash y protocolo de comunicación. Para el razonamiento completo, las pruebas y los
resultados, consulta la memoria.

## Contenido

1. [Visión general](#1-visión-general)
2. [Módulos](#2-módulos)
3. [Tareas y flujo de datos](#3-tareas-y-flujo-de-datos)
4. [Máquina de estados](#4-máquina-de-estados)
5. [Modelo de datos](#5-modelo-de-datos)
6. [Log circular en flash](#6-log-circular-en-flash)
7. [Protocolo de comunicación](#7-protocolo-de-comunicación)
8. [APIs](#8-apis)
9. [Técnicas de tolerancia a fallos](#9-técnicas-de-tolerancia-a-fallos)
10. [Configuración](#10-configuración)
11. [Verificación](#11-verificación)

## 1. Visión general

Un ESP32 mide la temperatura con **tres termistores** (TMR, redundancia modular triple), detecta los
**cambios** y los registra como eventos. Los eventos se envían por Wi-Fi (TCP) a un receptor en el PC. Si el
enlace falla, los eventos **se guardan en la flash** del ESP32 y se entregan, en orden y sin duplicados, cuando
el enlace vuelve (*store and forward*: almacenar y reenviar).

![Arquitectura del sistema](fuente/img/diag_arquitectura.png)

## 2. Módulos

El **núcleo portable** no depende de ESP-IDF, por eso se prueba en el PC con `gcc` usando exactamente el mismo
código que el firmware. La **capa de hardware** y las tareas sí dependen de ESP-IDF y FreeRTOS.

| Módulo | Ficheros | Responsabilidad |
|---|---|---|
| CRC-32 | `src/crc32.c` | CRC de tramas y registros (mismo resultado que zlib y `java.util.zip.CRC32`) |
| Log en flash | `src/flashlog.c`, `include/flashlog.h` | Anillo de registros de 32 B con CRC, verificación de escritura, recuperación tras corte de luz y numeración que no se repite |
| Motor *store and forward* | `src/fwd.c`, `include/fwd.h` | Modos `ONLINE` / `OFFLINE` / `SYNC`, ventana deslizante, ACK/NAK, detección de enlace caído |
| Protocolo | `src/protocol.c`, `include/protocol.h` | Codificación y análisis de las tramas de texto con CRC-32 |
| Modelo de sensor | `src/sensor_model.c`, `include/sensor_model.h` | Detector de cambios, temperatura simulada, mediana de tres |
| HAL de flash (ESP32) | `src/flash_hal_esp.c` | Implementa `flash_hal_t` con `esp_partition` (log) y NVS (metadatos) |
| Enlace TCP | `src/link.c`, `include/link.h` | Socket no bloqueante: conectar, enviar, leer líneas |
| Wi-Fi | `src/wifi.c`, `include/wifi.h` | Punto de acceso `ESPEPE` o estación con router |
| Termistores | `src/therm.c`, `include/therm.h` | Lectura del ADC1 y conversión a temperatura (ecuación Beta) |
| Máquina de estados del sistema | `src/system.c`, `include/system.h` | Marco de tareas con estados y parada controlada (Dr. Fernando León, UCO) |
| Tareas | `src/task_*.c`, `src/main.c` | Sensor, votador, monitor, comunicaciones, Wi-Fi |
| Configuración | `include/config.h` | Estados, pines, parámetros de red, mensajes entre tareas |
| Receptor | `tools/Receiver.java`, `tools/web/index.html` | Servidor TCP, deduplicación, CSV, hora real y panel web con inyección de fallos |
| Pruebas | `host/` | Pruebas unitarias, simulador del dispositivo y escenarios de demostración |

La separación mediante una capa de abstracción (`flash_hal_t` para la flash, `fwd_io_t` para la red y el reloj)
es lo que permite sustituir el hardware por simuladores con fallos inyectados.

## 3. Tareas y flujo de datos

| Tarea | Núcleo | Función |
|---|---|---|
| `TASK_WIFI` | 0 | Levanta el punto de acceso (o la estación) y mantiene el indicador de enlace |
| `TASK_SENSOR` | 0 | Un temporizador a 1 Hz lee los tres termistores (o los simula) y envía los valores crudos del ADC |
| `TASK_VOTADOR` | 0 | Voto mayoritario con máscara y diagnóstico: OK / aviso / crítico |
| `TASK_MONITOR` | 1 | Detecta cambios (\|ΔT\| ≥ 0,50 °C) y de salud del TMR, escribe la consola y gobierna el LED |
| `TASK_COMMS` | 1 | Conexión TCP, motor *store and forward* y log en flash; cambia el estado del sistema |

Las tareas se comunican por *ring buffers* de FreeRTOS (los tipos de mensaje están en `config.h`):

```
TASK_SENSOR ─votador_msg_t─► TASK_VOTADOR ─monitor_msg_t─► TASK_MONITOR ─event_msg_t─► TASK_COMMS
                                                                ▲                           │
                                                                └──────status_msg_t─────────┘
```

## 4. Máquina de estados

El estado del sistema describe el **enlace con el receptor**. Está implementada con el marco de `system.h` y los
estados se cambian de forma segura desde las tareas con `SWITCH_ST_FROM_TASK()`.

![Máquina de estados](fuente/img/diag_estados.png)

| Estado | Qué ocurre | Modo del motor | LED azul (GPIO 2) |
|---|---|---|---|
| `INIT` | Arranque: se inicializa NVS y se lanzan las tareas | — | apagado |
| `OFFLINE` | Sin enlace. Los eventos se guardan en la flash y se reintenta conectar con espera exponencial (1 → 8 s) | `FWD_OFFLINE` | parpadeo lento (1 Hz) |
| `SYNC` | Enlace restablecido. Se vacía el log de la flash hacia el receptor, en orden. Los eventos nuevos siguen yendo a la flash para no desordenar | `FWD_SYNC` | parpadeo rápido (~5 Hz) |
| `ONLINE` | Enlace correcto y sin atrasos. Cada evento se envía directo y espera su ACK | `FWD_ONLINE` | fijo |
| `ERROR` | Fallo grave: se detienen las tareas de forma controlada y se reinicia a los 10 s | — | doble destello |

Transiciones:

| Transición | Condición |
|---|---|
| `INIT → OFFLINE` | El log en flash se abre correctamente |
| `OFFLINE → SYNC` | Wi-Fi y TCP conectados y handshake `HELLO` / `READY` completado, con registros pendientes en la flash. Si no hay pendientes se pasa directamente a `ONLINE` |
| `SYNC → ONLINE` | Flash vaciada y todo confirmado |
| `ONLINE / SYNC → OFFLINE` | Enlace perdido: error de envío o recepción, ACK sin llegar en 3 s, silencio de 9 s o Wi-Fi caído. Lo enviado y no confirmado vuelve a la flash |
| `cualquiera → ERROR` | 3 fallos de escritura seguidos en la flash, o discrepancia crítica entre los tres sensores |
| `ERROR → INIT` | `esp_restart()` a los 10 s |

## 5. Modelo de datos

### 5.1 Registro de log (`log_record_t`, 32 bytes)

| Campo | Tipo | Bytes | Contenido |
|---|---|---|---|
| `seq` | `uint32` | 4 | Número de secuencia global, estrictamente creciente (≥ 1) |
| `boot` | `uint32` | 4 | Contador de arranques en el momento del evento |
| `ts_ms` | `uint32` | 4 | Milisegundos desde el arranque (reloj monótono) |
| `type` | `uint8` | 1 | Tipo de evento (tabla siguiente) |
| `src` | `uint8` | 1 | Identificador del sensor u origen |
| `value` | `int16` | 2 | Dato principal |
| `aux` | `int32` | 4 | Dato auxiliar |
| `rsv` | `uint8[8]` | 8 | Reservado (a cero) |
| `crc` | `uint32` | 4 | CRC-32 de los 28 bytes anteriores |

### 5.2 Tipos de evento

| `type` | Nombre | `value` | `aux` |
|---|---|---|---|
| 1 | `EVT_BOOT` | — | Motivo del reinicio |
| 2 | `EVT_TEMP` | Temperatura en centésimas de °C | — |
| 3 | `EVT_STATE` | Estado nuevo | Estado anterior |
| 4 | `EVT_OVERFLOW` | — | Registros perdidos por flash llena |
| 5 | `EVT_FAULT` | Sensor discrepante (0 = ninguno) | Salud del TMR (0 ok, 1 aviso, 2 crítico) |

### 5.3 Metadatos persistentes (`fl_meta_t`, en NVS)

| Campo | Significado |
|---|---|
| `reserved` | Límite superior de números de secuencia ya reservados (bloques de 64) |
| `acked` | Último número confirmado por el receptor |
| `boot` | Contador de arranques |

### 5.4 Mensajes entre tareas

Definidos en `include/config.h`: `votador_msg_t` (tres lecturas crudas del ADC), `monitor_msg_t` (valor votado,
sensor discrepante y salud), `event_msg_t` (evento a registrar) y `status_msg_t` (modo del enlace, pendientes,
estadísticas).

### 5.5 Fichero del receptor (`tools/logs/<dispositivo>.csv`)

`seq, boot, ts_ms, type, src, value, aux, wall, recv_wall, delay_s, recovered`

`wall` es la hora real estimada del evento, `recv_wall` la hora de llegada, `delay_s` la diferencia y
`recovered` vale 1 si el evento salió de la flash del ESP32.

## 6. Log circular en flash

![Almacenamiento en flash](fuente/img/diag_flash.png)

- **Partición propia** `logstore` de 256 KiB (64 sectores de 4 KiB, 128 registros por sector), definida en
  `partitions.csv`. Se reserva un sector de trabajo: **8064 registros útiles** (unas 2,2 horas a un evento por
  segundo).
- **Escritura secuencial.** Al entrar en un sector se comprueba si está en blanco y, si no, se borra.
- **Verificación.** Tras cada escritura se lee el hueco y se compara; si falla, el hueco se descarta y se
  reintenta en el siguiente.
- **Corte de luz.** Un registro a medias tiene el CRC incorrecto: al arrancar se detecta y se ignora, y se
  conservan los anteriores.
- **Anillo lleno.** Se sobrescribe lo más antiguo (*drop-oldest*), se cuentan los registros perdidos y se anotan
  con un evento `OVERFLOW`.
- **Numeración que no se repite.** Los números se reservan por bloques en NVS (una escritura cada 64 eventos).
  Tras un reinicio se continúa desde el máximo entre lo reservado, lo visto en la flash y el último ACK. Un
  salto de numeración tras un reinicio es normal y el receptor lo distingue por el campo `boot`.
- **Punto de control.** El último ACK se guarda en NVS cada 64 confirmaciones y al terminar la sincronización;
  tras un reinicio solo se reenvía lo pendiente.

## 7. Protocolo de comunicación

Tramas de texto, una por línea, con CRC-32 en hexadecimal calculado sobre todo lo anterior al `*`:

```
<TIPO>,<campo1>,<campo2>,...*<CRC32 en 8 dígitos hex>\n
```

| Sentido | Trama | Significado |
|---|---|---|
| ESP32 → PC | `HELLO,<id>,<boot>,<uptime_ms>,<next_seq>,<pendientes>` | Saludo al conectar |
| ESP32 → PC | `LOG,<seq>,<boot>,<ts_ms>,<tipo>,<src>,<valor>,<aux>` | Un evento |
| ESP32 → PC | `PING,<uptime_ms>` | Mantener vivo el enlace si no hay tráfico |
| PC → ESP32 | `READY,<última_seq_almacenada>` | Respuesta a `HELLO` |
| PC → ESP32 | `ACK,<seq>` | Confirmación acumulativa |
| PC → ESP32 | `NAK,<seq>` | CRC erróneo: reenviar la ventana |
| PC → ESP32 | `PONG,<uptime_ms>` | Respuesta a `PING` |

![Secuencia del protocolo](fuente/img/diag_secuencia.png)

Parámetros del motor (`include/fwd.h`):

| Parámetro | Valor | Uso |
|---|---|---|
| `FWD_WINDOW` | 8 | Registros en vuelo sin confirmar |
| `FWD_ACK_TIMEOUT_MS` | 3000 | Sin ACK en este tiempo, el enlace se da por caído |
| `FWD_PING_MS` | 5000 | `PING` si no se ha transmitido nada |
| `FWD_DEAD_MS` | 9000 | Sin recibir nada, el enlace se da por caído |
| `FWD_COMMIT_EVERY` | 64 | Se guarda el ACK en NVS cada N confirmaciones |

**Semántica de entrega.** El ESP32 garantiza entrega *al menos una vez* (reenvía hasta recibir el ACK) y el
receptor **deduplica por número de secuencia** y responde siempre ACK. El efecto neto es *exactamente una vez*.

**Hora real de los eventos.** El ESP32 no tiene reloj de pared. El receptor calcula el desfase de cada arranque
con el `HELLO` y estima `hora = (hora_de_llegada_del_HELLO − uptime) + ts_ms`, de modo que un evento recuperado
de la flash aparece con su hora original, no con la de llegada.

## 8. APIs

### 8.1 APIs de los módulos en C

Las funciones públicas están declaradas y documentadas en los ficheros de `include/`.

**Log en flash** (`flashlog.h`)

| Función | Qué hace |
|---|---|
| `flashlog_init(fl, hal)` | Abre el log: escanea el anillo, descarta registros corruptos y recupera cabeza, cursor, secuencia y pendientes |
| `flashlog_alloc_seq(fl)` | Entrega el siguiente número de secuencia (reservado por bloques en NVS) |
| `flashlog_append(fl, rec)` | Añade un registro calculando su CRC y verificando la escritura |
| `flashlog_peek_after(fl, seq, out)` | Devuelve, sin consumirlo, el primer registro pendiente con secuencia mayor que `seq` |
| `flashlog_ack(fl, seq)` | Confirma todos los registros hasta `seq` (ACK acumulativo) |
| `flashlog_commit(fl)` | Guarda en NVS el último ACK y la reserva de secuencias |
| `flashlog_bump_seq(fl, min)` | Adelanta la numeración si el receptor va por delante |
| `flashlog_take_dropped(fl)` | Devuelve y pone a cero los registros perdidos por sobrescritura |

La capa de hardware se inyecta con `flash_hal_t` (`read`, `write`, `erase`, `meta_load`, `meta_store`): en el
ESP32 la implementa `flash_hal_esp_open()` y en el PC `hal_file_make()`.

**Motor *store and forward*** (`fwd.h`)

| Función | Qué hace |
|---|---|
| `fwd_init(f, log, io)` | Prepara el motor con el log y las funciones de entrada y salida (`fwd_io_t`: enviar, recibir línea, reloj, dormir, aviso de cambio de modo) |
| `fwd_push(f, tipo, src, valor, aux)` | Genera un evento con la marca de tiempo actual y lo encamina según el modo |
| `fwd_push_ts(f, ts, ...)` | Igual, con marca de tiempo propia |
| `fwd_link_up(f, ultima_seq_receptor)` | El enlace y el handshake están listos: pasa a `SYNC` u `ONLINE` |
| `fwd_link_down(f)` | El enlace ha caído: vuelca la ventana a la flash y pasa a `OFFLINE` |
| `fwd_poll(f)` | Debe llamarse cada 20–50 ms: procesa ACK, NAK y PONG, vigila los tiempos y vacía la flash en `SYNC` |

**Protocolo** (`protocol.h`): `proto_encode_log()`, `proto_encode_hello()`, `proto_encode_u32()` (ACK, NAK,
PING, PONG, READY) y `proto_parse()`, que valida el CRC y devuelve 0, −1 (formato) o −2 (CRC).

**Otros:** `crc32_calc()`; `chg_update()`, `sim_temp_centi()`, `sim_lsb_from_centi()` y `median3_u16()`
(`sensor_model.h`); `link_*` para el socket TCP no bloqueante (`link.h`); `wifi_up()`, `wifi_stations()` y
`wifi_rssi()` (`wifi.h`); `therm_config()`, `therm_read_t()`, `therm_read_lsb()` (`therm.h`).

### 8.2 API HTTP del receptor

El receptor (`tools/Receiver.java`) sirve el panel y una pequeña API en el puerto 8080:

| Ruta | Respuesta |
|---|---|
| `GET /` | Página del panel (`tools/web/index.html`) |
| `GET /api/state` | Estado completo en JSON: dispositivos, últimos 600 eventos, huecos de numeración, contadores y eventos de enlace |
| `GET /api/cut?s=N` | Corta el enlace durante `N` segundos (por defecto 20): cierra la conexión y rechaza reconexiones |
| `GET /api/mute?s=N` | El receptor deja de contestar `N` segundos (por defecto 15), enlace semiabierto |
| `GET /api/heal` | Retira los fallos inyectados |

Ejemplo: `curl "http://localhost:8080/api/cut?s=25"`.

## 9. Técnicas de tolerancia a fallos

| Fallo | Técnica | Dónde |
|---|---|---|
| Un sensor da un valor erróneo | Redundancia modular triple, voto mayoritario y diagnóstico | `task_votador.c`, `sensor_model.c` |
| Caída del Wi-Fi o del receptor | Almacenar y reenviar: el log se guarda en flash y se vuelca al volver | `fwd.c`, `flashlog.c` |
| Enlace semiabierto (conectado pero sin respuesta) | Temporizadores de ACK y silencio, `PING` / `PONG` | `fwd.c` |
| Trama dañada en el camino | CRC-32 por trama, `NAK` y reenvío | `protocol.c`, `fwd.c` |
| Reinicio del ESP32 con datos pendientes | Log persistente, ACK de punto de control y reserva de secuencias | `flashlog.c` |
| Corte de alimentación durante una escritura | CRC por registro: el registro a medias se detecta y se ignora | `flashlog.c` |
| Escritura que falla en la flash | Lectura de verificación, descarte del hueco y reintento | `flashlog.c` |
| Reenvíos y duplicados | Numeración global y deduplicación en el receptor | `Receiver.java` |
| Reconexiones que saturan la red | Espera exponencial (1 → 8 s) | `task_comms.c` |
| Fallo grave del sistema | Parada controlada de las tareas y reinicio | `main.c`, `system.c` |
| Tarea sensora bloqueada | Temporizador de vigilancia por software que reinicia | `task_sensor.c` |

## 10. Configuración

Todo lo configurable está en `include/config.h` y en `platformio.ini`.

| Entorno de PlatformIO | Sensores | Wi-Fi |
|---|---|---|
| `esp32dev` | 3 termistores reales | Punto de acceso `ESPEPE` |
| `esp32dev_sim` | Simulados | Punto de acceso `ESPEPE` |
| `esp32dev_sim_fault` | Simulados; el sensor 3 se desvía a ratos (aviso del TMR) | Punto de acceso `ESPEPE` |
| `esp32dev_sta_sim` | Simulados | Estación: copiar `include/secrets.example.h` a `include/secrets.h` |

Pines de los termistores (todos de lectura en el ADC1, porque el ADC2 lo usa el Wi-Fi): sensor 1 `GPIO35`
con alimentación `GPIO15`, sensor 2 `GPIO34` con `GPIO14` y sensor 3 `GPIO32` con `GPIO19`.

## 11. Verificación

| Nivel | Qué se comprueba | Cómo |
|---|---|---|
| Unitario | 56 comprobaciones del núcleo: CRC, protocolo, log (incluido corte de luz y bit alterado), motor y modelo de sensor | `host/test_core.c` (ver [README](../README.md#pruebas)) |
| Compilación | Todos los ficheros del firmware con la toolchain `xtensa-esp-elf-gcc` 14.2 (ESP-IDF 5.5) | `host/check_firmware.sh` |
| Integración en el PC | Escenario A (corte de enlace y silencio) y B (corte de alimentación con datos en la flash) con el receptor Java y el simulador | `host/run_demo.sh`; resultados en `docs/evidence/` |
| Placa real | ESP32 con los tres termistores y el receptor en el PC, con varios cortes del enlace y un reinicio | Apartado 9.5 de la memoria |
