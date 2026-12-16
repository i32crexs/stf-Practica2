# Apartado 1. Introducción y objetivos

En la práctica 1 construimos sobre el ESP32 un sistema con ESP-IDF y PlatformIO basado en la máquina de estados de `system.h`, tareas de FreeRTOS que se comunican con buffers cíclicos (`RingBuffer`) y un termistor leído con `therm.c`. En su evolución se añadieron modos de funcionamiento (NORMAL, DEGRADED y ERROR) para tolerar fallos del sensor. En esta práctica, de trabajo libre, atacamos otro fallo muy habitual en sistemas conectados: **la pérdida de la comunicación**.

El sistema desarrollado envía por Wi-Fi un **log de cambios** a un dispositivo (un PC). Si la comunicación se corta, el ESP32 **guarda el log en su memoria flash** y sigue trabajando; cuando el enlace se restablece, **expulsa todo el log acumulado** al dispositivo, en orden y sin duplicados, y continúa con el envío normal.

El sistema se construye sobre el TMR de la práctica 1: tres termistores, un votador con máscara y diagnóstico, y una tarea Wi-Fi en modo punto de acceso. Esa parte es ahora **la fuente del log**: la temperatura votada y los avisos de sensor discrepante se registran y se envían. Se añaden el log en flash, el protocolo, el motor de reenvío, el receptor y el modo Wi-Fi como estación.

## 1.1 Requisitos y cómo se cumplen

@tabcap Requisitos del enunciado del trabajo y apartado de la memoria donde se resuelven.
| Requisito | Solución | Apartado |
|---|---|---|
| Enviar por Wi-Fi un log de los cambios a un dispositivo | Cliente TCP del ESP32 hacia el receptor del PC, con tramas de texto protegidas con CRC-32 | 5 |
| Si se desconecta la comunicación, guardar la información en la flash | Log circular tolerante a fallos en una partición propia de la flash | 6 |
| Esperar a que se restablezca la conexión | Detección de caída y reintentos con espera exponencial (1 s a 8 s) | 5 |
| Expulsar todo el log guardado al dispositivo | Estado SYNC: vaciado ordenado de la flash con confirmación (ACK) de cada registro | 4 y 5 |
| Continuar el trabajo | Las tareas del sensor y de comunicaciones son independientes: el muestreo no se interrumpe en ningún momento | 3 |

## 1.2 Qué se registra

Un *cambio* es cualquiera de estos eventos: una variación de al menos 0,50 °C en la temperatura votada por el TMR respecto al último valor notificado, un cambio en el diagnóstico del TMR (un sensor pasa a discrepar o se recupera), un cambio de estado del sistema (OFFLINE, SYNC, ONLINE), un arranque del ESP32 o un aviso de pérdida de registros por flash llena. Registrar cambios y no muestras continuas reduce el tráfico y alarga el tiempo que la flash puede acumular información durante una desconexión.

## 1.3 Organización de la memoria

Tras los fundamentos de tolerancia a fallos (apartado 2) se describe la arquitectura (3), la máquina de estados (4), el protocolo (5), el almacenamiento en flash (6), la implementación y el montaje (7), el receptor (8) y las pruebas realizadas (9). El apartado 10 recoge las conclusiones y las limitaciones.

# Apartado 2. Tolerancia a fallos aplicada

El diseño se ha planteado como un ejercicio de Sistemas Tolerantes a Fallos: para cada fallo previsible se decide cómo se **detecta** y cómo se **recupera o enmascara**. Se emplean técnicas vistas en la asignatura: redundancia temporal (reintentos y retransmisión), redundancia de información (CRC), redundancia de almacenamiento (la flash actúa como réplica temporal de los datos aún no entregados), degradación controlada (modo OFFLINE) y recuperación mediante puntos de control (el último ACK persistido).

