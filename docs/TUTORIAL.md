# Tutorial de uso y demostración

[← Volver al README](../README.md) · [Documentación técnica](DOCUMENTACION_TECNICA.md) · [Memoria completa (PDF)](Memoria%20Pr%C3%A1ctica%202%20-%20STF.pdf)

Guía paso a paso para poner en marcha el sistema y ver cómo se comporta ante un fallo del enlace. Hay dos
caminos: con la **placa real** (apartado 2) o **sin hardware**, con un simulador en el PC (apartado 3). En
ambos se usa el mismo receptor y el mismo panel.

## Contenido

1. [Qué necesitas](#1-qué-necesitas)
2. [Con la placa real](#2-con-la-placa-real)
3. [Sin hardware: simulador en el PC](#3-sin-hardware-simulador-en-el-pc)
4. [Cómo leer el panel](#4-cómo-leer-el-panel)
5. [Demostración guiada: provocar un fallo](#5-demostración-guiada-provocar-un-fallo)
6. [Qué resultado esperar](#6-qué-resultado-esperar)
7. [Si algo no funciona](#7-si-algo-no-funciona)

## 1. Qué necesitas

| Elemento | Para qué | Obligatorio |
|---|---|---|
| PC con **JDK 11 o superior** | Ejecutar el receptor y el panel (`java tools/Receiver.java`, sin compilar) | Sí |
| Navegador | Ver el panel en `http://localhost:8080` | Sí |
| **PlatformIO** | Compilar y cargar el firmware en el ESP32 | Solo con placa |
| Placa **ESP32 DevKit** de 4 MB, 3 termistores NTC de 10 kΩ y 3 resistencias de 10 kΩ | El montaje real | Solo con placa |
| **gcc** (MinGW en Windows) | Pruebas unitarias y simulador | Solo sin placa |

## 2. Con la placa real

### 2.1 Montaje

Cada termistor se alimenta desde un pin de la placa y se lee en un pin del ADC1. Una resistencia de 10 kΩ lo
conecta a masa y forma el divisor de tensión:

```
GPIO de alimentación ──► NTC 10 kΩ ──┬──► GPIO de lectura (ADC1)
                                     │
                                  10 kΩ
                                     │
                                    GND
```

| Sensor | Alimentación | Lectura |
|---|---|---|
| 1 | `GPIO15` | `GPIO35` |
| 2 | `GPIO14` | `GPIO34` |
| 3 | `GPIO19` | `GPIO32` |

> Los pines de lectura **deben ser del ADC1** (`GPIO32` a `GPIO39`). El ADC2 lo comparte el Wi-Fi y sus
> lecturas fallan con la red activa.

<p align="center">
  <img src="fuente/img/montaje_lateral.jpg" alt="Vista lateral del montaje" width="48%">
  <img src="fuente/img/montaje_superior.jpg" alt="Vista superior del montaje" width="48%">
</p>

### 2.2 Cargar el firmware

Con la placa conectada por USB, desde la raíz del repositorio:

```powershell
pio run -e esp32dev -t upload
pio device monitor
```

El entorno `esp32dev` usa los tres termistores reales y crea la red Wi-Fi `ESPEPE`, con clave `ESPESPESP`
(`WIFI_AP_PASS` en `include/config.h`). El LED azul de la placa indica el estado: fijo, `ONLINE`; parpadeo
rápido, `SYNC`; parpadeo lento, `OFFLINE`; doble destello, `ERROR`.

### 2.3 Conectar el PC y arrancar el receptor

1. Une el PC a la red Wi-Fi **`ESPEPE`**. El receptor suele quedar en `192.168.4.2` (si no, configura esa IP a
   mano con máscara `255.255.255.0` y puerta de enlace `192.168.4.1`).
2. Permite el **puerto TCP 5000** y el **8080** en el cortafuegos de Windows. Sin esto el ESP32 se une al Wi-Fi
   pero se queda en `OFFLINE`.
3. Arranca el receptor desde la raíz del repositorio:

```powershell
java tools/Receiver.java
```

4. Abre <http://localhost:8080>. Al cabo de unos segundos el panel muestra al dispositivo `esp32-stf` conectado.

![Panel con el ESP32 real conectado](fuente/img/real_1_conectado.png)

## 3. Sin hardware: simulador en el PC

El simulador ejecuta **el mismo núcleo** que el firmware (`flashlog.c`, `fwd.c`, `protocol.c`, …) y se conecta
por TCP real al receptor. La flash se emula con un fichero. Desde la raíz del repositorio, en Windows con gcc:

```powershell
# 1. Receptor (déjalo abierto en una terminal)
java tools/Receiver.java

# 2. En otra terminal: compilar y ejecutar el simulador
host\build.bat sim
host\sim_device.exe --flash host\flash_sim.bin --reset-flash
```

Abre <http://localhost:8080>: verás a `esp32-sim` conectado y la temperatura simulada. Opciones útiles del
simulador: `--period 500` (milisegundos entre muestras), `--duration 60` (segundos hasta terminar) y
`--crash-after 15` (simula un **corte de alimentación** tras 15 eventos; al relanzarlo sin `--reset-flash`
recupera el log desde el fichero).

También se pueden lanzar los dos escenarios de demostración completos, que generan las evidencias de
`docs/evidence/` (requiere Google Chrome para las capturas):

```powershell
bash host/run_demo.sh
```

## 4. Cómo leer el panel

| Zona | Qué muestra |
|---|---|
| Tarjetas superiores | Eventos recibidos, **recuperados de la flash**, duplicados descartados, huecos por pérdida y último dato |
| Gráfica | Temperatura por **hora real del evento**. Verde: llegó en directo. Magenta: recuperado de la flash. Banda roja: periodo sin enlace |
| Últimos eventos | Número de secuencia, hora del evento, tipo (`TEMP`, `STATE`, `BOOT`, `FALLO`), detalle, retraso y llegada |
| Inyección de fallos | Botones para provocar fallos del enlace durante las demostraciones |

## 5. Demostración guiada: provocar un fallo

Con el dispositivo en `ONLINE`:

1. **Cortar el enlace.** Pulsa *Cortar enlace 20 s* (o *60 s*). El receptor cierra la conexión y rechaza las
   reconexiones, como si se hubiera caído el router. En el monitor serie el ESP32 pasa a `OFFLINE` y muestra
   `GUARDADO EN FLASH` en cada cambio; sigue midiendo sin perder nada. El LED parpadea despacio.
2. **Esperar.** Mientras dure el corte, los eventos se acumulan en la flash del ESP32 y en el panel aparece la
   banda roja de «sin enlace».
3. **Recuperación.** Al terminar el corte el ESP32 reconecta, envía `HELLO` y recibe `READY`; pasa a `SYNC` y
   **vuelca la flash en orden**; cuando está vacía, vuelve a `ONLINE`. Los datos del periodo sin enlace aparecen
   en magenta (*recuperado de la flash*) con **su hora original**, no con la de llegada.

![Primer corte del enlace y recuperación](fuente/img/real_3_primer_corte.png)

Otras pruebas que puedes hacer:

| Prueba | Cómo | Qué debe ocurrir |
|---|---|---|
| **Silencio** (enlace semiabierto) | Botón *Silenciar 15 s* | La conexión sigue abierta pero el receptor no contesta; el ESP32 lo detecta por el tiempo de espera del ACK (3 s) y pasa a `OFFLINE` |
| **Retirar fallos** | Botón *Retirar fallos* | Termina el corte o el silencio antes de tiempo |
| **Reinicio del ESP32** | Pulsa el botón `EN` de la placa o desconecta la alimentación | Al volver, el log persistente conserva lo pendiente: el panel muestra un nuevo evento `BOOT` y la numeración continúa sin huecos por pérdida |
| **Fallo de un sensor** | Calienta un termistor con la mano (o usa el entorno `esp32dev_sim_fault`) | El votador enmascara el sensor discrepante y se registra un evento `FALLO` |

## 6. Qué resultado esperar

Tras varios cortes y un reinicio (prueba realizada en la placa real), el panel debe mostrar **cero errores de
CRC, cero duplicados y cero huecos por pérdida**: el ESP32 entregó todo lo guardado, en orden.

![Estado final de la prueba en la placa real](fuente/img/real_6_final.png)

Los saltos de numeración «por reinicio» son normales: tras arrancar, el ESP32 continúa desde el final del bloque
de números reservado, y el receptor los distingue de una pérdida real por el campo `boot`.

La salida de consola del simulador tiene este aspecto cuando el enlace cae y se recupera (escenario A):

![Consola del dispositivo al caer el enlace](fuente/img/cap_A_dispositivo_corte.png)

## 7. Si algo no funciona

| Síntoma | Causa probable y solución |
|---|---|
| El ESP32 se une al Wi-Fi pero se queda en `OFFLINE` | El cortafuegos del PC bloquea el puerto TCP 5000 (y el 8080): crea una regla de entrada que lo permita |
| El PC no obtiene IP en la red `ESPEPE` | Se asigna por DHCP; si no, configura a mano `192.168.4.2`, máscara `255.255.255.0`, puerta de enlace `192.168.4.1` |
| El PC tiene Wi-Fi pero el ESP32 no conecta | El PC debe estar unido a `ESPEPE`, no a otra red (por ejemplo, la de la universidad) |
| `localhost:8080` no carga | Ejecuta `java tools/Receiver.java` desde la raíz del repositorio y comprueba que el JDK es 11 o superior |
| La placa se reinicia al leer los sensores | Usa pines del ADC1 para los termistores (ver el [montaje](#21-montaje)) |
| Se quiere usar un router en vez de la red `ESPEPE` | Entorno `esp32dev_sta_sim`: copia `include/secrets.example.h` a `include/secrets.h` y rellena la red y la IP del PC |
