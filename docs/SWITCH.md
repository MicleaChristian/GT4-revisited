# Nintendo Switch

GT4 Revisited as Switch homebrew: `gt4r.nro`, built with devkitPro's devkitA64 and libnx. The
game's code is the same as on every other platform; this page lists what the Switch build does
differently and how it is built and tested.

## What differs

| | On the Switch |
| --- | --- |
| Drawing | SDL_GPU on deko3d, always ([The renderers](#the-renderers)); the engine's OpenGL ES 3.0 renderer on Mesa's nouveau driver only when deko3d does not start. |
| Window | Always the whole screen: 1280x720 handheld, the dock's resolution docked. |
| Defaults | For the frame rate: no anti-aliasing, dynamic resolution on, and the original's quality everywhere (car detail, reflections, the race models' own wheels); the menus' cars stay at the 3D resolution. Settings changes them. |
| Data folder | The folder the `.nro` is in (`config.ini`, saves, `gt4r.log`, `mods`, `music`). |
| Disc image | No file window: the first `.iso` or `.chd` in the data folder is opened. *Choose a disc image* looks through the folder again. `[game] disc` in `config.ini` names another. |
| Files to read | Where another platform opens a file window (a memory card image to import, a mod's `.zip`, a camera file), the newest fitting file in the data folder's `imports/` is taken. With none there, the page says where to put it. |
| Files to write | Go to the data folder's `exports/`. |
| Folders | A folder cannot be chosen (the save folder, a music folder): they stay in the data folder. Settings shows where each is. |
| Settings | Rows with nothing to do on the Switch are not there: window or full screen, VSync, the frame rate limit, the touch screen's controls, opening a folder or a log, copying the logs, updates, Discord. |
| Online races | Off: the home screen has no *Online battle*, and Arcade's Multi-LAN Race finds no network adaptor. |
| Touch screen | No on-screen controls: the Switch is driven with its controllers. |
| Update check | Off. |
| Video recording | Off (it runs another program). |
| Crash notes | An uncaught C++ error is written to the log; a fault is Atmosphère's crash report (`sdmc:/atmosphere/crash_reports/`). |

Not tried on a console: online races, wheels, 2 Player Battle with two controllers, Prologue,
discs other than `SCUS-97328` v2.00.

## The renderers

The game draws with the engine's main renderer, SDL_GPU, on
[deko3d](https://github.com/devkitPro/deko3d), devkitPro's graphics library for the Switch's GPU;
the 2D pages are SDL's GPU renderer on the same device. There is no choice: Settings has no
*3D renderer* row on the Switch, and `[video] gpu` is not read there (but `off`, the 2D pages
only).

The engine's OpenGL ES 3.0 renderer (`render/gpu_gles.*`, on Mesa's nouveau driver) is still in
the build: when deko3d does not start, the game says why in `gt4r.log` and draws with it.
Settings' *Graphics driver* row names the one in use.

Both sticks pressed in together show or hide the frame rate counter anywhere, a race included
(the same as Settings' *Frame rate counter* row, and kept as it is).

deko3d is not a renderer SDL has: `switch/sdl` adds it to devkitPro's port.

- `switch/sdl/src/gpu/deko3d/SDL_gpu_deko3d.c`: the SDL_GPU driver. Its first comment says how
  deko3d differs from the APIs SDL_GPU was shaped on and what the driver does about each. Not
  there: compute, storage textures and buffers, indirect draws (the game uses none).
  Released buffer memory waits three presented frames (or a tenth of a second) before another
  use: deko3d's fence is released by the 3D engine while a buffer copy runs on the copy engine,
  and a transfer buffer written again too early gave the copy another upload's bytes (the license
  test's staff drawn as spikes on the console; an emulator copies at once and never shows it).
  After a change to this file, build and install `<build folder>/_sdl/build` again and relink.
- `switch/sdl/sdl-switch.patch`: SDL's own files. A window made without `SDL_WINDOW_OPENGL` has
  no EGL surface (the console's one native window takes OpenGL ES's pictures or deko3d's, not
  both); the build has the driver; SDL's GPU 2D renderer
  takes deko3d's shaders.
- Shaders: deko3d takes DKSH modules, which devkitPro's `uam` makes from GLSL 4.60.
  `switch/compile_shaders.py` makes them all, and they are committed, so a build needs no `uam`:
  SDL's 2D renderer's (`switch/sdl/shaders`, SDL's HLSL written again in GLSL), and the engine's
  own sources (`switch/shaders/gt3r_dksh.cpp`), with Vulkan GLSL's `set` dropped: a uniform block
  or sampler is bound by its `binding` within its stage. Run it after a shader changes, the
  engine's included (a submodule update that touches `engine/gt3r/src/render/shaders`).
- `switch/dktest`: a test program of the driver alone. It draws into textures, reads them back
  and compares pixels (a clear, a triangle's place and facing, a texture's rows, a scissor,
  mipmaps, four samples a pixel resolved, the depth test, a blit, buffers written many times in
  one command buffer), writes `dktest.log` beside itself with a PASS or FAIL line a check, then
  shows the pictures through SDL's 2D renderer until **+** is pressed. `switch/dktest/build.sh
  [build folder]` makes `<build folder>/dktest/dktest.nro` after `switch/build.sh`.
- `GT4R_DEKO3D_DEBUG=1 switch/build.sh` links deko3d's checking build: a call deko3d refuses is
  written to the log (`deko3d: ...`) before the program stops, where the plain build stops with
  Atmosphère's crash report alone. For tests; it is slower.

deko3d runs on a console (a Switch at its stock clock: the owner reports 60 frames a second
nearly everywhere) and in Ryubing 1.4.0, where `dktest` passes and the game draws; Eden 0.2.1
closes at once on devkitPro's own deko3d example. An emulator does not check what the GPU takes:
a sample mask wider than 16 bits passed in Ryubing and stopped the console's queue at the first
frame (`GPU method error ... [b197:3ef]` in `gt4r.log` of the checking build).

## The code

- `cmake/Switch.cmake`: the build's Switch settings and the `.nro`.
- `switch/engine-switch.patch`: the engine submodule's changes (headers the Switch's C library
  lacks, no POSIX signals, the handheld defaults, deko3d's shaders for SDL_GPU). CMake puts it on `engine/gt3r` when it is
  not there; the submodule's commit stays the one this repository pins. When the submodule
  moves and the patch no longer applies, the configure step stops and says so.
- `src/gt4r/app/switch_platform.cpp`: `rename()` that replaces a file (the Switch's does not,
  and every save is written beside the old file and renamed over it); `chmod()` and `fchmod()`
  that do nothing (the Switch's fail, and the C++ library's file copy calls them: the save
  editor's backup); and two test aids.
- `#if defined(__SWITCH__)` elsewhere in `src/gt4r`: the window, the disc image, the file
  windows' stand-ins.

Two things to know when changing code for the Switch:

- **A detached thread cannot be made.** `std::thread::detach()` throws "Function not
  implemented". Joined threads and `std::async` work.
- **A path names its device.** `sdmc:/switch/gt4r/save.dat` is absolute; code that looks for a
  leading `/` or `C:` does not see that, and `std::filesystem::canonical` fails on it.

## Building

```bash
dkp-pacman -S switch-dev switch-mesa switch-libdrm_nouveau switch-zlib
```
```bash
switch/build.sh
```

`switch/build.sh [build folder]` builds SDL (devkitPro's `switch-sdl-3.4` branch at a pinned
commit with `switch/sdl` on it, into `<build folder>/_sdl`; again when `switch/sdl` changes),
then the game, and leaves `gt4r.nro` in the build folder (`build-switch` by default). Its
environment variables are listed at its top. deko3d comes with libnx (`switch-dev`).

On Windows, devkitPro's toolchain file wants the CMake of its own msys2. If that CMake does not
start, another one works with a copy of `$DEVKITPRO/cmake` in which the check at the top of
`dkp-initialize-path.cmake` is taken out:

```bash
DEVKITPRO=D:/devkitpro CMAKE="/c/Program Files/CMake/bin/cmake.exe" GT4R_GENERATOR="MSYS Makefiles" GT4R_TOOLCHAIN=<the copy>/Switch.cmake GT4R_CMAKE_ARGS="-DCMAKE_MAKE_PROGRAM=D:/devkitpro/msys2/usr/bin/make.exe" switch/build.sh
```

The port's own release number is `GT4R_SWITCH_VERSION` in `cmake/Switch.cmake`: the Homebrew
Menu shows it, and the game shows it after its version ("0.2.0-nx1.0").

`-DGT4R_SWITCH_THROW_TRACE=ON` (in `GT4R_CMAKE_ARGS`) makes a test build that logs where each
C++ exception is thrown from: the lines `throw <type>: self=... ra=...`. Subtract `self` less
the address of `__wrap___cxa_throw` in `gt4r.elf` from each address, then `addr2line`.

## Testing

**In an emulator.** The build runs in Eden (0.2.1 was used): put `gt4r.nro` in the emulated SD
card's `switch/gt4r/` and start it. An emulator starts homebrew with the SD card's top folder as
the working folder, so the data folder there is the card's top (`config.ini` with `[game] disc`
goes there).

**Scripted runs.** As on phones, `args.txt` in the data folder holds one argument a line, so the
checks of [PLAYING.md](PLAYING.md) "Scripted play" work on the Switch and in the emulator:

```
--keys
wait300,start,wait120,shot:title
--shot-frame
600
--shot
sdmc:/shot.png
```

**File calls.** With an empty file `nxprobe.on` in the data folder, the start logs what the
device's file calls do (`nxprobe:` lines: making folders, renaming over a file, listing a
folder).

**Logs.** `gt4r.log` in the data folder, the session before in `gt4r.prev.log`.