@tabcap Fallos considerados, detección y recuperación.
| Fallo | Detección | Recuperación |
|---|---|---|
| Wi-Fi caído o router apagado | Evento `STA_DISCONNECTED` y errores de socket | Pasa a OFFLINE; los eventos van a la flash; el Wi-Fi se reasocia solo cada segundo |
| Receptor caído o inaccesible | `connect()` rechazado o tiempo agotado (3 s); sin READY en 2 s | Reintentos con espera exponencial 1, 2, 4 y 8 s |
| Enlace half-open (conectado pero mudo) | ACK que no llega en 3 s; sin recibir nada en 9 s (PING/PONG); keep-alive TCP | Se declara caído; la ventana sin confirmar se vuelca a la flash |
| Trama dañada | CRC-32 en cada trama | El receptor responde NAK y el ESP32 reenvía la ventana |
| ACK perdido o reenvío | Número de secuencia por registro | El receptor deduplica y vuelve a confirmar (entrega al menos una vez, efecto de exactamente una) |
| Corte de alimentación escribiendo en flash | CRC por registro al arrancar | El registro a medias se descarta y se salta ese hueco |
| Reinicio del ESP32 con datos pendientes | Escaneo de la flash y metadatos en NVS | Se recuperan los pendientes y la numeración continúa sin repetir números |
| Flash llena | Cabeza del anillo alcanza el sector más antiguo | Se sobrescribe lo más antiguo, se cuentan los perdidos y se anotan con un registro OVERFLOW |
| Fallo de escritura en flash | Verificación leyendo de vuelta cada registro | Se reintenta en otro hueco; tres fallos seguidos llevan a ERROR y reinicio controlado |
| Tarea bloqueada | Watchdog software en el sensor (periodo + 20 %) y parada controlada con `system_task_stop` | Aviso y, en ERROR, parada ordenada de las tareas |
| Un termistor defectuoso | Votador TMR con máscara: un sensor discrepa de los otros dos | El valor central de los tres enmascara el fallo; se registra un evento FALLO con el sensor afectado |
| Los tres termistores discrepan | Votador TMR: ningún par coincide | Estado ERROR: parada ordenada de las tareas y reinicio |

# Apartado 3. Arquitectura del sistema

@img img/diag_arquitectura.png 17
@cap Arquitectura general: tareas, buffers, almacenamiento y enlace con el receptor.

El firmware se organiza con las mismas piezas de la práctica 1: una máquina de estados en `app_main` y tareas creadas con `system_task_start_in_core`. Los ficheros `system.c`, `system.h` y `therm.h` son los de la práctica 1 sin modificar; en `therm.c` solo se ha corregido la creación de la unidad ADC, que ahora se comparte entre los tres termistores. El flujo de datos es: sensor, votador, monitor (que detecta los cambios), comunicaciones (que los envía o los guarda en flash) y, de vuelta, el estado del enlace hacia el monitor.

@tabcap Tareas del sistema.
| Tarea | Núcleo | Prioridad | Pila | Función |
|---|---|---|---|---|
| `TASK_SENSOR` | 0 | 0 | 4096 B | Lee los tres termistores (o los simula) una vez por segundo |
| `TASK_COMMS` | 1 | 1 | 6144 B | Supervisa el enlace, gestiona la flash y ejecuta el motor de reenvío |
| `TASK_MONITOR` | 1 | 0 | 4096 B | Detecta cambios en la temperatura votada y en la salud del TMR, genera los eventos del log, imprime el resumen cada 2 s y maneja el LED |
| `TASK_VOTADOR` | 0 | 0 | 4096 B | Voto mayoritario con máscara, valor central y diagnóstico (OK, aviso o crítico) |
| `TASK_WIFI` | 0 | 0 | 4096 B | Levanta el punto de acceso o la estación y mantiene el indicador de enlace |

La comunicación entre tareas usa cuatro `RingBuffer` de 2048 B en modo NOSPLIT: `rbuf_votador` (sensor a votador), `rbuf_monitor` (votador a monitor), `rbuf_events` (monitor a comunicaciones, unos 100 eventos de capacidad) y `rbuf_status` (comunicaciones a monitor). Ninguna tarea productora se bloquea: si un buffer estuviera lleno se descarta el dato y se cuenta.

## 3.1 Núcleo portable y capa de hardware

Para poder probar la lógica sin la placa, el código se separó en un **núcleo portable**, que no depende de ESP-IDF, y una capa fina dependiente del hardware.

@tabcap Módulos del proyecto.
| Módulo | Tipo | Responsabilidad |
|---|---|---|
| `crc32.c` | Portable | CRC-32 IEEE (idéntico a `zlib.crc32`) |
| `flashlog.c` | Portable | Log circular en flash con CRC por registro, recuperación y metadatos |
| `protocol.c` | Portable | Codificación y decodificación de tramas con CRC |
| `fwd.c` | Portable | Motor de almacenar y reenviar: modos, ventana, ACK, temporizadores |
| `sensor_model.c` | Portable | Detector de cambios y temperatura simulada |
| `flash_hal_esp.c` | ESP32 | Implementa el acceso a la flash con `esp_partition` y los metadatos con NVS |
| `wifi.c` | ESP32 | TASK_WIFI (punto de acceso `ESPEPE`) ampliada con el modo estación y el indicador `wifi_up()` |
| `link.c` | ESP32 | Sockets TCP no bloqueantes con keep-alive |
| `task_sensor.c`, `task_votador.c` | ESP32 | Los tres termistores y el votador TMR (con modo simulado y diagnóstico enviado al monitor) |
| `task_monitor.c` | ESP32 | Monitor de la práctica 1 ampliado: detector de cambios, eventos hacia el log, consola y LED |
| `task_comprobador.c` | ESP32 | Comprobador de la parte 2 de la práctica 1 (se conserva, no se usa en esta práctica) |
| `main.c`, `task_*.c` | ESP32 | Máquina de estados y tareas de FreeRTOS |

