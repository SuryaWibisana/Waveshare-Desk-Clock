#!/bin/bash
# Builds the emulator. Usage: emulator/build.sh <lvgl dir> [native]
#   with emcc on PATH -> emulator/out/emu.js + emu.wasm (+ index.html)
#   "native"          -> emulator/out/emu_native (quick compile check with gcc)
set -e
cd "$(dirname "$0")"
L=$(cd "$1" && pwd)
M=../main
mkdir -p out
python3 gen_defaults.py $M/settings.c out/defaults.c
VER=$(grep -oP 'PROJECT_VER "\K[^"]+' ../CMakeLists.txt)
LV_SRC=$(find "$L/src" -name '*.c' | grep -v -E '/(drivers|others/vg_lite|draw/(nxp|renesas|sdl|vg_lite|opengles|dma2d|nema_gfx|espressif))/')
APP="web_main.c emu_sound.c stubs.c out/defaults.c $M/ui.c $M/worldtime.c $M/weather_icons.c $M/font_big_104.c"
FLAGS="-O2 -w -DLV_CONF_INCLUDE_SIMPLE -DEMU_VERSION=\"$VER\" -include faketime.h -Istub -I. -I$M -I$L -I$L/src"
if [ "$2" = native ]; then
    gcc $FLAGS $APP $LV_SRC -lm -o out/emu_native
    ./out/emu_native
else
    emcc $FLAGS $APP $LV_SRC -lm -o out/emu.js \
        -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=33554432 \
        -sEXPORTED_FUNCTIONS=_main,_emu_fb,_emu_touch,_emu_button,_emu_set,_emu_pwr_hold,_emu_bri,_emu_alarm_cycle \
        -sEXPORTED_RUNTIME_METHODS=HEAPU16,HEAP32,UTF8ToString
    cp index.html out/
    cp $M/assets/voice.pcm out/
fi
