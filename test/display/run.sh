#!/usr/bin/env bash
# Draws every screen of the CYD firmware on an emulated panel and checks the
# result. See README.md in this folder.
#
#   test/display/run.sh [path/to/TFT_eSPI]
#
# Without an argument it uses the copy PlatformIO downloaded for the build
# (.pio/libdeps/cyd/TFT_eSPI; `pio pkg install -e cyd` fetches it).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
TFT="${1:-$ROOT/.pio/libdeps/cyd/TFT_eSPI}"
STEPS="${FUZZ_STEPS:-2000}"
CXX="${CXX:-g++}"

if [ ! -f "$TFT/TFT_eSPI.cpp" ]; then
  echo "TFT_eSPI not found in $TFT" >&2
  echo "Run 'pio pkg install -e cyd' first, or pass the path of a TFT_eSPI checkout." >&2
  exit 2
fi

OUT="$HERE/build"
rm -rf "$OUT"
mkdir -p "$OUT/frames"

# the panel configuration comes from platformio.ini, the display code from main.cpp
FLAGS="$(python3 "$HERE/extract.py" --flags "$ROOT/platformio.ini")"
python3 "$HERE/extract.py" "$ROOT/main.cpp" "$OUT/ui.inc"

$CXX -std=gnu++17 -O1 -w $FLAGS -I"$HERE/host" -I"$TFT" -c "$TFT/TFT_eSPI.cpp" -o "$OUT/TFT_eSPI.o"
$CXX -std=gnu++17 -O1 -Wall -Wno-cpp -Wno-unused-function -Wno-unused-variable $FLAGS \
  -I"$HERE/host" -I"$TFT" -I"$OUT" \
  "$HERE/driver.cpp" "$HERE/host/host.cpp" "$OUT/TFT_eSPI.o" -o "$OUT/driver"

status=0
"$OUT/driver" "$OUT/frames" --fuzz "$STEPS" 1 --fuzz "$STEPS" 2 --fuzz "$STEPS" 3 || status=$?
python3 "$HERE/check.py" "$OUT/frames" "$OUT/screens" || status=$?

if [ "$status" -eq 0 ]; then
  echo "Display test passed. Screens: $OUT/screens"
else
  echo "Display test FAILED." >&2
fi
exit "$status"