## 3.2 Evolución respecto a la práctica 1

@tabcap Módulos de la práctica 1 y cambios introducidos en la práctica 2.
| Módulo | En la práctica 1 | En la práctica 2 |
|---|---|---|
| `task_sensor.c` | Lectura de tres termistores | Pines en `config.h` y modo simulado (`SENSOR_SIMULATED`) para probar sin sensores |
| `task_votador.c` | Voto con máscara y diagnóstico cada N periodos | Ya no cambia el estado del sistema salvo en el caso crítico (pasa a ERROR); envía además el valor central y la salud del TMR |
| `wifi.c` | Punto de acceso `ESPEPE` | Se conserva y se añade el modo estación y el indicador de enlace `wifi_up()` |
| `task_monitor.c` | Conversión a °C y mensajes por consola | Detector de cambios que alimenta el log, estado del enlace y LED |
| `flashlog`, `fwd`, `protocol`, `crc32`, `link`, `flash_hal_esp`, `task_comms` | No existían | Núcleo de almacenar y reenviar, probado en el PC |
| `tools/Receiver.java`, `host/` | No existían | Receptor con panel, simulador del dispositivo y pruebas |

Para conservar un único flujo de estados se decidió que la máquina de `system.h` describe el **enlace con el receptor** (INIT, OFFLINE, SYNC, ONLINE y ERROR). La salud de los sensores no es un estado del sistema sino un dato que el votador envía al monitor, que lo registra como evento (tipo FALLO). Del TMR de la práctica 1 se mantiene el criterio completo: un sensor discrepante es un aviso que el valor central enmascara; la discrepancia entre los tres es crítica y lleva a ERROR.

# Apartado 4. Máquina de estados

@img img/diag_estados.png 17
@cap Máquina de estados del sistema (`system.h`).

@tabcap Estados del sistema.
| Estado | Comportamiento de los eventos | LED |
|---|---|---|
| INIT | Arranque: NVS, Wi-Fi y tareas. COMMS abre el log en flash y pasa a OFFLINE | Apagado |
| OFFLINE | Sin enlace: cada evento se guarda en la flash. Se intenta conectar con espera exponencial | Parpadeo lento (1 Hz) |
| SYNC | Enlace recuperado: se vuelca la flash al receptor en orden. Los eventos nuevos se siguen guardando en flash para no desordenar | Parpadeo rápido (4 Hz) |
| ONLINE | Enlace correcto y sin atrasos: cada evento se envía directamente y espera su ACK | Fijo |
| ERROR | Flash inutilizable o discrepancia crítica entre los tres sensores: se detienen las tareas y se reinicia a los 10 s | Doble destello |

Dos decisiones merecen explicación. En **ONLINE no se escribe en la flash**, lo que evita desgaste innecesario; si el enlace cae, los registros enviados y todavía sin confirmar (la ventana) se vuelcan entonces a la flash, de modo que no se pierde ninguno. En **SYNC los eventos nuevos van a la flash** y no directamente a la red: así el receptor siempre recibe los registros en orden de secuencia, y solo cuando la flash queda vacía y todo está confirmado se pasa a ONLINE.

Cada cambio de estado queda también anotado como un registro del log (tipo STATE), de modo que el receptor puede reconstruir el historial de desconexiones del dispositivo.

# Apartado 5. Protocolo de comunicación

El ESP32 actúa como cliente TCP y el PC como servidor (puerto 5000). Las tramas son de texto, una por línea, y terminan en un CRC-32 en hexadecimal calculado sobre el texto anterior al asterisco.

```
LOG,41,3,125040,2,1,2531,0*8A1F03C2
```

@tabcap Mensajes del protocolo.
| Mensaje | Sentido | Campos |
|---|---|---|
| `HELLO` | ESP32 a receptor | id, arranque, uptime (ms), siguiente seq, pendientes en flash |
| `READY` | Receptor a ESP32 | Última seq almacenada por el receptor |
| `LOG` | ESP32 a receptor | seq, arranque, ts (ms), tipo, origen, valor, aux |
| `ACK` | Receptor a ESP32 | seq confirmada (una por registro) |
| `NAK` | Receptor a ESP32 | Trama recibida con CRC erróneo: reenviar la ventana |
| `PING` / `PONG` | Ambos | Latido cuando no hay tráfico |

