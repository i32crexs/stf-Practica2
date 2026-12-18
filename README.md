# STF · Práctica 2 — Registro de cambios por Wi-Fi con respaldo en flash

Sistemas Tolerantes a Fallos · Grado en Ingeniería Informática · Universidad de Córdoba

**Autores:** Francisco Jesús Gálvez Ruz ([Fran1102](https://github.com/Fran1102)) ·
Sergio Cruz Exposito ([i32crexs](https://github.com/i32crexs)) ·
Manuel Paniagua Toro ([MaDuck27](https://github.com/MaDuck27))

> **Memoria de la práctica:** [PDF](docs/Memoria%20Pr%C3%A1ctica%202%20-%20STF.pdf) ·
> [Word](docs/Memoria%20Pr%C3%A1ctica%202%20-%20STF.docx)

Sistema embebido sobre **ESP32** (ESP-IDF + PlatformIO) que registra los cambios de un TMR de temperatura
(tres termistores y votador) y los envía por Wi-Fi (TCP) a un dispositivo. Si la comunicación se corta, el
ESP32 **guarda el log en su memoria flash** y, al restablecerse el enlace, **vuelca todo lo acumulado** al
receptor, en orden y sin duplicados, sin interrumpir el muestreo.

<p align="center">
  <img src="docs/fuente/img/montaje_superior.jpg" alt="Montaje real con el ESP32 y los tres termistores" width="46%">
  <img src="docs/fuente/img/real_6_final.png" alt="Panel del receptor tras la prueba en la placa real" width="50%">
</p>

## Contenido

1. [Introducción y motivación](#introducción-y-motivación)
2. [Documentación](#documentación)
3. [Características](#características)
4. [Arquitectura](#arquitectura)
5. [Montaje del circuito](#montaje-del-circuito)
6. [Uso](#uso)
7. [Pruebas](#pruebas)
8. [Resultados en la placa real](#resultados-en-la-placa-real)
9. [Problemas frecuentes](#problemas-frecuentes)
10. [Estructura del repositorio](#estructura-del-repositorio)
11. [Protocolo](#protocolo)
12. [Créditos](#créditos)

## Introducción y motivación

Un dispositivo embebido que mide una magnitud y la envía por red tiene dos puntos débiles: **los sensores**
pueden dar valores erróneos y **la comunicación** puede cortarse (el router se apaga, el receptor se reinicia,
se pierde la cobertura). Si el sistema sigue enviando «a ciegas» o descarta lo que no puede enviar, **se pierde
información justo cuando más importa**, y nadie se entera de que faltan datos.

Esta práctica construye un sistema que **tolera esos fallos en lugar de evitarlos**: el servicio continúa y, al
recuperarse el enlace, el receptor acaba teniendo exactamente la misma información que si no hubiera pasado
nada. Es una aplicación directa de las técnicas de la asignatura:

| Fallo que se tolera | Técnica de tolerancia a fallos | Resultado |
|---|---|---|
| Un termistor mide mal | **Redundancia modular triple (TMR)**: tres sensores, voto mayoritario y diagnóstico | El valor es correcto y el sensor defectuoso queda identificado y registrado |
| El enlace Wi-Fi o el receptor caen | **Redundancia temporal y recuperación**: *store and forward*, con el log guardado en la flash | El ESP32 sigue midiendo; al volver el enlace entrega todo lo acumulado, en orden |
| El enlace queda «medio abierto» o una trama se daña | **Detección de errores**: temporizadores de ACK y de silencio, `PING`/`PONG`, CRC-32 por trama | El fallo se detecta en segundos; las tramas dañadas se reenvían |
| Se reinicia el ESP32 o se corta la alimentación | **Recuperación con puntos de control**: log persistente con CRC por registro y último ACK en NVS | Solo se reenvía lo pendiente; un registro a medias se descarta sin afectar a los demás |
| Reenvíos y reconexiones | **Idempotencia**: numeración global que nunca se repite y deduplicación en el receptor | Entrega «al menos una vez» con efecto de «exactamente una» |
| Fallo grave del sistema | **Degradación controlada**: parada ordenada de las tareas y reinicio | El sistema vuelve a un estado conocido por sí solo |

**¿Qué se ha construido?**

- **Firmware del ESP32** (C, ESP-IDF y FreeRTOS): cinco tareas, una máquina de estados del enlace
  (`INIT → OFFLINE ⇄ SYNC → ONLINE`), un log circular en flash y un motor de reenvío.
- **Receptor en Java** con panel web que muestra el estado del enlace, la temperatura por hora real, los datos
  recuperados de la flash y botones para **inyectar fallos** (cortar el enlace, silenciar al receptor).
- **Banco de pruebas en el PC**: el mismo núcleo del firmware se compila con `gcc` y se prueba con una flash
  simulada y fallos inyectados (corte de luz a mitad de escritura, bits alterados, ACK perdidos).

El trabajo parte de la práctica 1 (TMR de temperatura con tres termistores) y le añade el registro de cambios
y su entrega tolerante a fallos.

## Documentación

| Documento | Contenido |
|---|---|
| [Memoria de la práctica](docs/Memoria%20Pr%C3%A1ctica%202%20-%20STF.pdf) | Diseño, justificación, pruebas y resultados completos (también en [Word](docs/Memoria%20Pr%C3%A1ctica%202%20-%20STF.docx)) |
| [Documentación técnica](docs/DOCUMENTACION_TECNICA.md) | Módulos, tareas, **máquina de estados**, **modelo de datos**, formato del log en flash, protocolo, **APIs** y técnicas de tolerancia a fallos, con diagramas |
| [Tutorial de uso](docs/TUTORIAL.md) | Manual paso a paso con capturas: montaje, puesta en marcha con placa real o con simulador y demostración de un fallo |
| [Evidencias](docs/evidence) | Logs y capturas de los escenarios simulados (A: corte de enlace; B: corte de alimentación) |

Los diagramas (arquitectura, estados, flash y secuencia del protocolo) están en [`docs/fuente/img`](docs/fuente/img)
y sus fuentes en SVG en [`docs/fuente/diagrams`](docs/fuente/diagrams).

## Características

- **Máquina de estados** (`system.h`) del enlace: `INIT → OFFLINE ⇄ SYNC → ONLINE`, y `ERROR` con reinicio controlado.
- **Log circular en flash** con CRC por registro, verificación de escritura, recuperación tras corte de
  alimentación y numeración que nunca se repite (reserva por bloques en NVS).
- **Protocolo TCP** de tramas de texto con CRC-32, ventana deslizante de 8 registros, ACK/NAK, `PING/PONG`
  y deduplicación por número de secuencia en el receptor (entrega al menos una vez, efecto de exactamente una).
- **Detección de fallos del enlace**: errores de socket, ACK sin llegar en 3 s, silencio de 9 s, Wi-Fi caído.
  Reconexión con espera exponencial (1 → 8 s).
- **TMR de la práctica 1**: voto con máscara y diagnóstico; el sensor discrepante se registra como evento
  (`FALLO`) y la discrepancia entre los tres sensores lleva a `ERROR`.
- **Receptor** en Java con panel web (estado del enlace, gráfica, tabla de eventos) e **inyección de fallos**.

## Arquitectura

```
TASK_SENSOR ─rbuf_votador─► TASK_VOTADOR ─rbuf_monitor─► TASK_MONITOR ─rbuf_events─► TASK_COMMS ──Wi-Fi/TCP──► Receiver.java
(3 termistores)            (voto + diagnóstico)         (detecta cambios)           fwd.c  store & forward      dedup + CSV + panel
                                                          ▲                         flashlog.c ─► flash "logstore" + NVS
                                                          └─────rbuf_status─────────┘
TASK_WIFI: punto de acceso "ESPEPE" o estación con router
```

## Montaje del circuito

Tres termistores NTC de 10 kΩ, cada uno con una resistencia fija de 10 kΩ. Para cada sensor:

```
GPIO de alimentación ──► NTC 10 kΩ ──┬──► GPIO de lectura (ADC1)
                                     │
                                  10 kΩ
                                     │
                                    GND
```

| Sensor | Alimentación | Lectura (ADC1) |
|---|---|---|
| 1 | `GPIO15` | `GPIO35` |
| 2 | `GPIO14` | `GPIO34` |
| 3 | `GPIO19` | `GPIO32` |

Los tres pines de lectura están en el **ADC1**: el ADC2 (por ejemplo `GPIO25` y `GPIO26`) lo comparte el
controlador Wi-Fi y sus lecturas fallan con la red activa. Los pines se cambian en `include/config.h`.
El LED de estado es el azul de la placa (`GPIO2`).

## Uso

**Requisitos:** PlatformIO con `platform = espressif32@6.10.0` y `framework = espidf`, una placa `esp32dev`
con 4 MB de flash y un PC con JDK 11 o superior para el receptor.

1. Receptor: `java tools/Receiver.java` desde la raíz del repositorio (muestra la IP del equipo; panel en
   <http://localhost:8080>).
2. Elegir entorno y cargar: `pio run -e <entorno> -t upload` y `pio device monitor`.

   | Entorno | Sensores | Wi-Fi |
   |---|---|---|
   | `esp32dev` | 3 termistores reales | punto de acceso `ESPEPE` |
   | `esp32dev_sim` | simulados | punto de acceso `ESPEPE` |
   | `esp32dev_sim_fault` | simulados; el sensor 3 se desvía a ratos (aviso del TMR) | punto de acceso `ESPEPE` |
   | `esp32dev_sta_sim` | simulados | estación: copiar `include/secrets.example.h` a `secrets.h` |

   En modo punto de acceso el PC se une a la red `ESPEPE` y el receptor suele quedar en `192.168.4.2`.
3. Demostración: en el panel, *Cortar enlace* (o apagar el router / sacar al PC del punto de acceso). El
   monitor pasa a `OFFLINE` y muestra `GUARDADO EN FLASH`; al volver el enlace se ve
   `OFFLINE → SYNC → ONLINE` y el receptor muestra los datos *recuperados de la flash* con su hora original.

## Pruebas

```powershell
# Pruebas unitarias del núcleo (56 comprobaciones)
gcc -std=gnu11 -Wall -Wextra -O1 -Iinclude -Ihost -o host/test_core.exe host/test_core.c host/hal_file.c src/crc32.c src/flashlog.c src/protocol.c src/fwd.c src/sensor_model.c -lm
host/test_core.exe

# Escenarios con el simulador del dispositivo (genera docs/evidence/)
bash host/run_demo.sh

# Compilación de todo el firmware con la toolchain xtensa (ESP-IDF 5.5)
bash host/check_firmware.sh
```

## Resultados en la placa real

La lógica y el protocolo se verificaron primero en el PC (56 pruebas y escenarios con TCP real) y todo el
firmware compila con ESP-IDF 5.5. Después se ejecutó en el ESP32 con los tres termistores: el dispositivo se
conecta al receptor, pasa por `OFFLINE → SYNC → ONLINE` ante cada corte del enlace y entrega lo guardado en
su flash en orden, sin duplicados ni huecos por pérdida (71 eventos recibidos, 23 recuperados de la flash,
0 errores de CRC). Las capturas y el análisis están en el apartado 9.5 de la memoria.

## Problemas frecuentes

| Síntoma | Causa probable y solución |
|---|---|
| El ESP32 se une al Wi-Fi pero se queda en `OFFLINE` | El cortafuegos del PC receptor bloquea el puerto TCP 5000 (y el 8080 del panel): crear una regla de entrada que lo permita |
| El PC no obtiene IP en la red `ESPEPE` | Se asigna por DHCP; si no, configurarla a mano: `192.168.4.2`, máscara `255.255.255.0`, puerta de enlace `192.168.4.1` |
| `localhost:8080` no carga | Ejecutar `java tools/Receiver.java` desde la raíz del repositorio (JDK 11 o superior) |
| La placa se reinicia al leer los sensores | Usar pines del ADC1 para los termistores (ver [Montaje](#montaje-del-circuito)) |

## Estructura del repositorio

| Ruta | Contenido |
|---|---|
| `src/`, `include/` | Firmware ESP-IDF (C). `config.h` agrupa estados, pines, Wi-Fi y mensajes |
| `src/flashlog.c`, `fwd.c`, `protocol.c`, `crc32.c`, `sensor_model.c` | Núcleo portable, probado en el PC |
| `src/flash_hal_esp.c`, `link.c`, `wifi.c`, `task_*.c`, `main.c` | Capa de hardware y tareas de FreeRTOS |
| `partitions.csv`, `sdkconfig.esp32dev` | Tabla de particiones con `logstore` (256 KiB) y flash de 4 MB |
| `tools/Receiver.java`, `tools/web/` | Receptor TCP y panel web |
| `host/` | Pruebas unitarias, simulador del dispositivo y escenarios de demostración |
| `docs/` | Memoria de la práctica (`.pdf` y `.docx`), [documentación técnica](docs/DOCUMENTACION_TECNICA.md) y [tutorial](docs/TUTORIAL.md) |
| `docs/evidence/` | Logs y capturas de los escenarios simulados (A y B) |
| `docs/fuente/` | Fuentes de la memoria: texto, imágenes, diagramas, fuentes tipográficas y script de generación |

El script `docs\fuente\build_memoria.ps1` (requiere Word) genera una versión de la memoria a partir de esas
fuentes, con el nombre `Memoria Práctica 2 - STF (generada)`, sin tocar la memoria entregada.

## Protocolo

`LOG,seq,boot,ts_ms,tipo,src,valor,aux*CRC32` ↔ `ACK,seq` · `HELLO` ↔ `READY` · `PING` ↔ `PONG`.
Tipos de evento: 1 `BOOT`, 2 `TEMP`, 3 `STATE`, 4 `OVERFLOW`, 5 `FALLO`. Descripción completa en
`include/protocol.h` y en la memoria.

## Créditos

Francisco Jesús Gálvez Ruz ([Fran1102](https://github.com/Fran1102)), Sergio Cruz Exposito ([i32crexs](https://github.com/i32crexs)) y Manuel Paniagua Toro ([MaDuck27](https://github.com/MaDuck27)).

`system.h` y `system.c` (marco de tareas con máquina de estados) son del Dr. Fernando León, Universidad de Córdoba (GPL v3).
