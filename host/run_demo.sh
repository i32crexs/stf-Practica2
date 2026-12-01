#!/usr/bin/env bash
# run_demo.sh - Escenarios de demostracion del sistema completo en el PC
# (receptor Java + simulador del ESP32 con el MISMO nucleo que el firmware).
# Genera las evidencias en docs/evidence/ (logs de consola y capturas del dashboard).
#
#   A) corte del enlace (inyectado desde el dashboard) + silencio half-open + recuperacion
#   B) corte de alimentacion del dispositivo con datos pendientes en flash + recuperacion
#
# Uso:  bash host/run_demo.sh [A] [B]     (sin argumentos ejecuta los dos)
# Requisitos: JDK 17, gcc (MinGW) y Google Chrome (solo para las capturas).
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
EV="$ROOT/docs/evidence"
SIM="$ROOT/host/sim_device.exe"
CHROME="/c/Program Files/Google/Chrome/Application/chrome.exe"
PROFILE="${TMPDIR:-/tmp}/stf_chrome_profile"
mkdir -p "$EV"

shot() {   # shot <fichero.png>
  "$CHROME" --headless=new --disable-gpu --hide-scrollbars --no-first-run \
     --user-data-dir="$PROFILE" --window-size=1240,1010 --virtual-time-budget=6000 \
     --screenshot="$(cygpath -w "$EV/$1")" http://localhost:8080/ >/dev/null 2>&1
}
start_receiver() { (cd "$ROOT" && java tools/Receiver.java --dir "$1" --no-color > "$2" 2>&1 &); sleep 3; }
stop_receiver()  { powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(cygpath -w "$ROOT/host/stop_receiver.ps1")" >/dev/null 2>&1; sleep 1; }

scenario_A() {
  echo "=== Escenario A: corte + silencio + recuperacion ==="
  rm -rf "$EV/A" && mkdir -p "$EV/A"
  start_receiver "$(cygpath -m "$EV/A/receiver_logs")" "$EV/A/receptor.log"
  ( cd "$EV/A" && "$SIM" --flash flash_sim.bin --reset-flash --period 500 --duration 105 > dispositivo.log 2>&1 ) &
  SIMPID=$!
  sleep 18;  shot dash_A1_online.png
  curl -s "http://localhost:8080/api/cut?s=25" >/dev/null
  sleep 17;  shot dash_A2_offline.png
  sleep 22;  shot dash_A3_recuperado.png
  curl -s "http://localhost:8080/api/mute?s=12" >/dev/null
  sleep 30;  shot dash_A4_final.png
  wait $SIMPID
  stop_receiver
}

scenario_B() {
  echo "=== Escenario B: corte de alimentacion con datos en flash ==="
  rm -rf "$EV/B" && mkdir -p "$EV/B"
  ( cd "$EV/B" && "$SIM" --flash flash_sim.bin --reset-flash --period 400 --crash-after 15 > dispositivo_1_hasta_el_corte.log 2>&1 )
  echo "dispositivo termino con codigo $? (3 = corte simulado)"
  start_receiver "$(cygpath -m "$EV/B/receiver_logs")" "$EV/B/receptor.log"
  ( cd "$EV/B" && "$SIM" --flash flash_sim.bin --period 400 --duration 25 > dispositivo_2_tras_reiniciar.log 2>&1 )
  shot dash_B_tras_reinicio.png
  stop_receiver
}

if [ $# -eq 0 ]; then set -- A B; fi
for s in "$@"; do "scenario_$s"; done
echo "=== fin ==="