@img img/diag_secuencia.png 14.5
@cap Secuencia del protocolo: handshake, envío directo, caída del enlace y sincronización.

## 5.1 Entrega fiable y deduplicación

Se usa una **ventana deslizante de 8 registros**: se pueden enviar hasta 8 sin confirmar. Cada registro lleva un número de secuencia global estrictamente creciente que no se reutiliza nunca (ver apartado 6). El receptor confirma cada registro con su `ACK`, y también cuando es un duplicado. Así, si un ACK se pierde en un corte, el reenvío es inocuo: el receptor lo descarta por número de secuencia. El resultado es entrega *al menos una vez* con efecto de *exactamente una*.

En `READY` el receptor informa de la última secuencia que tiene. El ESP32 no recorta su flash por ese dato (por prudencia), pero si el receptor va por delante, por ejemplo tras borrar la NVS al reflashear, **avanza su numeración** para que los nuevos eventos no se descarten como duplicados.

## 5.2 Detección de fallos del enlace

@tabcap Temporizadores del enlace.
| Parámetro | Valor | Misión |
|---|---|---|
| Tiempo de `connect()` | 3 s | Evitar esperas indefinidas |
| Espera de `READY` | 2 s | Detectar receptor que acepta pero no responde |
| Espera de ACK | 3 s | Detectar enlace roto con datos en vuelo |
| `PING` si no hay tráfico | 5 s | Latido cuando el sensor no genera cambios |
| Silencio máximo | 9 s | Detectar enlace half-open sin datos en vuelo |
| Reintento de conexión | 1, 2, 4, 8 s (tope 8 s) | Espera exponencial para no saturar |

Además se activa el keep-alive de TCP del sistema operativo (5 s de inactividad, 2 s entre sondas, 3 sondas) como segunda red de seguridad, y se consulta directamente si el Wi-Fi sigue asociado, lo que permite declarar la caída de inmediato cuando se apaga el router.

## 5.3 Hora real de los eventos

Cada registro lleva el instante de generación en milisegundos desde el arranque. En el `HELLO` el ESP32 envía su `uptime`, con lo que el receptor calcula el desfase entre el reloj del ESP32 y el suyo: hora real = hora de recepción del HELLO menos uptime del HELLO más ts del evento. Así, los datos que llegan tarde desde la flash aparecen con su hora **original** y no con la de llegada.

# Apartado 6. Almacenamiento en flash

@img img/diag_flash.png 15.5
@cap Partición, anillo de sectores y formato del registro de 32 bytes.

## 6.1 Por qué una partición propia

Se reserva en `partitions.csv` una partición de datos `logstore` de 256 KiB (64 sectores de 4 KiB). Se prefirió acceso directo con `esp_partition` a un sistema de ficheros por tres razones: no añade dependencias externas, permite un CRC por registro con recuperación determinista tras un corte de luz, y el desgaste queda repartido uniformemente al escribir en anillo. Los metadatos (que cambian poco) van en NVS, que ya incorpora nivelado de desgaste.

## 6.2 Funcionamiento del log circular

- **Registro de 32 bytes** con CRC-32 de los 28 bytes anteriores; caben 128 por sector.
- **Escritura secuencial**. Al entrar en un sector se comprueba si está en blanco y, si no, se borra. Cada registro se verifica leyéndolo de vuelta; si falla, se marca el hueco como malo y se reintenta en el siguiente.
- **Anillo lleno**: se sobrescribe el sector más antiguo (política *drop-oldest*). Los registros pendientes que se pierden se cuentan y se anotan en el propio log con un registro OVERFLOW.
- **Arranque**: se escanea toda la partición. Un hueco vacío son 32 bytes `0xFF`; un hueco no vacío con CRC incorrecto es una escritura interrumpida y se ignora. Se recuperan la cabeza, el cursor de lectura y el número de pendientes.
- **Confirmación**: el ACK avanza el cursor. El último ACK se guarda en NVS cada 64 confirmaciones y al terminar la sincronización.

## 6.3 Numeración que nunca se repite

Los números de secuencia se reservan **por bloques de 64** en NVS (una escritura cada 64 eventos). Tras cualquier reinicio, la siguiente secuencia es el máximo de la reserva, la última secuencia encontrada en flash más uno y el último ACK más uno. Nunca se reutiliza un número, lo que permite al receptor deduplicar. Tras un reinicio aparece un salto en la numeración (se pierde el resto del bloque reservado); el receptor lo distingue de una pérdida real por el campo de arranque.

## 6.4 Capacidad y desgaste

