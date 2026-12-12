# Gran Turismo 4 Spec II on GT4 Revisited: what to test

This is for the owner's v1.08 disc, build `build-nx\export\spec2\gt4recomp.nro`.

Each item is marked by what to expect:
- **should work**: it comes through Spec II's data or scripts with no special code.
- **GT4R code**: we wrote code for it; check it first.
- **not yet**: it is in Spec II's PS2 code (its plugin or patched routines), which GT4R does not have yet.

## New cars (22)

They are listed by GT Mode dealer. Every car except the Primera is also in Arcade's list.

| Car | Dealer |
|---|---|
| FPV GT '04 (the no-stripe one) | FPV (GT4R code: its model name had to be fixed) |
| Hyundai Click Type-R '04 | Hyundai |
| Hyundai Tiburon Turbulence '99 | Hyundai |
| Hyundai Tuscani CCS '03 | Hyundai |
| Lexus IS200 GT-1 Race Car '04 | Lexus |
| Mazda MX-5 (NC) '05 | Mazda |
| Mini Cooper 1.3i '98 | Mini |
| Peugeot 206 Rally Car '99 | Peugeot |
| Peugeot 905 Race Car '92 | Peugeot |
| Toyota ALTEZZA AS200 '98 | Toyota |
| Toyota ALTEZZA Gita AS300 '01 | Toyota |
| Toyota ALTEZZA RS200 '98 | Toyota |
| Toyota ESSO Ultraflo Supra (JGTC) '01 | Toyota |
| Toyota GT-ONE Race Car (TS020) '99 | Toyota |
| Vauxhall Astra Super Touring Car '00 | Vauxhall |
| Vauxhall Calibra Super Touring Car '94 | Vauxhall |
| Vauxhall Corsa Comfort 1.4 '01 | Vauxhall |
| Vauxhall Tigra 1.6i '99 | Vauxhall |
| Vauxhall VX220 '00 | Vauxhall |
| Vauxhall VX220 Turbo '00 | Vauxhall |
| Vauxhall Vectra 3.2 V6 '03 | Vauxhall |
| Nissan PRIMERA 2.0Te '90 | No dealer: opponents only |

For each car, check:
- The showroom model and its paints.
- The spec sheet: the name with `'04` and the engine name.
- A race: physics, and engine and exhaust sound.
- The pit and replay.

## Changed cars and data (should work)

These come from Spec II's database:
- Weights, weight balance and gear ratios.
- Grip, yaw and redline.
- The engine sounds of 637 cars.
- Road cars now start on Road tyres. Rally cars come with dirt and snow tyres.

Cars to try, with Spec II's own fixes:
- Lister Storm, Calibra Touring Car, Alfa 155 V6, NISMO 400R.
- Skyline GT-R and NSX (grip).
- Chaparral 2D and 2J (shifting).
- Mazda 787B (engine pitch).
- Shelby Series 1 Super Charged and FPV GT (new sound sets).

Compare a car with v2.00. If something feels wrong, say which car, which track and what.

## GT Mode, Arcade and menus (Spec II's own scripts, run by GT4R)

GT4R reads these scripts through code we wrote for this disc. A missing native shows up as `<stub ...>` text, a button that does nothing, or a page that stops. When that happens, close the game and send `gt4r.log`.

Things to check:
- Name entry (fixed: letters).
- The save editor (works, per the owner).
- License golds and the randomized rewards (work, per the owner).
- Track Randomizer and randomized prize cars (seeded by your name).
- Event Synthesizer, including custom laps and multi-category.
- New events, and Driving Missions 35 to 40.
- GT Auto:
  - repaints at 5% of the price;
  - maker rims and tuner wheels;
  - Full Restoration;
  - AWD swap parts (Spec II's list includes Beetle 2.0, Focus RS and ST170, Golf GTI '01 and '05, NISMO GT-R LM, S60 T5).
- Quick Menu on SELECT.
- L1/R1 jumping 10 items in lists.
- Start on the event screen showing best points.
- Arcade: all cars and tracks, up to 99 laps.
- Car categories GT300, GT500 and rally (`projects/specii/carcategories`).
- Engine names on spec sheets (`projects/specii/engineinfo`).
- The Options pages.
- Language choice (Spec II restored the PAL languages; GT4R falls back to American car names).

v1.10's race length option (R1 on Entry) and Las Vegas drag mode are **not** on a v1.08 disc.

## Sound (GT4R code)

- Race music plays.
- In the in-car view, the wind rush comes from both sides. Spec II splits it into a left and a right sound.
- A gear change makes a clunk (Spec II's `shift_change`). When it plays and how loud is our guess. Say if it is too loud, too often, or missing.
- Countdown, chimes, skids, kerbs and pit sounds come from Spec II's own banks.

## Added since the first list (check these)

- GT Mode, Spec II Settings, then BonnetCam, Interior, GT3 cam and Roof on: in a race, Select cycles through them after
  the normal views. Check that each looks sensible, and that switching one off removes it.
- Global ASM / TCS on the same page: they should apply to every car.
- Track and prize randomizers on that page.
- Status, then the save transfer pages (GT3 and Prologue): no `<stub>` text.
- Boxes with gaps or margins (Spec II's own pages, the event synthesizer, the settings page): spacing as on PS2.
- Retail v2.00 still starts and plays as before.

## Not yet (Spec II's PS2 code, stage 6)

These are in Spec II's plugin or patched routines, not in its data or scripts, so GT4R does not do them yet:
- Bonnet, interior, raised, roof and GT3-style chase cameras.
- Analog or digital gauges on every view, and per-element HUD toggles.
- The global assist override (ASM and TCS for every car).
- Shifting with R3 up and down, and trigger sensitivity scaling.
- The lap count override, and anything else from the plugin.
- Any change Spec II made to the physics code itself (not its data).

If a Spec II menu option for one of these does nothing, that is expected for now.

## Changes GT4R made for this disc (where a bug would come from)

- The disc opens without `CORE.GT4`, using the boot ELF. Saves go in their own folder, `BASCUS-97436`.
- Spec II's sound folders are found under the retail names: `carsound`, `sound_gt/sound`, `sound_gt/spu` and `sound_gt/ads`.
- Model names: a paint label without a `_<n>` ending is the model itself. This is the FPV GT no-stripe car.
- Car names fall back to American when the menu language has no table of its own.
- Menu layouts: a list whose stated count is wrong keeps the items it has. This affects 6 of Spec II's projects.
- Script version 7: three new instructions, name lists on attributes, and `self` in methods.
- A list looked up by digits ("2") uses them as a number. That is how the name entry finds a letter.
- On the Switch, the system keyboard never opens; the game's own keyboard is the only one.
- Menu layouts: GT4 Online's files state no minimum size, so a widget's minimum is its layout size. A size set later by a
  script or by a widget class replaces that minimum (the arcade's makers' logos, a scroll window's space).
- Skinned models (the GT Auto mechanic, the car wash cloth, drivers): Spec II stores their vertices as VIF unpacks, not
  retail's groups. The weights are taken as n / 16.
- Menu movies the disc lacks (Spec II ships only four: the course and car movies are gone) are played from another disc
  image: the first of the recent discs and of the images in the open disc's folder that has the file. Put a retail
  Gran Turismo 4 image beside the Spec II one to get them. Without one, the still from `course.ipic` shows.
