#!/usr/bin/env bash
# Builds gt4r.nro for the Nintendo Switch (docs/SWITCH.md).
#
#   switch/build.sh [build folder, default build-switch]
#
# Needs devkitPro with devkitA64, libnx and the packages switch-mesa, switch-libdrm_nouveau and
# switch-zlib (dkp-pacman -S switch-dev switch-mesa switch-libdrm_nouveau switch-zlib), CMake and Git.
# SDL 3.4 for the Switch is not packaged: the script builds devkitPro's port of it once.
#
# Environment:
#   DEVKITPRO        devkitPro's folder (default /opt/devkitpro)
#   CMAKE            the cmake to run (default cmake)
#   GT4R_TOOLCHAIN   the toolchain file (default $DEVKITPRO/cmake/Switch.cmake)
#   GT4R_GENERATOR   the CMake generator (default "Unix Makefiles")
#   GT4R_CMAKE_ARGS  more arguments for both configure steps (SDL's and the game's)
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-build-switch}"
case "$build" in /*|?:*) ;; *) build="$root/$build" ;; esac
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
cmake="${CMAKE:-cmake}"
toolchain="${GT4R_TOOLCHAIN:-$DEVKITPRO/cmake/Switch.cmake}"
generator="${GT4R_GENERATOR:-Unix Makefiles}"
jobs="$(nproc 2>/dev/null || echo 4)"

# SDL: devkitPro's Switch port of SDL 3.4, at the commit this port was made with.
sdl_commit=c329016
sdl_src="$build/_sdl/src"
sdl_prefix="$build/_sdl/prefix"
if [ ! -f "$sdl_prefix/lib/libSDL3.a" ]; then
    if [ ! -d "$sdl_src/.git" ]; then
        mkdir -p "$build/_sdl"
        git clone --branch switch-sdl-3.4 https://github.com/devkitPro/SDL.git "$sdl_src"
    fi
    git -C "$sdl_src" checkout -q "$sdl_commit"
    # shellcheck disable=SC2086
    "$cmake" -S "$sdl_src" -B "$build/_sdl/build" -G "$generator" -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$sdl_prefix" -DSDL_STATIC=ON -DSDL_SHARED=OFF \
        -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF ${GT4R_CMAKE_ARGS:-}
    "$cmake" --build "$build/_sdl/build" -j "$jobs"
    "$cmake" --install "$build/_sdl/build"
fi

git -C "$root" submodule update --init
# shellcheck disable=SC2086
"$cmake" -S "$root" -B "$build" -G "$generator" -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$sdl_prefix" ${GT4R_CMAKE_ARGS:-}
"$cmake" --build "$build" -j "$jobs"
echo "Built $build/gt4r.nro"