@tabcap Capacidad y desgaste estimados de la partición `logstore`.
| Magnitud | Valor | Cálculo |
|---|---|---|
| Registros totales | 8192 | 256 KiB / 32 B |
| Registros útiles | 8064 | Se reserva un sector de trabajo (128 registros) |
| Autonomía a 1 evento/s | 2,2 h | 8064 / 3600 |
| Autonomía a 1 evento cada 3 s | 6,7 h | 8064 x 3 / 3600 |
| Ciclos de borrado por sector | 1 cada 64 sectores escritos | Escritura en anillo uniforme |
| Vida útil con 100 000 ciclos de borrado y 1 evento/s continuo | unos 25 años | 100 000 x 8064 eventos / (3600 x 24 x 365) |

Son estimaciones teóricas: el ciclo de borrado de 100 000 es un valor típico de las memorias NOR SPI. Además, en funcionamiento normal (ONLINE) no se escribe nada en la flash, por lo que el desgaste real es mucho menor.

# Apartado 7. Implementación y montaje

## 7.1 Montaje

@tabcap Material necesario.
| Elemento | Detalle |
|---|---|
| Placa | ESP32 DevKit (`esp32dev`, 4 MB de flash) con cable USB |
| Sensores | Tres termistores NTC 10 kΩ, cada uno con su resistencia fija de 10 kΩ, como en la práctica 1 (opcional: hay entornos simulados) |
| Red | Modo punto de acceso: el propio ESP32 crea la red `ESPEPE` y el PC se une a ella. Modo estación: router Wi-Fi de 2,4 GHz |
| Dispositivo receptor | PC en la misma red con JDK 11 o superior |

Conexión de los tres termistores (los pines están en `config.h`): para cada uno, el pin de alimentación del divisor va a una pata del NTC y la otra pata va al nodo conectado al pin ADC; del nodo a masa, la resistencia fija de 10 kΩ. Los pares (ADC, alimentación) son (`GPIO35`, `GPIO15`), (`GPIO34`, `GPIO14`) y (`GPIO32`, `GPIO19`). Los tres pines de lectura pertenecen al ADC1: el ADC2 (por ejemplo `GPIO25` y `GPIO26`) lo comparte el controlador Wi-Fi del ESP32 y sus lecturas fallan con la red activa. El LED de estado es el azul de la placa (`GPIO2`).

@img img/montaje_lateral.jpg 11.5
@cap Montaje real, vista lateral: ESP32 DevKit sobre dos minibreadboards, con los tres termistores NTC y sus resistencias.

@img img/montaje_superior.jpg 11.5
@cap Montaje real, vista superior: el LED azul es el de estado (`GPIO2`) y el rojo indica que la placa está alimentada por el cable USB.

## 7.2 Configuración y compilación

Las credenciales no se suben al repositorio: se copia `include/secrets.example.h` a `include/secrets.h` y se rellenan, solo si se usa el modo estación, `WIFI_SSID`, `WIFI_PASS` y `SERVER_IP` (la IP que muestra el receptor al arrancar). En el modo punto de acceso (por defecto) no hace falta nada: el ESP32 crea la red `ESPEPE`, el PC se une a ella y el receptor queda normalmente en `192.168.4.2`. El resto de parámetros están en `config.h`. `platformio.ini` define cuatro entornos: `esp32dev` (termistores reales), `esp32dev_sim` (temperatura simulada), `esp32dev_sim_fault` (simulada, con un sensor que se desvía a ratos para probar el aviso del TMR) y `esp32dev_sta_sim` (simulada, con el Wi-Fi como estación).

```
pio run -e esp32dev_sim -t upload
pio device monitor
```

## 7.3 Fragmentos destacados

Al detectarse la caída del enlace, la ventana sin confirmar se vuelca a la flash antes de pasar a OFFLINE (`fwd.c`):

```
void fwd_link_down(fwd_t *f)
{
    if (f->mode == FWD_OFFLINE) return;
    fwd_mode_t was = f->mode;
    uint8_t n = f->wn;
    fwd_slot_t copy[FWD_WINDOW];
    memcpy(copy, f->win, sizeof(copy));
    f->wn = 0;
    f->mode = FWD_OFFLINE;
    f->st.link_downs++;
    if (was == FWD_ONLINE)                  /* aun no estaba en flash */
        for (uint8_t i = 0; i < n; i++)
            (void)store_flash(f, &copy[i].rec);
    (void)flashlog_commit(f->log);
    ...
}
```

Cada escritura en flash se verifica y, si falla, se reintenta en otro hueco (`flashlog.c`):

