# Gran Turismo 4 Spec II: study and staged plan

Status 2026-12-11: study done, stage 1 in the code (not yet run on a console), stages 2 to 6 waiting for the owner's
go-ahead. The player supplies their own Spec II disc image; nothing from it is distributed.

## What Spec II is

Spec II is a community mod by TheAdmiester and others, distributed as an xDelta patch over the NTSC GT4 Online Public
Beta. Its site is https://www.theadmiester.co.uk/specii/, and its script sources are at
https://github.com/TheAdmiester/OpenAdhoc-GT4SpecII. The recompilation project's study
(`D:\gt4sr\docs\SPEC2-STUDY.md`, v1.10) has the identity facts. The owner's image is **v1.08**:

| | v1.08 (owner's image) | v1.10 (recompilation study) |
|---|---|---|
| Image size | 3,681,452,032 bytes | 3,683,418,112 bytes |
| `GT4.VOL` files | 26,874 | 26,891 |
| `.plugin` segment | 0x24C0 bytes at 0x68A480 | 0x2CCC bytes |
| Boot ELF SHA-256 | `0c9db7c5…f0b3b4` | n/a |
| GT4R digest (`DiscInfo::digest`) | `ebc5ab4cbc603ddd` | n/a (shows "a modified copy") |

## 1. The disc through GT4R's disc code

The disc was read with a port of `disc.cpp` and `archive_index.cpp` (scratch Python, same logic):

- The ISO 9660 root holds `SYSTEM.CNF` (`BOOT2 = cdrom0:\SCUS_974.36;1`, `VER = 1.00`, `VMODE = NTSC`), `SCUS_974.36`
  (a plain ELF, 6,518,884 bytes), `DNAS310.IMG`, the `IRX`, `NET` and `EPSON` folders, and `GT4.VOL`. There is **no
  `CORE.GT4`**.
- `GT4.VOL` (3,433,562,112 bytes) has the same layout GT4R already reads. The front table is header 2/2. The paged index
  sits at +0x115B800 with header 1/3, 582 pages, 347 folders and 26,874 files. `ArchiveIndex::read` lists it unchanged.
- The only refusal was `disc.cpp`: with no `CORE.GT4` it threw "This is not a Gran Turismo 4 disc image".
  `read_program()` and `program_image()` also needed `CORE.GT4`.
- The serial gives region `us`, language `US` and the memory card product `BASCUS-97436`, so Spec II saves go in their own
  folder, apart from the retail saves.
- The ELF has `.text` at 0x100000 (0x55FBBC bytes), `.data` at 0x65FC00, `.bss` of 8 MB, and a `.plugin` segment at
  0x68A480 that lies inside `.data`'s file range. `.plugin_note` reads "PS2PLUGININJECTOR". One `jal` at 0x1001E8 enters
  the plugin at 0x68A760. Build strings: "ReleaseVersion 2.10.200605300000", "GT4O-1.0", "GT4_PREMIUM_US2560".

## 2. What Spec II changes (v1.08 disc)

| Area | On the disc | In the program |
|---|---|---|
| Cars, spec database | `specdb/GT4_PREMIUM_US2560` only (53 tables, the same names GT4R reads, plus `ARCADEINFO_TUNED` and `CAR_VARIATION_german`). `CARS` holds 744 files, `RACES` 774. `car/menu` holds 816 models, `car/lod` 1,628. | `specdb/` + `GT4_PREMIUM_US2560` |
| Menus | 620 `.adc` files: 565 are **Adhoc v7**, 50 are v5 (leftovers), 5 are older. Scripts are built with OpenAdhoc from `projects/gt4o_us`. 37 `.mproject` layouts. | v7 instruction classes: v5's 37 plus `AttributeEval`, `SourceFile` and `VariableEval`. Projects load by name through `/projects/%s/%s`. |
| GT mode, arcade, events | `projects/gtmode` (819 files), `arcade` (698), `quick-*` (11 projects), `labomode`, `event`, `ranking`, and `specii` (data scripts: engine names, AWD swap list, special paints, Event Synthesizer courses, discounts, maker wheels, car categories). `config/config-*.adc` holds about 40 start configs. | `MGame.getConfigScriptFile` and many natives v5 does not have |
| Sounds | `carsound/engine`, `normal0..3`, `turbo0..3` (v2.00's `sound/` tree, same numbering) plus **`exh0..3`** (about 1,083 to 1,104 files each). `sound_gt/sound` holds effect banks (`se.inf`, not `gt4se.inf`). `sound_gt/spu/us` holds menu sequences. `sound_gt/ads` holds v2.00's race music. | `carsound`, `/sound_gt/...` |
| Physics | Mostly data: weight, balance, gears, grip, yaw and redline fixes in the spec database. Tyre defaults also change: road cars start on Road tyres, and rally cars get dirt and snow tyres. | Unknown code patches. The recompilation study counted about 27 patched text words in v1.10. No unmodified beta ELF exists to diff against. |
| Plugin | n/a | Camera toggles (bonnet, interior, raised, roof, GT3 chase), trigger sensitivity, gauge mode (analog/digital), transmission sound volume (`ProcessTransmissionMT`), and a lap count override. They register as an Adhoc module (`MMyModule`). |
| Online | `projects/online`, `network`, `NET/`, `DNAS310.IMG` | Disabled by Spec II itself |

## 3. Where each change lands in GT4R

| Change | GT4R code |
|---|---|
| Disc identity and program | `src/gt4r/disc/disc.cpp` (stage 1, done) |
| Program tables | `sim::Program` serves GT4R's own v1.01 tables for any GT4 program. The disc's ELF is only checked and logged. Pattern searches in `menu/program_tables.cpp`, `audio/race_tables.h`, `race/race_display.cpp` and `race/dive_camera.cpp` fall back when nothing is found. |
| Spec database | `formats/db/specdb.cpp` takes the first `specdb/` folder, which works as is. Row layouts need checking per table: GT4O may have changed widths. |
| Car sound | `audio/car_sound.cpp`: `sound/engine/%05d` and `sound/<variant>/`, where `variant_name` covers only `normal`/`turbo`. Exhaust sets mean a new variant plus a choice (the specdb `MUFFLER` part, per Spec II's scripts). |
| Sound library | `audio/sound_library.cpp`: `sound/gt4se.inf`, `sound/*.ins`, `music/<r>/`, `bgm/<r>/` |
| Menus | `script/adc.cpp` (gate at `version != 5`; the opcode enum is alphabetical, so v7's three new classes renumber everything after them). `script/vm.cpp` runs the code. `menu/runtime.cpp` boots `projects/GT4Application`. Natives are in `menu/game_natives.cpp`, `race_natives.cpp`, `widget_classes.cpp` and `stand_ins.cpp`. |
| GT mode, events | The disc projects run through `app/screen_menu_viewer.cpp` and `Runtime::start_project`. GT4R's native hub screens (`app/screen_*.cpp`) name projects such as `boot`, `arcade` and `gtmode`. |
| Physics | `sim/car_spec.cpp`, `convert.cpp` and `equipment.cpp` from the specdb. Global constants come from `sim::Program`, at v1.01 addresses. |
| Plugin features | Camera views: `race/` cameras. Gauges: `race/race_display.cpp` and `app/race_hud.cpp`. Trigger sensitivity: `input/`. Lap override: `sim/race_rules.cpp`. |

## 4. Stages

Each stage builds with `switch/build.sh` and is checked against retail v1.01 and v2.00 behaviour, which stays unchanged.
Every Spec II path is gated on `DiscInfo::spec2`.

1. **The disc opens and the native flow runs on Spec II data (done in code).**
   - `Disc::open` accepts a disc with no `CORE.GT4` when `SYSTEM.CNF` boots a plain ELF. The ELF's loaded segments become
     the program image (`elf_image`), and its bytes go into the digest.
   - Spec II is listed in `kKnownDiscs` with v1.08's digest. Releases may be listed more than once.
   - The sound folders are aliased to the retail paths: `carsound/` to `sound/`, `sound_gt/sound/` to `sound/`
     (`se.inf` to `gt4se.inf`), `sound_gt/spu/` to `music/`, `sound_gt/ads/` to `bgm/us/`.
   - The v7 main script does not parse yet, so the runtime's fallback world starts and the native screens run: hub,
     quick race, car picker, database.
   - Test: open the disc, then run a quick race with a Spec II car and hear its engine. Saves go to `BASCUS-97436`.
2. **Spec database and cars (done in code, 2026-12-11).** Measured against v2.00's `GT4_US2560`:
   - Row size and table id are the same in every table.
   - Rows that differ for the same label differ in two ways:
     - String indices into Spec II's rebuilt `UnistrDB` (the same strings). These are ENGINE +0..+0x14 and COURSE
       +0..+0xC.
     - Spec II's own tuning: GENERIC_CAR, CHASSIS, GEAR, DRIVETRAIN, ENGINE (the engine sound id at +0x18 for 637
       cars), FRONTTIRE +56/57, DEFAULT_PARTS (the default tyres), and RACE (the events).
   - GT4R's readers therefore take Spec II's physics data as it is.
   - There are 744 cars against 722, with 22 new: the Vauxhall range, Altezzas, Hyundais, Mini Cooper 1.3i, MX-5 (NC),
     Peugeot 206 WRC and 905, GT-ONE, ESSO Supra, IS200 GT-1, Primera 2.0Te, and FPV GT without stripes. None are
     removed. Every new car has its `car/menu` and `car/lod` files.
   - All 234 engine sound ids have a file.
   - COURSE gains 4 rows. Only `tt_valencia` has a course file, and the pickers already skip the other three.
   - Code changes:
     - `db::paint_model`: Spec II's `fpv_0003` paint label has no `_<n>` suffix, so a suffix longer than two characters
       now counts as part of the model name.
     - The name tables fall back to American when the language's own is missing. Spec II has only American, German and
       Japanese.
     - `short_name_no_year` accepts `'` as the year mark. Spec II writes `'04` where v2.00 writes a backtick.
   - Left for stages 4 and 5, because they are v7 script data: engine names (`projects/specii/engineinfo.adc`), AWD swap,
     special paints, and the dealer and arcade car lists (`projects/*/US_carlist.adc`).

   The original plan for this stage:
   - Check every table GT4R reads against the GT4O layouts (row widths, column order). Fix the readers behind a per-build
     layout.
   - Show the full car list: new cars, engine names (`projects/specii/engineinfo.adc`), AWD swap and special paints.
   - Check Spec II's physics data in a race: weights, gears, tyre defaults.
   - Test: a tool dump of every car's spec on PC (`gt4tool`) compared with Spec II's own values, then races with
     changed cars.
3. **Sounds (done in code, 2026-12-11).** Read from the v1.08 program:
   - The car sound paths are retail's: `"%s/engine/%05d"` and `"%s/%s/%05d"`, built at 0x2731F8.
   - The variant comes from the retail name table (`normal0..3`, `turbo0..3` at 0x662D68). The id is ENGINE +0x18
     (0x304E68), and the variant is MUFFLER +6, plus 4 with a turbine kit (0x304E98). That is exactly GT4R's
     `car_sound.cpp`.
   - **Correction (console, 2026-12-11): the `exh0..3` sets are Spec II's exhaust sound.** 492 of its 689 cars as sold
     have their exhaust file only in `exh<muffler>/<id>` (its own recordings, ids such as 60012); the other 197 have
     v2.00's normal/turbo file there too. How the program reaches them was not read: no "exh" string is in the ELF.
     GT4R now takes `sound/exh<muffler>/<id>` when the disc has it (`CarSound::load`). Without it, the chase view
     (exhaust-heavy) was near silent for those cars.
   - Spec II's sound changes reach GT4R through its data: new engine ids (637 cars) and new files in `carsound/`.
   - Its own effect banks are `gt4race.ins`, `gt4race2.ins`, `gt4count.ins`, `roadnoiz.es`, `sdvol.dat` and the menu
     `*.ins`.
   - The program reads `se.inf`, which is the `gt4se.inf` layout: 81 effects against 73, regrouped across the banks.
     GT4R finds effects by name.
   - New effects: `in_car_l`/`in_car_r` (replacing `in_car`), `shift_change`, `on_skill_motorcycle`, `count2_*`,
     `chime2`/`chime3`, `reach`.
   - Code changes:
     - Fixed the music alias from stage 1: `sound_gt/ads/` maps to `bgm/`, because the files are in `us/` below it.
     - The cabin rush plays `in_car_l` and `in_car_r` on their own sides.
     - `shift_change` plays once as a shift starts (clutch state 3), at the engine, at the gear whine's gain. This is
       our choice: Spec II's own trigger is in the plugin (`ProcessTransmissionMT`, `setTransmissionVolume`) and has not
       been read yet (stage 6).

   The original plan for this stage:
   - Add the `exh0..3` variants to `car_sound.cpp` and choose by the car's muffler, as Spec II's scripts do.
   - Use the new engine samples, the transmission whine and the tyre skid effects.
   - Test: A/B against PCSX2 recordings of the same car and muffler.
4. **Adhoc v7 (started 2026-12-11, after the console said "the game could not start: layout: a list's count does not
   match its items").**
   - Layouts: 6 of Spec II's `.mproject` files declare list counts that do not match their items: `boot`, `arcade`,
     `gtmode`, `option`, `setting` and `quick-license`. Retail has none. A mismatch is now logged, and the items as
     written count.
   - Bytecode v7, measured on all 565 files (all parse; retail's 488 v5 files parse unchanged). The opcode numbers are
     v5's 0 to 36, plus:
     - `ATTRIBUTE_PUSH` carries a name list (always one name).
     - 37 `ATTRIBUTE_EVAL` carries a name list. It is usually one name; a path such as `RaceType::car` takes the last
       name.
     - 38 `VARIABLE_EVAL` carries a name list and a slot.
     - 39 `SOURCE_FILE` carries a name.
     - The `*_EVAL` ops run as push followed by `EVAL`. `SOURCE_FILE` does nothing.
   - v7 methods read `self` as a variable (74 uses). It is now bound to the frame's object.
   - Next: run it on the console, and read the stand-in count and the errors in `gt4r.log`.
   - Console fixes found since then:
     - Name entry indexes arrays with digit strings.
     - A missing name on a script module gives nil (`DiscountData`).
     - The race HUD tables are at Spec II's addresses, with its display members translated (`race_display.cpp`).
     - Layouts use GT4 Online's packing names, translated to the retail ones in `layout.cpp`
       (`adopt_online_packing`). The mapping was measured by pairing widgets across the two discs: `packable` is
       `packing`; the geometry size is the minimum; `pack_type` 1 is expand and 4 is expand + fill; `pack_side` 3 is
       `pack_reverse`; `inner_pad_*` is `pad_*`; `pack_children 0` places no children.
     - `pack_pad_*` and `pack_allocate_h` are not translated yet (no retail twin was found).
     - Buying cars: `[res, debug_free] = BuyCarDialog.open(...)` receives one value, not a list. `LIST_ASSIGN` of a
       non-list value now fills the first name.
     - Added `car.getCurrentPowerUnitPS` and the string methods `beginWith` / `endWith`.
   - Race sound tables (`audio/race_tables.cpp`). On Spec II neither the views' gains nor the sound parameter block were
     found, so GT4R fell back to flat gains of 1. The engine played at about a sixth of its level, and the wind and
     cabin had no parameters. GT4 Online's layouts:
     - The gains (0x663800) use 22 of 24 columns. Columns 0 to 16 are v1.01's; columns 17 to 21 are its own new sounds.
     - The block after the 12 tyre curve records adds bytes: two after +0x05, one after v1.01's +0x14, and twenty
       after its +0x1B. v1.01's bytes are read from their shifted places.
     - The microphones and the afterfire table are unchanged.
   - Names Spec II's scripts use that neither v2.00's scripts nor GT4R know (2026-12-11): 157 in all, most of them
     online (online, network, message, quick-online; Spec II disables online). The others that matter:
     - The plugin's `toggleBonnetCam`, `toggleInteriorCam`, `toggleGT3Cam`, `toggleRoofCam`, `toggleGaugeMode`,
       `toggleTriggerSensitivity` and `setTransmissionVolume` (boot's options; stage 6).
     - gtmode's `withdrawnGT4`, `Label`, `image`, `localized_text_page`, `used_header`.
     - `MSystem::GetProductCode` and `MSystem::CanSave`.
     - arcade's `copyFromUSB` and `getReplayInfoFromUSB`.
     - Each of these is a stand-in until implemented. The list comes from a scan of the disassembled scripts (scratch
       tools, not in the repo).

   The original plan for this stage:
   - Parse v7: a per-version opcode table taken from the ELF's class registry, plus the new ops (`AttributeEval`,
     `VariableEval`, `SourceFile`) and `self`/default parameters.
   - Boot `GT4Application`, `config-*` and `boot` on Spec II.
   - Count the stand-ins per project, which gives the list of missing natives.
   - Test: the Spec II boot and top menu draw. Retail v5 scripts run unchanged under the per-version table.
5. **GT mode, arcade and events.**
   - Implement the v7 natives that `gtmode`, `arcade`, `quick-*`, `event` and `labomode` call, guided by Spec II's
     public sources.
   - Then add the Event Synthesizer, track and prize randomizers, missions 35 to 40, GT Auto repaints and wheels,
     Quick Menu, and race length.
   - Wire the GT4R hub to the Spec II projects.
   - Test: a new GT mode save, a license test, a championship, an arcade race and a synthesized event.
6. **Physics and plugin features.**
   - Find the code patches: compare the ELF's physics routines with v1.01's by pattern, plus `.plugin`'s writes.
   - Port the patches into `sim` behind `spec2`.
   - Then add the plugin's features natively: extra cameras, analog/digital gauges, the global assist override, R3
     shifting, trigger scaling, the lap override.
   - Test: lap times against PCSX2 on fixed cars and tracks.

Stages 4 and 5 are the largest by far. Stages 2 and 3 do not depend on them and can come first.

## Risks

- No unmodified GT4O beta ELF: the code patches can only be found by comparing routines with retail.
- GT4R's tables come from v1.01. Where GT4O's program uses other constants, GT4R uses retail's until stage 6.
- v1.10 has a different digest. It opens and shows as "a modified copy". Add its digest when an image is at hand.
- Spec II's authors should be credited, and asked before any public release that names Spec II support.

## Mapping status (2026-12-11, end of day)

Done and checked on the console by the owner:
- the disc;
- the saves;
- the database and cars;
- name entry;
- the save editor;
- license golds and rewards;
- buying new and used cars;
- the race HUD;
- the race sound tables;
- exhaust from `exh0..3`.

Done in code, not yet checked on the console:
- **Plugin settings natives.** `game.toggleBonnetCam/InteriorCam/GT3Cam/RoofCam`, `toggleGaugeMode`,
  `setTransmissionVolume` and `toggleTriggerSensitivity` keep their values in the options (`spec2_*`, saved with
  them).
- **Spec II's cameras.** The four cams join the view cycle when they are on, as built-in custom cameras:
  - bonnet: the hood mount;
  - interior: the driver's seat, car hidden, with mirror;
  - GT3: the custom camera's default chase;
  - roof: the roof mount.

  Their exact places are ours; Spec II's plugin was not read.
- **Other natives.** `game.withdrawnGT4`, `MSystem.GetProductCode` (the serial from the card product) and
  `MSystem.CanSave` (1).
- **Layouts.** `pack_pad_*` (room around a child in line boxes, `packing.cpp`) and `pack_allocate_h` (as
  `pack_allocate_y`).

Fixed after the owner's console run of 1.0 (2026-12-12), checked in Ryubing:
- **Sizes set by scripts were undone every picture.** Our minimum for GT4 Online's layouts is the layout's size
  (`adopt_online_packing`), and the boxes gave each packed widget that size again. Seen as: the arcade's makers' page with
  large logos and no scrolling, and Options not reaching Miscellaneous and Spec II. The minimum now follows a size set
  outside the boxes' own placing (`online_minimum`, `LiveWidget::set_property`).
- **Skinned models.** Spec II's `.mdl` files hold skin blocks as a DMA tag with VIF unpacks (`read_skin_block`). Read as
  retail's layout they gave garbage: the GT Auto mechanic and his shadow drew as shards over the car.
- **Course movies.** The disc has `category`, `maker_game`, `opening_us` and `start_game` only. `App::movie_vfs` finds a
  missing one on another disc image of the player's.

Checked and needing nothing:
- **Spec II's physics tables.** Each one GT4R serves was compared with v1.01. The only differences are pointers to moved
  data, plus one byte (static block +9, 0x00 to 0x19) that GT4R never reads. Spec II's physics changes come through its
  car data, which GT4R reads.

Left, with the reason:
- Any change Spec II made to the physics **code** itself: there is no unmodified GT4 Online beta ELF to compare
  routines with.
- **Gauge mode** (analog/digital) is stored but not drawn: GT4R's HUD has one style, and Spec II's digital look was not
  read.
- **Transmission volume** and **trigger sensitivity** are stored, not applied: their scale is not known.
- The **lap count override**: no script calls it in v1.08.
- The HUD's own Spec II element (common table member 0x28DD at 320,100) and Spec II's sound channels 17 to 21.
- About 140 names of the online projects (online is disabled in Spec II), and arcade's USB replay import.
