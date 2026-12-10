# GT4 Revisited for Nintendo Switch

A Nintendo Switch homebrew port of [GT4 Revisited](https://github.com/matt-pulsipher/GT4-revisited),
the reimplementation of Gran Turismo 4 for modern platforms. It contains no game code, data or
assets: everything is read at runtime from your own disc image.

This is a fork. The game, its engine and nearly every line of code here are the work of the
GT4 Revisited and GT3 Revisited projects ([Credits](#credits)); this fork adds what the Switch
needs and nothing else. For Windows, macOS, Linux, Android, iOS and VR, use the original project.

It is not affiliated with or endorsed by Sony Interactive Entertainment, Polyphony Digital or
Nintendo.

## Status

**It runs on a real console.** The title, the menus including Gran Turismo mode, and races,
with saves written to the SD card. The frame rate drops at times in Gran Turismo mode's menus and
in some races; no measurements have been taken yet. What the game itself still does differently
from the original is the upstream project's list: [docs/PLAYING.md](docs/PLAYING.md) "Known
problems" and [docs/ROADMAP.md](docs/ROADMAP.md).

What is different on the Switch is in [docs/SWITCH.md](docs/SWITCH.md). In short:

- Drawing is OpenGL ES 3 on Mesa, or deko3d, the Switch's own homebrew graphics library:
  Settings, Video, *3D renderer* chooses, for the next start (the Switch has no Vulkan driver for
  homebrew).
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
3. Copy `gt4r.nro` and your disc image into that folder.
4. On the Switch, hold **R** while starting any installed game: the Homebrew Menu opens with
   the game's full memory. Start **GT4 Revisited** there.

The game opens the disc image in its folder by itself and starts as the console does.

Good to know:

- **Do not start it from the album.** The album gives homebrew too little memory, and the game
  closes.
- **A FAT32 SD card cannot hold a file over 4 GB**, and a Gran Turismo 4 `.iso` is larger. Use an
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

The result is `build-switch/gt4r.nro`. The script builds devkitPro's Switch port of SDL 3.4
(it is not packaged) with this fork's deko3d driver for SDL_GPU (`switch/sdl`), puts the
Switch's changes on the engine submodule
(`switch/engine-switch.patch`), then builds the game. [docs/SWITCH.md](docs/SWITCH.md) has the
details, the options and how to test a build in an emulator.

The other platforms build as upstream describes: [docs/BUILDING.md](docs/BUILDING.md).

## Documents

- [docs/SWITCH.md](docs/SWITCH.md): the Switch port: what differs, building, testing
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
- The Switch port itself: [MicleaChristian](https://github.com/MicleaChristian).

Gran Turismo is a trademark of Sony Interactive Entertainment Inc. You need your own copy of the
game.

## License

The code is released under the [MIT License](LICENSE), as GT4 Revisited's is. The engine and
the third-party components keep their own licenses:
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