```
wr = fl->hal.write(fl->hal.ctx, slot * FL_REC_SIZE, &w, FL_REC_SIZE);
rd = fl->hal.read (fl->hal.ctx, slot * FL_REC_SIZE, &chk, FL_REC_SIZE);
if (wr == 0 && rd == 0 && memcmp(&w, &chk, FL_REC_SIZE) == 0) { ... return FL_OK; }
fl->st_write_err++;               /* hueco malo: se salta */
fl->head = next_slot(fl, slot);
```

## 7.4 Estructura del repositorio

El repositorio sigue la organización de la práctica 1 (`src/`, `include/`, `platformio.ini`, `sdkconfig.esp32dev`) y añade la partición de datos del log, el receptor y las pruebas en PC.

@img img/cap_estructura.png 12.5
@cap Estructura del repositorio.

# Apartado 8. Receptor y panel de control

El dispositivo receptor es el programa `tools/Receiver.java`, que se ejecuta con `java tools/Receiver.java` sin compilar ni instalar nada. Hace de servidor TCP en el puerto 5000, valida el CRC de cada trama, deduplica por número de secuencia, responde con ACK, estima la hora real de cada evento y guarda todo en `logs/<dispositivo>.csv`. Al reiniciar, recupera lo ya almacenado y lo declara en `READY`.

Además sirve un **panel web** en `http://localhost:8080` con el estado del enlace, contadores (recibidos, recuperados de la flash, duplicados descartados y huecos por pérdida), una gráfica de temperatura por hora real con los periodos sin enlace sombreados y la tabla de los últimos eventos. Los puntos magenta son datos recuperados de la flash del ESP32.

@img img/real_1_conectado.png 16
@cap Panel del receptor con el ESP32 real conectado (`esp32-stf`, estado CONECTADO) y los primeros registros recuperados de su flash.

El panel incluye **inyección de fallos** para las demostraciones: *Cortar enlace* cierra la conexión y rechaza las reconexiones durante N segundos (equivale a que se caiga el router) y *Silenciar* mantiene la conexión pero deja de contestar (enlace half-open), de modo que el ESP32 debe detectarlo por el tiempo de espera del ACK.

# Apartado 9. Pruebas y resultados

> **Alcance de las pruebas.** La lógica se ha verificado primero en el PC, con el mismo núcleo (`flashlog`, `fwd`, `protocol`, `crc32`, `sensor_model`) que ejecuta el ESP32 (apartados 9.1, 9.3 y 9.4); el firmware completo se ha compilado con la toolchain de ESP-IDF (9.2) y, por último, el sistema se ha ejecutado en la **placa ESP32 real** con los tres termistores y el receptor en el PC (9.5).

## 9.1 Pruebas unitarias del núcleo (PC)

Se ejecutan 56 comprobaciones con una flash simulada con inyección de fallos (corte de luz a mitad de escritura y bit alterado) y un enlace simulado (cae, vuelve, calla y corrompe tramas).

@tabcap Resultado de las pruebas unitarias.
| Grupo | Comprobaciones | Resultado |
|---|---|---|
| CRC-32 y protocolo | 7 | Correctas |
| flashlog: escritura, lectura y confirmación | 7 | Correctas |
| flashlog: recuperación tras reinicio y corte de luz | 11 | Correctas |
| flashlog: anillo lleno y contabilidad de perdidos | 4 | Correctas |
| fwd: caída y recuperación del enlace (error de envío, silencio, NAK) | 16 | Correctas |
| fwd: reinicio durante la desconexión | 4 | Correctas |
| fwd: ACK perdido, deduplicación y READY | 3 | Correctas |
| fwd, sensor_model: TMR simulado, valor central y detector de cambios | 4 | Correctas |
| **Total** | **56** | **56 correctas, 0 fallidas** |

@img img/cap_tests_1.png 12.5
@cap Pruebas unitarias del núcleo (primera parte).

@img img/cap_tests_2.png 13.5
@cap Pruebas unitarias del núcleo (segunda parte).

## 9.2 Compilación del firmware

Como no había PlatformIO instalado, todos los ficheros del firmware se compilaron con la toolchain `xtensa-esp-elf-gcc` 14.2 y las cabeceras de ESP-IDF 5.5 que instala el Arduino IDE, con `-Wall -Wextra`. Los 16 ficheros (incluido el `task_comprobador.c` de la práctica 1) compilan sin errores en tres variantes (termistores reales con AP, simulado con AP y simulado con estación); el único aviso es una deprecación de `ADC_ATTEN_DB_11` en `therm.c`, fichero de la práctica 1 que se mantiene sin cambios. Esta comprobación valida el uso de las APIs; después el firmware se grabó en la placa y se probó en funcionamiento (apartado 9.5).

@img img/cap_compilacion.png 13
@cap Compilación de los 16 ficheros del firmware fusionado (variante simulada con demo de fallo).

