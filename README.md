# STF · Práctica 2 — Registro de cambios por Wi-Fi con respaldo en flash

Sistemas Tolerantes a Fallos · Grado en Ingeniería Informática · Universidad de Córdoba

Sistema embebido sobre **ESP32** (ESP-IDF + PlatformIO) que registra los cambios de un TMR de temperatura
(tres termistores y votador) y los envía por Wi-Fi (TCP) a un dispositivo. Si la comunicación se corta, el
ESP32 **guarda el log en su memoria flash** y, al restablecerse el enlace, **vuelca todo lo acumulado** al
receptor, en orden y sin duplicados, sin interrumpir el muestreo.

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
TASK_WIFI: punto de acceso "STF-P2-LogFlash" o estación con router
```

## Estructura del repositorio

| Ruta | Contenido |
|---|---|
| `src/`, `include/` | Firmware ESP-IDF (C). `config.h` agrupa estados, pines, Wi-Fi y mensajes |
| `src/flashlog.c`, `fwd.c`, `protocol.c`, `crc32.c`, `sensor_model.c` | Núcleo portable, probado en el PC |
| `src/flash_hal_esp.c`, `link.c`, `wifi.c`, `task_*.c`, `main.c` | Capa de hardware y tareas de FreeRTOS |
| `partitions.csv`, `sdkconfig.esp32dev` | Tabla de particiones con `logstore` (256 KiB) y flash de 4 MB |
| `tools/Receiver.java`, `tools/web/` | Receptor TCP y panel web |
| `host/` | Pruebas unitarias, simulador del dispositivo y escenarios de demostración |
| `docs/` | Memoria (`.docx`, `.pdf`), diagramas, capturas y evidencias |

## Requisitos

- PlatformIO con `platform = espressif32@6.10.0`, `framework = espidf` (el mismo entorno que la práctica 1).
- Placa `esp32dev` con 4 MB de flash. Tres termistores NTC 10 kΩ con resistencia fija de 10 kΩ; pines
  (ADC, alimentación): `35/15`, `26/14`, `25/19` (modificables en `include/config.h`).
- Un PC con JDK 11 o superior para el receptor.

## Uso

1. Receptor: `java tools/Receiver.java` (muestra la IP del equipo; panel en <http://localhost:8080>).
2. Elegir entorno y cargar: `pio run -e <entorno> -t upload` y `pio device monitor`.

   | Entorno | Sensores | Wi-Fi |
   |---|---|---|
   | `esp32dev` | 3 termistores reales | punto de acceso `STF-P2-LogFlash` |
   | `esp32dev_sim` | simulados | punto de acceso `STF-P2-LogFlash` |
   | `esp32dev_sim_fault` | simulados; el sensor 3 se desvía a ratos (aviso del TMR) | punto de acceso `STF-P2-LogFlash` |
   | `esp32dev_sta_sim` | simulados | estación: copiar `include/secrets.example.h` a `secrets.h` |

   En modo punto de acceso el PC se une a la red `STF-P2-LogFlash` y el receptor suele quedar en `192.168.4.2`.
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

## Protocolo

`LOG,seq,boot,ts_ms,tipo,src,valor,aux*CRC32` ↔ `ACK,seq` · `HELLO` ↔ `READY` · `PING` ↔ `PONG`.
Tipos de evento: 1 `BOOT`, 2 `TEMP`, 3 `STATE`, 4 `OVERFLOW`, 5 `FALLO`. Descripción completa en
`include/protocol.h` y en la memoria.

## Estado de la verificación

La lógica y el protocolo están verificados en el PC (56 pruebas y escenarios con TCP real) y todo el
firmware compila con ESP-IDF 5.5 en tres variantes. La prueba en la placa real está pendiente
(apartado 9.5 de la memoria).

## Base

`system.h` y `system.c`: Dr. Fernando León, Universidad de Córdoba (GPL v3).
