#!/bin/bash
# Tests the signal processing, builds Finalcat Router for Windows (64-bit) and its installer.
# Runs on Linux, or on Windows in WSL. Debian/Ubuntu packages: gcc g++-mingw-w64-x86-64 nsis
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION=1.2.1
OUT=dist/windows
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$OUT"

echo "== Tests"
for t in dsp:Sources/Engine/fc_dsp.c meter:Sources/Engine/fc_meter.c metro:Sources/Engine/fc_metro.c bridge:windows/src/bridge.c; do
    name=${t%%:*}
    ${CC:-cc} -O2 -Wall -Wextra -D_GNU_SOURCE "Tests/${name}_test.c" "${t#*:}" -lm -o "$WORK/${name}_test"
    "$WORK/${name}_test" > "$WORK/$name.log" || { cat "$WORK/$name.log"; exit 1; }
    tail -1 "$WORK/$name.log"
done

echo "== App"
P=x86_64-w64-mingw32
FLAGS="-O2 -Wall -Wextra -ffunction-sections -fdata-sections -DUNICODE -D_UNICODE -D_USE_MATH_DEFINES -D__USE_MINGW_ANSI_STDIO=0
       -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DNTDDI_VERSION=0x0A00000B"
OBJ=()
for f in Sources/Engine/fc_dsp.c Sources/Engine/fc_meter.c Sources/Engine/fc_metro.c windows/src/{bridge,engine,vst}.c; do
    o="$WORK/$(basename "$f" .c).o"
    $P-gcc -std=gnu17 $FLAGS -c "$f" -o "$o"
    OBJ+=("$o")
done
for f in windows/src/{model,ui}.cpp; do
    o="$WORK/$(basename "$f" .cpp).o"
    $P-g++ -std=gnu++20 $FLAGS -fno-exceptions -fno-rtti -DVERSION_TEXT="\"$VERSION\"" -c "$f" -o "$o"
    OBJ+=("$o")
done
$P-windres -I windows/src -DVERSION_COMMAS="${VERSION//./,},0" -DVERSION_TEXT="\\\"$VERSION\\\"" windows/src/app.rc -o "$WORK/res.o"
$P-g++ -municode -mwindows -static -s -Wl,--gc-sections,--dynamicbase,--nxcompat,--high-entropy-va "${OBJ[@]}" "$WORK/res.o" -o "$OUT/Finalcat Router.exe" \
    -ld2d1 -ldwrite -ldwmapi -lwindowscodecs -lcomctl32 -lshlwapi -lole32 -loleaut32 -luuid -lksuser -lavrt -lshell32 -ladvapi32
ls -l "$OUT/Finalcat Router.exe"

if command -v makensis > /dev/null; then
    echo "== Installer"
    makensis -V2 -DVERSION="$VERSION" -DOUT="$PWD/$OUT" windows/installer/installer.nsi
    ls -l "$OUT"/*Setup*.exe
else
    echo "makensis not found: no installer"
fi