## 9.3 Escenario A: corte del enlace y enlace mudo

Se ejecuta el simulador del dispositivo (mismo núcleo que el firmware, flash en fichero y TCP real) contra el receptor. Primero el dispositivo se conecta y pasa a ONLINE:

@img img/cap_A_dispositivo_inicio.png 14.5
@cap Arranque, conexión y paso a ONLINE.

Desde el panel se pulsa *Cortar enlace 25 s*. El dispositivo detecta la caída, pasa a OFFLINE y guarda los cambios en la flash, mientras reintenta con espera exponencial:

@img img/cap_A_dispositivo_corte.png 14.5
@cap El enlace cae: los cambios se guardan en la flash y los reintentos se espacian 1, 2 y 4 s.

@img ../evidence/dash_A2_offline.png 15
@cap Panel durante el corte: dispositivo desconectado y banda de enlace perdido.

Al restablecerse el enlace, el dispositivo envía `HELLO` con 16 registros pendientes, pasa a SYNC y vuelca la flash; al quedar vacía pasa a ONLINE:

@img img/cap_A_dispositivo_sync.png 12
@cap Enlace recuperado: OFFLINE, SYNC y ONLINE.

@img ../evidence/dash_A3_recuperado.png 15
@cap Panel tras la recuperación: 14 eventos recuperados de la flash (puntos magenta) con su hora original.

@img img/cap_A_receptor.png 15
@cap Salida del receptor: corte inyectado, silencio y registros recuperados.

Después se pulsa *Silenciar 12 s*. El receptor sigue conectado pero no contesta; el dispositivo lo detecta por el silencio, vuelca a flash lo pendiente y, al volver a contestar el receptor, sincroniza de nuevo.

@img ../evidence/dash_A4_final.png 15
@cap Panel al final del escenario: dos periodos sin enlace y el log completo.

@tabcap Resultados del escenario A.
| Comprobación | Resultado |
|---|---|
| Eventos generados y recibidos | 46 de 46, sin huecos por pérdida |
| Eventos recuperados de la flash | 18, en orden y con su hora original |
| Duplicados | 0 |
| Detección del corte inyectado | Inmediata (conexión cerrada por el receptor) |
| Detección del enlace mudo | Por silencio (unos 8 s sin tráfico), según el diseño |
| Vuelta a ONLINE tras restablecerse | En segundos (depende de la espera de reintento, máximo 8 s) |

## 9.4 Escenario B: corte de alimentación con datos en flash

Con el receptor apagado, el dispositivo acumula 16 registros en la flash y se simula un corte de alimentación. Al relanzarlo, recupera los registros de la flash y, al aparecer el receptor, los envía.

@img img/cap_B_dispositivo_corte.png 13.5
@cap Sin receptor: los eventos se acumulan en la flash hasta el corte de alimentación simulado.

@img img/cap_B_dispositivo_arranque.png 14.5
@cap Tras el reinicio: arranque 2, recupera 16 registros pendientes y la secuencia continúa en 65.

@img img/cap_B_receptor.png 15
@cap El receptor recibe los registros del arranque anterior y después los nuevos.

@img ../evidence/dash_B_tras_reinicio.png 15
@cap Panel tras el reinicio. Los datos de antes del corte se dibujan juntos porque el reloj de aquel arranque ya no se conoce. El dispositivo simulado había terminado su ejecución de 25 s.

El salto de numeración (de la 16 a la 65) es el esperado por la reserva de bloques de 64 y el receptor lo clasifica como salto por reinicio, no como pérdida.

## 9.5 Pruebas en la placa real

Por último, el firmware se grabó en el ESP32 DevKit del montaje del apartado 7.1, con los tres termistores reales, y se ejecutó contra el receptor del PC, que se unió a la red `ESPEPE` creada por la propia placa. Las capturas de este apartado son del panel del receptor durante esa prueba.

**Incidencia durante la puesta en marcha.** Al principio el ESP32 se unía al Wi-Fi pero se quedaba en OFFLINE: el cortafuegos de Windows del PC receptor rechazaba las conexiones entrantes al puerto 5000. El sistema se comportó como está diseñado: siguió midiendo y guardó los cambios de los primeros arranques en la flash, sin perder nada. Al permitir el puerto, el ESP32 completó el `HELLO` / `READY`, pasó a SYNC y entregó todo lo acumulado, como muestra la tabla de eventos:

@img img/real_2_tabla_eventos.png 10
@cap Eventos recibidos al establecerse el enlace: los registros de los arranques 1 a 4 llegan en orden y marcados como recuperados de la flash. Debajo, los saltos de numeración por reinicio, que el receptor no cuenta como pérdidas.

