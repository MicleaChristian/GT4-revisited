# GT4 Revisited for Nintendo Switch: Gran Turismo 4 as native Switch homebrew


[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/W1A12BEHQ8)

**Play Gran Turismo 4 on a Nintendo Switch at 60 frames a second, without an emulator.** This is
a Nintendo Switch homebrew port (one `.nro` file, for Atmosphère's Homebrew Menu) of
[GT4 Revisited](https://github.com/matt-pulsipher/GT4-revisited), the native reimplementation of
Gran Turismo 4 (PlayStation 2) for modern platforms. It is not a PS2 emulator and not a
recompilation: the game's engine is written again and runs natively on the console. It contains
no game code, data or assets: everything is read at runtime from your own disc image.

This is a fork. The game, its engine and nearly every line of code here are the work of the
GT4 Revisited and GT3 Revisited projects ([Credits](#credits)); this fork adds what the Switch
needs and nothing else. For Windows, macOS, Linux, Android, iOS and VR, use the original project.

It is not affiliated with or endorsed by Sony Interactive Entertainment, Polyphony Digital or
Nintendo.

**Two builds, and you need only one:**

| You play | Download | SD card folder |
|---|---|---|
| Gran Turismo 4, unmodded (your retail disc) | **`gt4r.nro`** | `switch/gt4r/` |
| [Gran Turismo 4 Spec II](#gran-turismo-4-spec-ii) v1.08 | **`gt4specii.nro`** | `switch/gt4specii/` |

Both are in the [latest release](../../releases/latest). `gt4r.nro` is the same file as in the 1.1 release, with no
change. Keep both only if you play both, each in its own folder with its own disc image.

## Status

**It runs on a real console at 60 frames a second.** The title, the menus including Gran Turismo
mode, and races, with saves written to the SD card. Since version 1.1 the game draws with deko3d,
and on the console it was tried on (a Switch at its stock clock, no overclock, disc `SCUS-97328`
v2.00) the frame rate counter stays at 60 everywhere that was played; these are the counter's
readings, not a frame time log. What the game itself still does differently
from the original is the upstream project's list: [docs/PLAYING.md](docs/PLAYING.md) "Known
problems" and [docs/ROADMAP.md](docs/ROADMAP.md).

What is different on the Switch is in [docs/SWITCH.md](docs/SWITCH.md). In short:

- Drawing is deko3d, the Switch's own homebrew graphics library (the Switch has no Vulkan driver
  for homebrew); OpenGL ES 3 on Mesa takes over only when deko3d does not start.
- There are no file windows: files to bring in go in the `imports` folder, files the game writes
  out go to `exports`, and the disc image is found by itself.
- The defaults favor the frame rate: no anti-aliasing and the original's quality everywhere.
- Online races, update checks, video recording and the touch screen's controls are off.
- Wheels, two players and Prologue have not been tried.

## Installing

You need two things:

- **A Switch that runs homebrew** (Atmosphère with the Homebrew Menu).
- **An image of your own Gran Turismo 4 disc**, as an `.iso` or `.chd` file. This project does
  not provide one and never will.

Then:

1. Download `gt4r.nro` from the [latest release](../../releases/latest). It is the only file
   the port needs.
2. On the SD card, make the folder `switch/gt4r/`.
3. Copy `gt4r.nro` and your disc image into that folder. if your sd card is fat32 you can transfer the iso through DBI
4. On the Switch, hold **R** while starting any installed game: the Homebrew Menu opens with
   the game's full memory. Start **GT4 Revisited** there.

The game opens the disc image in its folder by itself and starts as the console does.

Good to know:

- **Do not start it from the album.** The album gives homebrew too little memory, and the game
  closes.
- **A FAT32 SD card cannot hold a file over 4 GB**, and a Gran Turismo 4 `.iso` is larger. Transfer the iso through dbi or use an
  exFAT card, or turn the image into a `.chd` on a computer
  (`chdman createdvd -i game.iso -o game.chd`, from MAME's tools), which is smaller and plays the
  same.
- **Saves, settings and the log** (`gt4r.log`) are kept in the same folder. A new version of
  `gt4r.nro` replaces the old one and keeps them.
- **The port's own menu** (settings, saved games, the save editor, the event creator, mods):
  press **−** on the game's title screen or on Gran Turismo mode's map.
- **Files to bring in** (a PS2 memory card image, a mod's `.zip`) go in the folder's `imports/`;
  files the game writes out for you go to `exports/`.
- **If it does not start**, read `gt4r.log` in the folder: its last lines say why.

Discs the original project lists as tested: Gran Turismo 4 `SCUS-97328` v1.01 and v2.00,
`SCES-51719` v1.00, `SCPS-17001` v1.05, `SCKA-30001` v1.00, `SCCS-60002` v1.00, `SCAJ-30007`
v1.01, and Gran Turismo 4 Prologue `SCPS-15055` v1.01 and `SCAJ-20066` v1.00. On the Switch only
`SCUS-97328` v2.00 has been run.

## Gran Turismo 4 Spec II

[Gran Turismo 4 Spec II](https://www.theadmiester.co.uk/specii/) is TheAdmiester's community mod of Gran
Turismo 4. It is built on the GT4 Online Public Beta (`SCUS-97436`) and adds cars, events, a reworked
Gran Turismo mode, re-recorded engine and exhaust sounds and many car data fixes. You make the Spec II
image yourself by patching your own copy, as its site explains; this project contains none of its files.

**`gt4specii.nro`** plays a Spec II v1.08 image:

1. Download `gt4specii.nro` from the [latest release](../../releases/latest).
2. On the SD card, make the folder `switch/gt4specii/`.
3. Copy `gt4specii.nro` and your Spec II image into that folder.
4. Hold **R** while starting any installed game and start **GT4 Revisited Spec II** in the Homebrew
   Menu.

Its saves, settings and log stay in `switch/gt4specii/`, apart from the retail game's. What works:
Spec II's own menus, Gran Turismo mode and arcade, its 744 cars and their data, its events, its sounds,
the race display, and its extra cameras (switch them on in Spec II's settings page in Gran Turismo
mode, then cycle the views in a race). Not yet: Spec II's gauge style, transmission volume and trigger
sensitivity settings, any change Spec II made to the physics code itself, and online (which Spec II
disables too). Known issue: the HOME and power buttons do not respond while the game runs.

How it was done and what is left: [docs/SPEC2.md](docs/SPEC2.md); what to test:
[docs/SPEC2-TESTING.md](docs/SPEC2-TESTING.md).

## Building

With [devkitPro](https://devkitpro.org/wiki/Getting_Started) installed (devkitA64, libnx), CMake
and Git:

```bash
dkp-pacman -S switch-dev switch-mesa switch-libdrm_nouveau switch-zlib
```
```bash
git clone --recurse-submodules <this repository>
```
```bash
switch/build.sh
```

The result is `build-switch/gt4r.nro`. The Spec II build is the same program under another name and
title: configure with `-DGT4R_SWITCH_TITLE="GT4 Revisited Spec II" -DGT4R_SWITCH_NRO=gt4specii` (it
then makes `gt4specii.nro`). The script builds devkitPro's Switch port of SDL 3.4
(it is not packaged) with this fork's deko3d driver for SDL_GPU (`switch/sdl`), puts the
Switch's changes on the engine submodule
(`switch/engine-switch.patch`), then builds the game. [docs/SWITCH.md](docs/SWITCH.md) has the
details, the options and how to test a build in an emulator.

The other platforms build as upstream describes: [docs/BUILDING.md](docs/BUILDING.md).

## Documents

- [docs/SWITCH.md](docs/SWITCH.md): the Switch port: what differs, building, testing
- [docs/SPEC2.md](docs/SPEC2.md): Gran Turismo 4 Spec II: the study, what was mapped, what is left
- [docs/PLAYING.md](docs/PLAYING.md): starting, controls, what works, known problems
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): how the game sits on the shared engine
- [docs/FORMATS.md](docs/FORMATS.md): the disc's layout and file formats
- [docs/ROADMAP.md](docs/ROADMAP.md): what is done and what comes next upstream

## Credits

- **[GT4 Revisited](https://github.com/matt-pulsipher/GT4-revisited)** by Matthew Pulsipher and its
  contributors: the whole game. This fork follows its `master` branch.
- **[GT3 Revisited](https://github.com/matt-pulsipher/GT3-revisited)** by the same author and
  contributors: the engine underneath (the `engine/gt3r` submodule), including the two
  renderers this port draws with (SDL_GPU's and the OpenGL ES one).
- **[GT3 Revisited for Switch](https://github.com/tomplayer07/GT3-revisited-switch)** by
  tomplayer07: the first Switch port of that engine, which showed it could be done and where
  the Switch's C library and file system differ.
- **[devkitPro](https://devkitpro.org/)**: devkitA64, libnx, [deko3d](https://github.com/devkitPro/deko3d)
  with its shader compiler `uam`, and the
  [Switch port of SDL](https://github.com/devkitPro/SDL/tree/switch-sdl-3.4).
- **[SDL](https://libsdl.org/)**, **[Mesa](https://mesa3d.org/)** (the nouveau driver),
  libchdr, zlib and Speex: [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
- **[Gran Turismo 4 Spec II](https://www.theadmiester.co.uk/specii/)** by TheAdmiester and its
  contributors ([its scripts](https://github.com/TheAdmiester/OpenAdhoc-GT4SpecII)), with Nenkai's
  GT4FS, GTAdhocToolchain and OpenAdhoc and ermaccer's PS2PluginInjector: the mod `gt4specii.nro`
  plays. None of its files are in this project.
- The Switch port itself: [MicleaChristian](https://github.com/MicleaChristian).

Gran Turismo is a trademark of Sony Interactive Entertainment Inc. You need your own copy of the
game.

## License

The code is released under the [MIT License](LICENSE), as GT4 Revisited's is. The engine and
the third-party components keep their own licenses:
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
