#!/usr/bin/env bash
# Builds dktest.nro, the test program of SDL_GPU's deko3d driver (dktest.c), against the SDL that
# switch/build.sh built.
#
#   switch/dktest/build.sh [the game's build folder, default build-switch]
#
# Environment: DEVKITPRO (default /opt/devkitpro).
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
build="${1:-build-switch}"
case "$build" in /*|?:*) ;; *) build="$root/$build" ;; esac
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
sdl="$build/_sdl/prefix"
out="$build/dktest"
[ -f "$sdl/lib/libSDL3.a" ] || { echo "No SDL in $sdl: run switch/build.sh first" >&2; exit 1; }
# (The deko3d the SDL there was built with: its checking build or not.)
deko=deko3d
grep -q "debug=1" "$build/_sdl/stamp" 2>/dev/null && deko=deko3dd
mkdir -p "$out"

arch="-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE"
# shellcheck disable=SC2086
"$DEVKITPRO/devkitA64/bin/aarch64-none-elf-gcc" $arch -O2 -g -Wall -D__SWITCH__ -ffunction-sections \
    -I"$sdl/include" -I"$DEVKITPRO/libnx/include" -I"$DEVKITPRO/portlibs/switch/include" \
    "$here/dktest.c" -o "$out/dktest.elf" \
    -specs="$DEVKITPRO/libnx/switch.specs" -L"$sdl/lib" -L"$DEVKITPRO/libnx/lib" -L"$DEVKITPRO/portlibs/switch/lib" \
    -Wl,--start-group -lSDL3 -lEGL -lGLESv2 -lglapi -ldrm_nouveau -l$deko -lnx -lstdc++ -lm -Wl,--end-group
"$DEVKITPRO/tools/bin/nacptool" --create "dktest" "GT4 Revisited contributors" "1" "$out/dktest.nacp"
"$DEVKITPRO/tools/bin/elf2nro" "$out/dktest.elf" "$out/dktest.nro" --nacp="$out/dktest.nacp"
echo "Built $out/dktest.nro"
