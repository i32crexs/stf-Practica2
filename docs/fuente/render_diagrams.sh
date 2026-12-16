#!/usr/bin/env bash
# Convierte los SVG de docs/fuente/diagrams en PNG (Chrome headless) en docs/fuente/img
CHROME="/c/Program Files/Google/Chrome/Application/chrome.exe"
D="$(cd "$(dirname "$0")" && pwd)"
PROFILE="${TMPDIR:-/tmp}/stf_chrome_diag"
mkdir -p "$D/img"
for f in "$D"/diagrams/*.svg; do
  n=$(basename "$f" .svg)
  w=$(grep -o 'width="[0-9]*"' "$f" | head -1 | grep -o '[0-9]*'); h=$(grep -o 'height="[0-9]*"' "$f" | head -1 | grep -o '[0-9]*')
  "$CHROME" --headless=new --disable-gpu --hide-scrollbars --no-first-run --user-data-dir="$PROFILE" \
    --force-device-scale-factor=2 --window-size=$w,$h \
    --screenshot="$(cygpath -w "$D/img/diag_$n.png")" "file:///$(cygpath -m "$f")" >/dev/null 2>&1
  echo "diag_$n.png ($w x $h)"
done
