#!/usr/bin/env bash
# check_firmware.sh - Comprueba que TODO el firmware compila contra las cabeceras de ESP-IDF
# usando la toolchain xtensa-esp-elf que instala el Arduino IDE (esp32 core 3.3.x = ESP-IDF 5.5).
# No sustituye a "pio run" (que enlaza y usa ESP-IDF 5.3 de PlatformIO), pero valida cada fichero
# fuente con -Wall -Wextra frente a las APIs reales de esp_wifi, lwIP, NVS, esp_partition, FreeRTOS...
A="${ARDUINO15:-$LOCALAPPDATA/Arduino15}/packages/esp32"; A="$(cygpath -m "$A")"
L=$(ls -d "$A"/tools/esp32-libs/*/ | head -1); L="${L%/}"
CC=$(ls "$A"/tools/esp-x32/*/bin/xtensa-esp-elf-gcc.exe | head -1)
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMP="${TMPDIR:-/tmp}/stf_fwcheck"; mkdir -p "$TMP"
{ cat "$L/flags/c_flags"; echo; cat "$L/flags/defines"; echo
  sed "s|-iwithprefixbefore |-I$L/include/|g" "$L/flags/includes"; echo "-I$L/qio_qspi/include"; } | tr ' ' '\n' | grep -v '^$' > "$TMP/esp.rsp"
echo "Toolchain : $("$CC" --version | head -1)"
echo "ESP-IDF   : $(grep 'esp-idf:' "$L/versions.txt" | head -1)"
echo "Variante  : ${VARIANTE:-termistores reales, AP}"
echo "---------------------------------------------------------------"
EXTRA="${CFLAGS_EXTRA:-}"
fail=0; n=0
for f in "$ROOT"/src/*.c; do n=$((n+1))
  b=$(basename "$f")
  out=$("$CC" @"$TMP/esp.rsp" -I"$ROOT/include" $EXTRA -Wall -Wextra -Wno-unused-parameter -c "$f" -o "$TMP/${b%.c}.o" 2>&1)
  if [ $? -eq 0 ]; then
     w=$(echo "$out" | grep -c "warning:")
     printf "  OK   src/%-18s %6d bytes de codigo   %s\n" "$b" "$(stat -c %s "$TMP/${b%.c}.o")" "$([ "$w" -gt 0 ] && echo "($w aviso, ver abajo)")"
     [ -n "$out" ] && echo "$out" | grep "warning:" | sed 's/^/        /' | cut -c1-150
  else
     printf "  FALLO src/%s\n" "$b"; echo "$out" | head -20; fail=1
  fi
done
echo "---------------------------------------------------------------"
[ $fail -eq 0 ] && echo "RESULTADO: $n ficheros compilados sin errores" || echo "RESULTADO: hay errores"
exit $fail