A continuación se provocaron varios cortes del enlace. En el primero, el ESP32 pasa a OFFLINE a las 13:46:05, guarda los cambios en la flash y, al volver el receptor, sincroniza y vuelve a ONLINE a las 13:46:20:

@img img/real_3_primer_corte.png 13
@cap Primer corte del enlace (banda roja) y vuelta a ONLINE.

Con más cortes, la gráfica muestra los periodos sin enlace sombreados y los datos que llegaron directamente (verde):

@img img/real_4_varios_cortes.png 13
@cap Dos cortes del enlace; el log queda completo y ordenado.

Durante un corte, los eventos generados llegan después con un retraso de entre 4,6 y 17,5 s, marcados como recuperados de la flash y con su hora original. Entre ellos están los avisos del TMR (`sensor 1 discrepante`, `sensor 2 discrepante`), que prueban que el votador trabaja con sensores reales:

@img img/real_5_recuperacion.png 13
@cap Recuperación tras un corte: eventos recuperados de la flash, seguidos de OFFLINE → SYNC → ONLINE.

Al final de la prueba el ESP32 también se reinició (arranque nº 5) y la numeración continuó sin pérdidas:

@img img/real_6_final.png 13
@cap Estado final del panel: 71 eventos recibidos, 23 de ellos recuperados de la flash, sin errores de CRC, duplicados ni huecos por pérdida.

@tabcap Resumen de la prueba en la placa real.
| Comprobación | Resultado observado |
|---|---|
| Conexión Wi-Fi y TCP con el receptor | Dispositivo `esp32-stf` conectado; `HELLO` / `READY` y paso OFFLINE, SYNC y ONLINE |
| Entrega de lo guardado antes de tener enlace | Registros de los 4 primeros arranques recibidos en orden, marcados como recuperados de la flash |
| Cortes del enlace | OFFLINE con guardado en flash; al volver, SYNC y ONLINE con los eventos recibidos con su hora original |
| Reinicio del ESP32 | Arranque nº 5 y numeración continuada, sin huecos por pérdida |
| Sensores reales y TMR | Temperaturas medidas y eventos `FALLO` de sensor discrepante registrados y entregados |
| Integridad al final | 71 eventos, 23 recuperados, 0 tramas con CRC erróneo, 0 duplicados, 0 huecos por pérdida |

# Apartado 10. Conclusiones y trabajo futuro

Se ha diseñado e implementado un sistema que cumple el objetivo planteado: registra cambios y los envía por Wi-Fi; ante una caída guarda el log en la flash; y al restablecerse el enlace lo vuelca completo, en orden y sin duplicados, sin interrumpir el muestreo. Se han aplicado técnicas de la asignatura (detección por tiempos de espera, redundancia temporal y de información, degradación controlada y recuperación con puntos de control) y se ha reutilizado la infraestructura de la práctica 1 (`system.h`, tareas, buffers y termistor).

Las pruebas en el PC con el mismo núcleo que ejecuta el ESP32 muestran el comportamiento previsto ante corte de enlace, enlace mudo, trama corrupta, ACK perdido, reinicio y corte de alimentación a mitad de escritura. La prueba en la placa real (apartado 9.5) confirma el comportamiento con el hardware: el ESP32 guarda en su flash mientras no hay enlace y, al restablecerse, entrega todo en orden y sin duplicados.

**Limitaciones.** (1) La prueba en la placa real se hizo con un único ESP32 y durante unos minutos: no se ha probado un funcionamiento prolongado ni el llenado completo de la flash (esto último sí se prueba en el PC). (2) La comunicación no está cifrada ni autenticada: la transferencia sobre TCP en claro es suficiente para el alcance académico, pero en un entorno real convendría TLS. (3) Los tiempos son estimaciones de diseño; en la placa solo se han observado, no medido de forma sistemática. (4) El receptor admite varios dispositivos, pero el panel muestra el primero.

**Trabajo futuro.** Sincronizar el reloj con SNTP para tener hora absoluta en el ESP32, comprimir lotes en la fase SYNC, cifrar con TLS, medir latencias y consumo, y registrar en el log también las tres lecturas crudas del TMR para poder reconstruir el diagnóstico.

## Referencias

- Documentación de ESP-IDF: API de particiones (`esp_partition`), NVS, Wi-Fi (`esp_wifi`), sockets lwIP y FreeRTOS.
- Material de la asignatura Sistemas Tolerantes a Fallos: temas de redundancia de la información, redes y software tolerantes a fallos.
- IEEE 802.3, CRC-32 (el mismo polinomio que `zlib`).
- Código de la práctica 1 y `system.h`, Dr. Fernando León, Universidad de Córdoba.
