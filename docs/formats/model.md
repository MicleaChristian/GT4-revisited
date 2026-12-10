# Models: `MDLS`

Code: `src/gt4r/formats/model/mdls.*`. Coverage on the US disc (`gt4tool model-survey`):
wheels 2,369 of 2,369 model sets, cars 8,348 of 8,366, tires, wings and prize objects all;
skinned sets (the GT Auto mechanic, the drivers, the pit crews) decode in their stored pose and
the menus pose them by their motions (below); the race does not move its drivers yet.

`MDLS` is the successor of Gran Turismo 3's `GTM1`
([engine/gt3r/docs/formats/car_model.md](../../engine/gt3r/docs/formats/car_model.md)): the
same draw programs with more commands, the same shape (chunk) tables, 0x50-byte materials and
`Tex1` sets, under a new header and with packed vertex data. The reader rewrites a set as the
`GTM1` block that says the same and hands it to the shared decoder.

All offsets are from the `MDLS` magic, also inside a car or course file.

## Header

```
0x00 "MDLS"
0x04 u32 offset of the relocation list, 0x08 u32 its size (after the data; not needed: the
         offsets on the disc are already from the block's start)
0x10 u32 block size
0x15 u8  bit 0: the set carries a script instance
0x16 u16 models          0x38 u32 -> model records, 0x28 bytes each
0x18 u16 shapes          0x3C u32 -> u32 shape offsets[]
0x1A u16 materials       0x40 u32 -> materials, 0x50 bytes each (as GTM1's)
0x1C u16 texture sets per list
0x1E u16 lists           0x44 u32 -> u32 lists[] -> u32 Tex1 offsets[sets] (0: none)
0x20.. u16 x6            the script's register and method counts; 0x4C / 0x50 / 0x54 their tables
0x2A u16 symbols         0x58 u32 -> {u32 name offset, u32 value}
0x2C u8  material variations   0x60 u32 -> u32 offsets[] -> a whole material array each
0x2E u16 bind matrices   0x48 u32 -> their map (skinned sets)
0x5C u32 script code
0x68 u32 extension records: u8 size in dwords, u24 id, data (0x800001: the set's name)
```

## Model record (0x28 bytes)

```
+0x01 u8  bound points (0 or 8)     +0x04 u32 -> the points (a box's corners, 12 bytes each)
+0x08 f32 radius                    +0x0C f32 x3 centre
+0x18 u32 -> draw program
+0x1C / +0x20 / +0x24 s32 script entry points (-1: none)
```

## Draw programs

One byte of command, then its operands, unaligned. Commands 0x00-0x37 are GTM1's with the
same operands. The game's dispatcher has 0x5B commands; the ones GTM1 lacks, by the size its
handler steps over:

| Command | Operands | What it does |
|---|---|---|
| 0x38-0x3F, 0x47 | 0 | nothing |
| 0x40 | 0 | switches the face that is culled |
| 0x41, 0x42 | 3 | nothing (skipped) |
| 0x43 | 0 | runs the model's script, once per draw |
| 0x44, 0x45, 0x46, 0x48, 0x49, 0x4A, 0x4B | u16 register | multiply matrix, translate, scale, rotate, rotate X / Y / Z by a script register (the forms of 0x10, 0x11, 0x12, 0x13-0x16) |
| 0x4C | u16 register | the morph weight of 0x35 from a register |
| 0x4D | u16 register, u8 n, s16 rel[n] | switch on a register's value; out of range: no branch (as 0x06 on a callback's value) |
| 0x4E / 0x4F | 0 | cull face 2 / 1 |
| 0x50 / 0x51 | u8 / u16 slot | draws with the texture set the game bound to that slot (16 slots) |
| 0x52 / 0x53 | 4 floats | colour scale / colour offset |
| 0x54 / 0x55 | 4 x u16 | the same from registers |
| 0x56 / 0x57 | 0 | the reflection passes' weight C0 + C1 min(V.N, 0): 0x56 the draw's factors (the globals [0x6238A0] / [0x62389C]; a draw starts with them, 0x455370), 0x57 C0 = 1, C1 = 0 (handlers 0x4566D0, 0x4566F8). On 88 cars' bodies and wheels (718 of each), the constant pairs around a few kind-2 shapes. `to_gtm1` copies such a program with GTM1's 0x36 / 0x32 in their place, C1 = -0 marking the constant ones |
| 0x58 | 0 | two render states off |
| 0x59 / 0x5A | u8 / u16 id | calls the model's callback with the id; what it returns is not used (a car's ids: [the car's callback](#the-cars-callback)) |

Jumps (0x08, 0x09) are from their operand's address; a switch table's entries each from their
own address, as in GTM1.

A still model is drawn with these replaced by no-ops of the same size (0x4D by a jump to its
first branch), so no callback runs (a car body draws without wheels) and every register reads 0.

### The switches (0x06, 0x07) as the game runs them

- **0x06** `u16 id, u8 n, s16 rel[n]`: asks the callback for the id's value. A value below n
  jumps through the table; any other value goes on at the byte after the table, where the
  programs put a jump to the end of the construct. A set without a callback reads 0. Callbacks
  that draw or set a matrix (a car's tires, its wheel frames) are called this way too, for
  the value they return.
- **0x07** `f32 x3 centre, f32 size, u8 n, s16 rel[n]` picks a level of detail. The value is
  `v = K x size / max(w, 0.0001)`, w the centre's depth in view space; K is set per view
  (program 0x456918): the height on screen, in pixels, of one unit at depth 1, x 10 / 7, x a
  factor the caller passes ❓. So v is the size's height on screen in pixels x 10 / 7. The
  level is the callback's choice (its second entry point, given v); without a callback, with
  T = 200 (the program's default, 0x6238A4): v > T: 0, v > T / 2: 1, v > T / 4: 2, else 3. The
  level is clamped to n - 1. With the switch turned off (0x6238B4 = 0) v is 0: the last level.

A model set with more than one texture list (header +0x1E) is drawn with list 0 unless the
game asks otherwise: a car's tires name the list (below); other sets then take it from the
model record's size on screen the same way against a threshold of 400 (0x6238AC).

## Shapes

GTM1's chunk: `u32 0, f32 scale, u16 flags, u16 packets, u16 vertices, u16 triangles`, then
per packet `u32 offset (from the shape), u16 quadwords, u16 texture and material`. Flags bits
0-4 are the kind (as GTM1's); bit 7 marks packed data.

A packet is a VIF stream. VU memory holds 0x40 vectors each of positions (from address 0x00),
texture coordinates (0x40, with the strip table in their fourth lane) and normals or colours
(0x80), and the GIF tag at 0xC0; a packet with two key frames splits each range in half.

| Data | Format | Value |
|---|---|---|
| positions | V3-32 floats (a shape without the packed mark); V3-16 / V3-8, or V3-32 integers, in a packed shape | integer x the shape's scale (+0x04) |
| normals | V3-32, or V3-8 | integer / 127 |
| texture coordinates | V2-32 floats (a shape without the packed mark); V2-16 / V2-8, or V2-32 integers, in a packed shape | integer / 4096 |
| reflection normals (in the coordinates' place) | V3-32, or V3-8 | integer / 127 |
| colours | V4-8 | as GTM1 (0x80 = 1.0) |

An array may come as several UNPACKs of different widths, each continuing at the address the
last one stopped (`V2-16 @0x40` then `V2-8 @0x51`). A packed run can be offsets from the VIF
row registers: `STROW` sets them, `STMOD 1` adds them to every vector, `STMOD 2` adds and keeps
the sum.

A packed shape (flags bit 7, a scale above 0) whose positions do not fit 16 bits has them as
32-bit **integers**, the first vector of a run or all of it: a course's backdrop (Tsukuba's: 105
of its 244 packets; -228,940 x 0.002 = -457.9 m) and 251 packets of its scenery, among them the
power lines. A shape without the mark (scale 0) has floats there. Checked on nine courses and
120 cars: every 32-bit position run of a packed shape reads as whole numbers that land on the
course, none as a float.

Texture coordinates past 8 do not fit 16 bits either: a packed shape's V2-32 runs of them are integers
too (every one on the 110 courses reads as a whole number, every one of an unpacked shape as a float).

Scales seen: 0.002 (courses), 2 / 32767 (wheels), 5 / 32767 and 6 / 32767 (car bodies).

## Lighting

How the renderer lights a shape (the cars, the courses, the menus' faces alike): its state object at scratchpad 0x70002000,
the per-vertex programs of VU1 (0x3FF0 bytes uploaded once from 0x624DD0 by 0x4A03C0; read from a saved state's VU1 program
memory). It is the shared engine's renderer state machine (presentation.md §M of the engine) rewritten, with the same rules:

- **Set-up by kind** (chunk flags bits 0-4; tables 0x6AF750 and 0x6AF770): kind 2 0x49F1F8, kind 3 0x49F4C8 / 0x49F448,
  kind 5 0x49F0F0, kind 6 0x49CFE8; the lit kinds 1 (0x49EA80) and 4 (0x49EB90) when the lights or the material changed.
- **Lights**: eight records of 0xD0 at +0x3E0 (Light 0x4A5BF8, ids 0x65..0x6C). Slots (0x49ECF8): the enabled directional
  lights with a diffuse or specular colour, in light order, at most four; point lights add ambient only. In object space
  (0x49EE00, the modelview's rigid inverse): L, and H = normalize(L + the view's back axis). Material x lights (0x49F038):
  A = Me + Ma (Ga + sum of every light's La); per slot Md Ld and Ms Ls. LightModel (0x4A5CC0): pname 0 the global ambient
  Ga (+0xAE0), 1 a local viewer, 3 the viewer, 4 H from the view axis alone; every caller (the race's lights, the menus'
  `MModel`, the photo mode) passes only 0.
- **Kind 1**: colour = clamp(s A + sum s D_k max(N.L_k, 0) + sum s S_k max(N.H_k, 0)^p, 0, (255, 255, 255, t)), truncated;
  s, t = 255 or 128 by the chunk's byte 9 (bits 0, 1). Program 0x169 without specular (no light with one, or Ms = 0); with
  specular, 0x23 / 0x52 / 0x83 for up to two slots and 0xB6 / 0xF1 / 0x12C for three or four, p = 4 / 8 / 16 for a
  shininess below 6 / below 12 / else. Program 0x52 starts each vertex's sum by adding to the last one's partial dot product
  (at most a level or two). The engine's kind 1 is this rule.
- **Kind 4** (the sheen, 0x49EB90): specular alone from the first slot against a viewer in object space (x 1 / the shape's
  scale for packed shapes; the viewer is the state's +0xAB0 in eye space put through the modelview's rigid inverse, 0x49EE00,
  and +0xAB0 starts at (0, 0, 0, 1), 0x4A0080, which no caller moves: the camera itself, where Gran Turismo 3's renderer has
  (0, 2, 0); ours: the engine's `DrawOptions::sheen_viewer_up` at 0, `race::use_gt4_light_model`, not in Prologue), RGB = s Ls Ms max(L.R / |D|, 0)^p, alpha 127, not clamped. **p = 8 for a shininess below 12, 16
  from 12** (programs 0x195 and 0x1D4; Gran Turismo 3's renderer and Prologue's, 0x44F960, pick 4 / 8 / 16 at 6 / 12). The
  conversion to GTM1 lifts a material only kind-4 shapes use to a shininess of 6, so the engine picks this game's exponent
  (174 course and 217 car sheen primitives; `gt4tool looks <disc> materials`, test `disc_sheen_exponent_is_this_games`).
- **Fog** (constants 0x4A40B0; the transform loops): F = trunc(b' + 0.1 + (255 - b') min(W, A) / W), b' = clamp(255 b, 0,
  255), A = max(A, 0), W the clip w, written with 4 fractional bits; the constant is 0.099999994 (Gran Turismo 3's 0.1). There
  is no distance factor: the backdrop's fog is at its true distance (course.md "The race view's frame"). The engine's rule.

## Texture sets

A draw program selects a set of the current list with 0x2B / 0x2C, or draws with one of 16
outside slots (0x50 / 0x51) that the game fills. A car in a race uses two of them (checked on
all 807 `car/lod` bodies: only slots 0 and 2 appear): slot 0, the picture of the surroundings
the body and the rim reflect (the race binds it per view 🔎 program 0x4568C0, 0x451A90), and
slot 2, the wheel's face (below). The car's draw clears slots 1-3 when it ends.

## Skinned sets

Code: `src/gt4r/formats/model/mdls_skin.*` (the bones and vertex blocks; posing), the menus'
motions in `src/gt4r/menu/model_motion.*`. Checked on GT Auto's `pitmanFix.mdl` (20 bones, 49
packets), `carwash_cloth.mdl` (4 bones), `man_shadow.mdl` and the 20 skinned packets of the
race's driver sets.

- **Bones** (header +0x2E count, +0x48 table): 0x50 bytes each, sorted by name (the program
  searches them by name, 0x454970): +0x00 the inverse bind matrix (16 floats, the program's
  row-vector form: model space to the bone's space in the stored pose), +0x40 u32 the bone's
  palette slot (what the packets' bone bytes name), +0x44 u32 its name's offset.
- **Symbols** (+0x2A count, +0x58 table of {u32 name offset, u32 value}): `SKINNING` = the model
  drawn with the bones; another name (`careerPos` on the oil change's cart) draws model `value`
  at the motion node of that name.
- **Shape flags** (+0x08): 0x8000 a vertex block follows each packet's VIF data (outside the
  packet's quadword count; the next packet starts at the next 16 bytes); 0x2000 the packed block,
  else the float one (`man_shadow.mdl`); 0x4000 ❓ the EE-built unpacks' mask (0x49D448). The
  packets themselves hold the GIF tag, the strips and the texture coordinates (or, for kind 2,
  the reflection pass's colours).
- **The packed block** (0x49DA60 → 0x49DCB0 / 0x49DB08): f32 position scale (1.00003e-4), u8
  vertices (the strips' total), u8 the normals' place (0x80 lit, 0x40 the reflection pass's UV
  slot, 0 none); then groups until the count: u8 count (| 0x80: another group follows), u8 4, u8
  bone[4]; per vertex s16 position[3] x scale, s8 normal[3] / 127 (when they have a place), s8
  weight[4] / 127 (summing to 127): 13 bytes, 10 without normals.
- **The float block**: u16 vertices, u16 the normals' place; groups: u16 count (| 0x8000), u16 4,
  u8 bone[4]; per vertex f32 position[3], normal[3], weight[4].
- The program blends a group's vertices in VU0 (micro-routine 0x2E8, 0x460 without normals; the micro
  program, 0xA80 bytes at 0x6D3280, is loaded once at 0x4A03C0) with the four bones' palette matrices
  P_k (row vectors): w = int x 1/127 (a multiply by 0x3C010204; the weights are never made to sum to
  1), p = int x scale, the normal's ints as they are; b_k = p x w_k, a_k = n x w_k; then one
  multiply-add chain over the bones 0 to 3 and in each the rows x, y, z and (positions) the translation
  row x w_k; the normal times 1 / sqrt((x x + y y) + z z). The float layout enters after the conversions
  (0x308, 0x478) with scale 1. Without a palette the four bones are the identity. `to_gtm1` writes a
  skinned packet's stored pose as plain positions and normals, and `pose()` moves the decoded model's
  vertices (found again by their stored position and normal) by a palette, each by `blend()`: those
  operations in that order in the PS2's floats.
- **Motions** (`Mot1`, docs/formats/camera.md, and the scene program 0x42B440): ops 2 push, 3 pop,
  4 a node (its name), 5 translate, 6 / 7 / 8 rotate about X / Y / Z (radians), 9 scale, 0x13
  rotate X then Y then Z (Euler to quaternion 0x48B888 to matrix 0x48A970), 0x0A to 0x10 as the
  camera motions, 0x11 / 0x12 two- and three-name values; each multiplies the current matrix
  from the left in the program's row form, a node takes the current matrix (a node after a node
  without a push is its child). A clip's +0x04 is its loop start. A bone takes the node of its
  name: palette[slot] = inverse bind x the node's matrix (0x42A660); the first bone's place is
  taken out of all and put back on the draw (0x4289E0, a precision measure).

## Cars: `CAR4`

Code: `car_model.*` (the file, a still car), `src/gt4r/race/car_visual.*` (a car in the race
view), `src/gt4r/race/car_spec.*` (its sizes from the database), `gt4tool race <disc> car <model>`.
`car/menu/<model>` is a car's showroom model and `car/lod/<model>` its race
model; `<model>` comes from the database ([database.md](database.md)). A convertible's open body
is `car/open/<model>` (77 on the US disc, each with its `.pat`), drawn in the race in place of
`car/lod/<model>` when the program's rule asks for it (0x4541E0 picks the folder; RaceBase::vf38
0x3882F8 decides each car, `race::open_body`): a car of open-top kind 2 (GENERIC_CAR +0x14) always,
kind 1 in a race of at most two cars on a course that is not dirt (the COURSE row's +0x10 not 2)
unless it is the split-screen battle (RaceSplitBattleBase::vf25 answers 1; RaceBase's and
RaceLanBattle's 0). Arcade's open-top option is this rule: the race page's script only cuts the field
to two cars when the open top is chosen. Offsets from the file's start:

```
0x00 "CAR4"                      0x08 u32 file size
0x10 u32 -> car info             lamps, exhausts, camera mounts, the driver's place
0x14 u32 -> collision shape      u8 count, then count x {f32 x3 point, f32 x3 normal}
0x18 u32 -> body MDLS            0x1C u32 -> body Pat0 (0: the file <model>.pat next to it)
0x20 u32 -> wheel MDLS           0x24 u32 -> wheel Pat0
0x28 u32 -> wing MDLS
0x2C, 0x30 u32 -> front / rear tire MDLS
0x34 u32 -> a driver model built into the car
```

- **Frame** of everything in the file: metres, y up, left at -x, the front at **-z** (checked
  on the pickup `dodg0009`: hood, cab, bed from -z to +z; on the info block's lamps: the
  headlamps at z < 0; the wing mount at z > 0). The origin is the middle of the wheelbase;
  y = 0 is the ride height above the road 🔎 (the body's underside, as the shared engine's
  cars: the R34's ride height of 0.130 puts its hubs at y = 0.197).
- **Body** (four models on all 807 race cars): model 0 the car (three levels of detail on
  nearly all: one draw program, a 0x07 switch at its start); model 1 a plain copy of the body,
  the shadow the light casts; model 2 the shadow under the car (flat, at y = 0; like model 1 an
  untextured black shape whose vertex alpha is its strength: R34 22 to 153 of 255);
  model 3 the light of the headlamps on the road (flat, at y = 0, ahead of the car).
  [How a race draws them](#a-car-in-a-race).
- **Paint** (`Pat0`): `+0x10 s16 paints, +0x12 s16 patches per paint`, then `u32 offsets[paints
  x patches]`, each to `u32 target (from the body set's start), u32 bytes`, the bytes. A paint is
  put on by copying its patches over the set before it is read: they rewrite material colours
  and texture palettes.
- **Wheels and tires** are in units of the **rim's radius** (the game draws both scaled by it,
  below). The tire sets hold one tire shape for every car (1,515 of the 1,614 sets measure the
  same: one unit wide from the outer face at x = 0, radius 0.86 to 1.32), which the game
  reshapes for the car's tire size when it loads the car. The wheel set has four models: front
  left, front right, rear left, rear right, each modelled as a left wheel (outer face towards
  -x). Its symbol table (header +0x58) names the models by number: `NRM` 0 and 2; 1 and 3 are
  `ROT` on 792 cars (the right wheel is the model turned half a turn) or `SYM` on 15 (the right
  wheel is the mirror image: after the half turn the game also mirrors it front to back and
  swaps the culled face). The wheel set's extension record 0x800000 is a float d for the
  test of the eye being behind the wheel (0 on 768 cars, up to 0.31; -1 on nine: no test).
  The wheel set's texture sets (9 on 715 cars; 15 on 72): 0, 1 and 2 the rim band of the
  three levels of detail, then a pair of face pictures per level, still and turning (3 / 4,
  5 / 6, 7 / 8). A level's draw program asks the set's callback with the still set's number n
  (0x06 with id n, one case), the callback binds set n (still) or n + 1 (turning) to outside
  slot 2, and the level draws the face through it. Every wheel model on the US disc asks an odd
  n whose turning set follows it. 3, 5, 7 on every wheel of 714 sets; on the sets of 15 the
  rear wheels ask 9, 11, 13, their own pictures, on 46 (`mazd0013`, the 787B: gold five-spoke
  rear wheels behind covered front wheels), the right wheels (models 1 and 3) on 25, and `daih0017`'s rear
  wheels 9 and 13; sets of fewer levels ask fewer (3 and 5 on the sets of 7), and those of 13 the
  rear wheels' own 9 and 11 (test `disc_wheel_face_sets`).
- **Wing**: no race car file carries one (+0x28 is 0 on all 807); fitted wings are the files
  `wing/lod/<name>`, `wing/menu/<name>`, `<name>` the `WING` row's label (`p001` .. `p021`; a
  car's record keeps the part at +0x100). The race model's wing (RaceCarModel vf20, 0x390340):
  no name: callback 47 reads 0 (as built); an empty name: 2 (the spoiler taken off); a name:
  the set loaded (0x454378) and 1. The draw (0x4533A8, before the body) multiplies by
  translate(parts block +0xD0) and scale(+0xDC / 2) and draws the set's model 0. R34: (0, 1.10,
  2.03), 1.6 wide. A wing set is only the blade and its end plates (`p010`: 62 triangles); the
  stays are the car's own, a shape of its body that callback 47's case 1 draws with culling off
  (0x2E) and the common tail of the three cases after it (`mits0009`: 16 triangles, two flat
  stays at x = -+0.48 from the boot to y = 1.10, the wing's place), so each is seen from both
  sides.
- **Fitted wheels**: the files `wheel/lod/<name>` (race) and `wheel/menu/<name>` (showroom),
  `<name>` the `WHEEL` row's label (`bbs_001w`, ...; a car's record keeps the part on each sheet
  at +0xF0, the wheel chosen for the sheet's front tires' category). They have the wheel set's
  layout (four models, front left .. rear right; the `lod` file 9 texture sets as above, the
  `menu` file 1) and are drawn in its place: callbacks 36-39 draw the fitted set's models. The
  wheel shop shows a wheel tried on by setting the car face's `wheel` to its label.
- **Driver**: +0x34, on 801 of the 807 race cars.

### Car info (+0x10)

Offsets inside the block are from the block's start; the offsets it holds are from the
**file's** start. Checked on all 807 `car/lod` files (counts in brackets).

```
+0x00 u8  flags (0 on 627; 4 on 158; ...) ❓   +0x02 u8 (0x20 on 787) ❓   +0x03 u8 (0 / 1) ❓
+0x04 u32 3
+0x08 u32 x4 -> four 8-byte records, all zero on every car ❓
+0x18 u32 count, u32 -> lamps that are lit whenever the lights are on: the headlamps (2 to 8;
                         a formula car's single rear light is here too), 0x70 bytes each
+0x20 u32 count, u32 -> tail lamps (0x70 bytes)
+0x28 u32 count, u32 -> brake lamps (0x70 bytes)
+0x30 u32 count, u32 -> spark points (one on 793 cars, two on peug0014; 0x10 bytes): f32 x3 position under
                         the car (R34: 0, 0, 1.329), specs/physics.md "The sparks and the leaves"
+0x38 u32 count, u32 -> exhaust ends (1 or 2; 0x18 bytes): f32 x3 position, f32 x3 direction
+0x40 u32 count, u32 -> camera mounts (25 on every car; 0x20 bytes)
+0x48 u32 count, u32 -> suspension links (six open-wheel cars; 0x38 bytes)
+0x50 u32 -> the parts block (0x100 bytes)      +0x54 u32 -> the wing list
+0x58 f32 x2  the height the top of a front / rear tire may reach (`CHASSIS` +0x16 / +0x18
              hold the same in mm: R34 0.6106 / 0.6549 against 610 / 654)
```

- **Lamp** (0x70 bytes): `+0x00` a 4 x 4 matrix (rows: the lamp's x, y, z axes and its
  position; the z row is (about 0, 0, 1) on headlamps and (0, 0, -1) on rear lamps: it points
  into the car, against the way the lamp shines), `+0x40 f32 x2` sizes a, b: the
  multiples of the course's lamp glow and halo the lamp's are (1, 1 on most; 0.2 to 2.7 on
  the disc; a and b apart: a bar, a wide and b high, a center brake lamp), `+0x48 f32 x3` the point tested for being in view (on or a little outside the lens),
  `+0x54 f32 x3` the lamp's color (headlamps 1, 0.98, 0.81 or 1, 0.83, 0.5; rear lamps 1, 0, 0;
  amber markers 1, 0.39, 0.04), which the course's lamp color, the list's strength and the
  distance multiply for its glow (0x3B8A7C), `+0x60 u32` the power of its directional factor
  (16 on most headlamps, 4 on rear lamps), times the course's `Env0` +0x17A0 (0x3B8530,
  0x3B8460: rounded, at most 32), `+0x64 u16` flags: bit 0 a
  brake lamp fades with the brake's four-frame ramp (else it is lit only while the brake is
  down), bit 1 the lamp is on the stock spoiler (not lit with a wing fitted or the spoiler
  taken off), `+0x66 u16` 0, or the number (1, 2) of a flashing pattern (ten lamps on the
  disc), `+0x68 f32` its phase. R34: four headlamps at (-+0.46, 0.52, -2.07) and (-+0.60,
  0.53, -2.00), four tail lamps at z = 2.19 / 2.24, the outer two again as brake lamps.
- **Camera mount** (0x20 bytes): `f32 x3` position, `f32 x3` pitch, yaw, roll in degrees,
  `f32` zoom (1 / tan of half the view angle: 1.732, 2.05, 2.414), `u32` flags (0: unused).
  The position is in the simulation's frame: x right, y **down**, z forward (R34 mount 1:
  0, -1.7, -6.0, pitch 8: 6 m behind and 1.7 m above the origin). The same 25 places on
  every car, e.g. on the R34: 0 (0, -1.01, -0.2) in the cabin's middle, 1 the chase view, 5
  (0, -0.6, 1.58) over the front, 6 (0, -1.40, -0.23) on the roof, 9 at the back looking
  back (yaw 180), 3 / 4 and 10 / 11 looking back along the sides and sideways, 14-19 outside
  views. 🔎 Which driving view takes which mount has not been read.
- **Suspension link** (0x38 bytes): three points of 0x10 bytes, `f32 x3, s16 kind, s16 index`:
  kind 0 a point of the body, 1 a point in wheel `index`'s frame (the frame callback 11 + index
  sets), 2 a point in link `index`'s frame. The game builds a matrix per link each frame
  (0x4517E0, at most 16, in the file's order, so a link's points may use an earlier link's
  frame), in the body's frame (0x451670): origin p0 at the first point, **x** = the unit vector
  from p0 to the second point, **z** = the unit vector of x × (third point − p0), **y** = z × x
  (rows x, y, z, p0). A wheel's point goes through the frame callback 11 + index sets (steps
  1-4 below). The body's program draws the link's part under it (callback 20 + link). Six cars
  have links, their `menu` and `lod` files alike: `chry0001` 8, `cthm0001` 8, `ford0013` 12,
  `jay_0001` 13 (the Tank Car: its front beam axle is link 12, from the left wheel's frame to
  the right's), `nike0001` 4, `toyt0030` 4 (test `disc_suspension_links`). The race view and
  showroom here: each link's shapes an item of their own (`race::link_frames`), with the wheel
  frames' camber left out as for the brake parts.
- **Parts block** (0x100 bytes): the cockpit's places the driver's posture reads (below, "The
  driver in the car"), `+0xD0 f32 x3` where a fitted wing goes, `+0xDC f32` its width (the wing
  model is drawn scaled by half of it).
- **Info +0x02** is the cockpit kind (0x20 on 787 cars, 0x11 on the single-seat racers, 1, 0x0F,
  0 on a few), **+0x03** a co-driver (1 on 29 cars, the rally cars).
- **Wing list**: `u32 count` (8 on every car), then count x two 8-character names
  (`pdi_0003`...), files of `wing/`.

### The car's callback

A car's body is drawn with a callback object the draw program calls by number (0x06, 0x59).
Program: `GT4Model::CarModel::Callback` (0x453698, a 48-way switch). "Value" is what a 0x06
switch reads; ids not listed do nothing and read 0. Uses counted on the 807 `car/lod` bodies.

| Id | Cars | What it does or returns |
|---|---|---|
| 0 | 789 (0x06, 2 cases) | **Brake lamps**: 1 while the brake is on (the simulation's brake value above 0), else 0. The program draws the lit lenses in case 1 (case 0: the unlit ones, or nothing) |
| 1-4 | 0x59 on 14 bodies | **Wheel flaps**: sets the morph weight the shapes drawn after it take (a shape with two keys, whatever command draws it) to CarModel +0x48 + 4 id, clamped to 0..1 (0x456850). RaceCarModel::vf3 (0x390C90) fills +0x4C + 4 slot each frame from the sponsor's virtual 25 (0x3D7648 → 0x3450A8): 0.5 + 0.5 x wheel w's flap (wheel +0xC0, phase 22, -1..1), the last step's (car +0x980 + 4 w) and this one's blended by car +0x554; w is the slot's wheel by the wheel layout's kind (0x3D6C18: kind 1 slots 0, 0, 1, 1; 2 0, 0, 1, 2; 3 0, 1, 2, 2; else the slot). A showroom's sponsor gives 0 (the first key); a car at rest in a race has flaps at -1, also the first key, and at speed they wander toward random targets (rules_wear.h `flaps`). ✔ US disc, `disc_car_wheel_flaps`: the Mazda 787B (`mazd0013`, wheel 1: its windshield wiper, 4 vertices, nearest level only) and 13 rally and road cars' mud flaps (`daih0017`, `fdeu0002`, `fdeu0004`, `lnca0001`, `lnca0002`, `lnca0004`, `mits0015`, `mits0029`, `mits0038`, `mits0056`, `niss0013`, `peug0001`, `toyt0042`). Here: those shapes are moved into the body's band (`CarVisual::Motion`) and blended each frame by `CarState::flaps` |
| 5 | 0 | Morph weight from the steering value (the script value `steering`) |
| 6, 42-45 | 0x59; 6 on 7 bodies, 42-45 on `mits0012` | **Parts that rise with speed**: sets the morph weight the shapes drawn after it take (as 1-4) to CarModel +0x64 (6) or +0x64 + 4 (id - 42) (42-45), clamped to 0..1. RaceCarModel::vf3 fills +0x64 + 4 slot, slot 0 to 3, from the sponsor's virtual 26 (0x3D7670 → 0x3F2E10) with the slot's part by the same slot map as the flaps, and stops at the first slot whose part the kind does not have (it answers -1; the later slots keep their values, 0 as made). 0x3F2E10 by the speed part's kind (P +0x1077), with its state s (F +0x594, 0 in .. 1 out) and second state s2 (F +0x598): kinds 1, 2, 5, 6 one part (s); 3 two (s, s2); 4 four: max(-s2, 0), max(s2, 0), min(s + max(-s2, 0), 1), min(s + max(s2, 0), 1); others none. The showroom's sponsor gives 0 (the parts in). ✔ US disc: the 8 bodies are the 8 cars with a speed part of kinds 1 to 6 (`disc_car_speed_parts`; the ninth car with a part, the Chaparral 2J, is kind 7, a lift under the body, with no shape): `audi0013` Le Mans quattro, `chry0002` Crossfire, `niss0089` GT-R Concept, `vw__0008` W12 Nardo (kind 1: out above the upper speed), `cadi0001` CIEN (2: by speed between the two), `nike0001` NIKE One (5: out braking at speed), `mbnz0018` SLR McLaren (6: the air brake), `mits0012` HSR-II (4: four parts, with the turn's sideways pull); the values equal 0x3F2E10's (`sim_near_speed_part_value_for_the_model`). Here: `CarState::speed_parts`, blended in the band as the flaps are |
| 7 | nearly all (0x06 with 2, 3 or 4 cases, several per body; also in model 3) | **Lamp level**: 0 lights off, 1 on (the race sets 0 or 1 at its start, by the course). Most three-case switches end in the construct's end, as the default does; 366 switches on the disc have a third case of their own ❓ what sets level 2. Retractable headlamps are the two cases' shapes (`mazd0039`) |
| 8 | 14 (one case) | **Steering wheel**: turns about z (0x4A79D8, as command 0x16) by CarModel +0x60 x 57.2958 degrees, then reads 0: the steering wheel of an open car, drawn in the case, until the stack level is popped. RaceCarModel::vf31 (0x391068), for a car with a driver (+0x1670), sets +0x60 (0x4513E8) to minus the posture block's +0x04 (RaceCarModel +0xDC0, filled by 0x3B1DB0 from the driver record's +0x34, the steering wheel's angle); without a driver it stays 0. ✔ US disc (`disc_car_steering_wheels_and_levers`, level 0's triangles under the turn): `audi0015` 2, `auni0001` 16, `benz0001` 58, `bmw_0004` 10, `chap0002` 40, `chry0001` 6, `cthm0001` 324, `dmlr0001` 60, `jay_0001` 28, `pscl0001` 4, `pscl0002` 4, `suzk0008` 64, `toyt0047` 48; `niss0055` (Fairlady 2000) pops the matrix right after the call, before any draw, so nothing turns. Here: a turned part (`Scene::car_turns`, `kSteeringWheelTurn`) drawn at P⁻¹ R P as the script's turns are, R from `MotionInput::steering_wheel` (`posture::model_block` on the driver's record) |
| 9 | 9 (one case) | **Gear lever**: multiplies by the matrix at CarModel +0x578 (0x4A7698), reads 0. The identity as made (0x450980); vf31, for a car with a driver, copies the posture block's +0x14 matrix there (0x451418) once its +0x08 is set: 0x3B21D8, where the posture moves the lever (style 5's column lever: 0x3B1FA8 through a quaternion), sets +0x08 and writes, with a and b the block's +0x10 and +0x0C turns (0x3B1DB0 from the record's +0x20 / +0x24: x 3.14 / 16, or as they are for lever styles 3 to 5), the rows (cos a, -cos b sin a, sin a sin a, 0), (sin a, cos b cos a, -sin b cos a, 0), (0, sin b, cos b, 0), (0, 0, 0, 1): the first row's third is sin a squared where a turn about z then x would have sin a sin b. ✔ US disc: `benz0001` 34, `bmw_0004` 9, `chry0001` 32, `cthm0001` 42, `dmlr0001` 12, `jay_0001` 8, `pscl0001` 2, `pscl0002` 2, `toyt0047` 26 triangles (the Benz and the Daimler, cockpit kind 0, have no driver steps: theirs stays as made). Here: a turned part (`kLeverTurn`) by `MotionInput::lever` (`posture::model_block`; style 5 left out, as made). 🔎 In races here the record's lever fields stay at the gear's gate place through gear changes for the cars looked at (the Caterham, the Toyota 7, the BMW V12 LMR), so the levers hold one pose; not compared with the original |
| 11-14 | all (2 cases) | Sets the frame of wheel id - 11 (below) and the brake disc's glow. Reads 1 when the eye is behind the wheel's face (the program then draws the tire alone), else 0 (brake parts, tire, wheel) |
| 15-18 | all (0x06 one case, or 0x59) | Draws the tire of wheel id - 15 in the frame set by 11-14 (below). Reads 0 when the tire was drawn (the program then calls 36-39), 1 when it was not or tires are off |
| 20-35 | six open-wheel cars (one case) | Multiplies by suspension link id - 20's matrix, reads 0 |
| 36-39 | all | Draws wheel id - 36: model id - 36 of the wheel set (the fitted wheel's set when one is fitted) |
| 46 | 785 | Binds the wheel set's last texture set (the far level's turning face) to outside slot 2: the body's far level draws its wheels as shapes of its own with that picture (`0x50 2`) |
| 47 | 588 (3 cases) | **Stock spoiler / wing**: 0 as built, 1 a wing is fitted (the game draws the wing set before the body, at the parts block's place; the case draws the car's stays for it, with culling off), 2 the spoiler taken off |

The second entry point (level of detail, command 0x07; 0x4539A8): a level forced by the race
when model +0x8C is not negative (-1 when made); else, with T the car's threshold (model +0x90:
220 when made, 200 set for every car at the race's start, then set anew for each picture, below): v > T: 0, v > 0.33 T: 1,
else 2. The cars' pass (`RacePS2Base::vf112` 0x340950) gives every car it draws both values: T is the course's (Env0 +0x54:
200 on 52 courses of the US disc, 220 on 57, 440 on `ss_gion`), **half of it for the car the camera follows**
(`CameraManager::vf44` 0x373DC0), which so keeps each level twice as far; the level is -1 in the race view and in a split
screen's halves and **2 in the mirror** (vf120 0x341E50). The cars mirrored in a wet road have 2 (vf113 0x341710).
❓ The photo mode's level.
The race bodies' switch is the first 0x07 at the program's top level (outside every push). On 785
of the US disc's 807 `car/lod` bodies it comes right after a 0x22 at the program's start and the
far level calls callback 46 (below); on 16 it follows the four wheels' constructs, each of which
has a switch of its own (level 0 draws the brake parts, every level the tire and wheel by their
callbacks); 4 have the body's switch alone (dmlr0001, nike0001, daih0017, ford0013), and
chry0001 and toyt0030 have none outside the wheels (one body level). Its size is 3.0 on every
body, its centre about 0.4 to 0.9 m up the car's middle; 799 have 3 levels, 4 have 1 and 2 have 4
(the callback's 0 .. 2 never reaches the fourth). `gt4tool car-lods <disc> [model...]` lists
every body's switches and what each level draws (test `disc_car_body_levels`).

**The 1886 Benz Patent Motor Wagen** (`benz0001`): its body is drawn at level 0 only. Its
switch's second entry draws the four wheels' callbacks and jumps to the program's end, and its
third draws 256 triangles, the wheels as shapes (1.12 m tall: the rear wheels), so from about
11 m of depth in the chase view (28 m in a replay shot) the program draws its wheels alone.
⚠ The race view here departs from that by choice: a level with under a tenth of level 0's
triangles is shown as the nearest level that draws the body, the farther one first, so the Benz
is drawn whole (level 0) at every distance (`CarVisual::level`). Every other body's levels 1 and 2 have a quarter or more of level 0's triangles.
**K** (the view's factor, kept at 0x8465E4) measured in the original's saved states: 721.2 in the
chase view at Tsukuba's start, 121.4 in a wide start shot, 1851.6 in a replay shot, 3905.6 in a
telephoto opening pass. A car 3.0 in size in the chase view is at level 0 nearer than 10.8 m
of depth and level 1 to 32.8 m with T 200 (220: 9.8 and 29.8 m; 440: 4.9 and 14.9 m), level 2 beyond; the followed car
twice as far. (The race view here: K = 721.2 / tan(A / 2), A the
lens's angle across a 4:3 picture, calibrated on the chase view, which this race view draws at
90 degrees 🔎 the lens itself is judged: camera.md.)

**Car detail in races** (ours; `[video] car_detail`, Settings → Display → Car detail in races, the shared engine's
`render::CarDetail`): *Original* is the rule above. *Full*, the default on computers, draws every
car at level 0 in every view, the mirror and a wet road's reflection too. *High*, the default on phones and tablets, starts from that rule (the shared engine's
`render/detail_budget.h`, `render/detail_plan.h`), with turning showroom rims at the fewest copies (4 on a car that rule draws
at level 0, one a sample beyond; never more than 32, 16 on another car than the followed one), and finds by trying how many triangles the picture may have at 60 frames
a second: each second without a missed frame adds some while a car could use them, missed frames take them away and that many
are not tried again for 15 s (30 s, then up to 2 minutes after more; 15 s again in the next race and after a minute without a
miss). The pixels a turning rim's copies paint count too, 32 as a triangle, so a wheel close to the camera gets fewer copies
in the same picture. Frames that miss one after the other (two within a quarter of a second) halve the added detail at once;
it comes back by steps after a second (up to 4 s when it happens again), and the limit itself goes down only when it had just
been raised or this happens three times. What is left over the course and the cars at the game's levels goes to level 0 for
the cars largest on screen first (the followed car counts as twice its size), then to their showroom rims' copies. It goes before the dynamic resolution both ways: added
detail goes first when frames are slow, and the resolution rises once the cars need no more or can have no more. A split
screen, the mirror, photo mode and a VR headset keep the game's rule (the free photo mode every car at level 0, a wet
road's reflection too).

**Showroom wheels in races** (ours; `[video] showroom_wheels`, Settings → Display → Showroom wheels in races): level 0's wheels
and tires are the showroom model's (`car/menu/<model>`: its wheel set's four models and its tire sets, reshaped for the
car's tire size as the race's are), a fitted wheel's `wheel/menu/<label>` (the race's `wheel/lod/<label>` when it has
none), on the race body and in the same places; level 1 and the far level keep the race's
(`CarVisual::Options::showroom_car`, `showroom_wheel`). The showroom rim has no turning picture: while the race would show
the turning one, it is drawn as copies of itself turned back about its axle over the last step's turn
(`render::DrawItem::spin_turn`, with its filter's mask from the rim's disc and the tire's inner ring), plain where the
renderer has no such copies (OpenGL ES). Phones and tablets draw half as many copies at every size on screen
(`render::DrawOptions::spin_copy_gap`). A rim the car's own body hides from the eye is drawn once, without copies
(`race::rim_hidden`: no sight line from the eye reaches either face's centre or 18 points on two rings of it past the body's
nearest level, less its glass and the see-through parts of its pictures, `race::body_cover`: the Audi R8 Race Car's
body runs flat over its rear wheels and the Bentley Speed 8's over all four, the openings cut out by the picture): the chase and roof views' own rims, whose copies cost the most and would not show (Paris, the chase view
at speed: 215,000 triangles a picture with them, 33,000 without). The menus never turn a rim, so light painted into a menus' rim image stays put
there; turned with the wheel here, its bright side would turn too. A menus' rim (the showroom wheel's file or the showroom
model's own set; not a mod's GLB rim, nor the race's set standing in) whose image is lit from one side past 0.02 (the shared engine's `rim_light_one_sidedness`: its brightness's
first harmonic round the axle over its mean) has that light evened out round the axle (`even_rim_light`, the shared
engine's `formats/model/rim_light.h`); an evenly lit image is left as it is. ❓ Whether Gran Turismo 4's menu rims carry
painted light as Gran Turismo 3's do (about 0.04 there) is not measured: their spokes are modelled and lit by the
showroom's lights. Prologue's cars (Gran Turismo 3's layout) take the engine's own rule: a menus' rim stood in for the
race's always evened out (`CarModelOptions::even_menu_rim_light`). Prologue's showroom rims keep their own colors
([prologue.md](prologue.md)); only Gran Turismo 4's cars' menus' rims take the race wheel's colors (`race/rim_texture_transfer.h`). The race wheel's model of the same wheel is built at level 0 with its still face, both in units
of the rim's radius with the outer face at x = 0, facing −x. First the two are lined up about the axle: each face, seen along the
axle from outside, is sampled on 20 rings from 5% to 95% of the radius, and the race wheel is turned to the angle where its
pattern best matches the showroom one; among angles within 0.05 of the best, the one whose hub (inside a quarter of the radius)
matches best is taken. The match first uses every surface as modelled, and again with the surfaces the renderer shows from
outside when that is under 0.1; under 0.3 the wheels are left as loaded. Then each texel a showroom color layer draws reads the
race color layer seen first from outside at its point across the axle, within half the tire's width of it along the axle, and
nothing behind that layer, even through its transparent spots. That color is laid over the showroom color by the race alpha
times a slope weight (full for surfaces up to 85° from facing along the axle, none from 89°); the showroom alpha is kept. Layers
drawn over others (added, multiplied, laid on a surface already drawn) and reflection passes are neither read nor written. The
cars named in the save folder's `car wheel texture choice.txt` (Developer tools' Car wheel texture choice) keep the showroom
picture whole.

**The far level** (level 2) draws the wheels as shapes of the body, binding with callback 46
the wheel set's last texture set (its far level's turning face) to slot 2; no wheel or brake
callback runs there. (The race view here: that set appended to the body's lists for the build.) A wheel set's callback: the forced level, else the default
rule (four levels). A body without callback 46 (the 22 above) draws its wheels by their callbacks
at level 2 too. (The race view here: the wheels as items of their own at that level, at the
wheel set's level 1 🔎; the wheel's own switch is not run.)

**Brake lamps** are a switch (id 0) between two sets of shapes, not a texture swap: all but
18 bodies have it (27 bodies switch a lens on by a script's colour scale instead or as well:
[below](#what-a-cars-script-reads)). The model also keeps a brake ramp (+0x3C), rising to 1
over four frames (0.25 a frame) while the brake is on and falling the same way: the lamp glows
use it, scripts can read it (`taillamp`), and it lights the **lamp materials**.

**Lamp materials** (flag bit 0 of a material's +0x44, as in Gran Turismo 3's
[car_model.md](../../engine/gt3r/docs/formats/car_model.md)). The renderer keeps four tint
colours A, B, C, D (RGBA, at 0x624CE0 + 0x10 n) and a switch that turns tinting on. A material
drawn while it is on with flag bit 0 has its rows multiplied component by component: ambient x
A, diffuse x B, specular x C, emission x D (0x49E228); other materials, and every material while
it is off, as stored. Five setters fill them (0x49B4C0 with slot n and r, g, b, a; 0x49B478
with v, v, v, 1): slot 0 sets A, 1 sets B, 2 sets A and B, 3 sets D, 4 sets C. A car body's
draws (0x452188 under RaceCarModel vf22 / vf23 / vf24, 0x453028 under vf27) turn tinting on
(0x49B448 1), set slots 2 and 4 to 1 and slot 3 to the brake ramp, draw, and turn it off: a
lamp material's emission times the ramp, nothing else changed, by day and at night alike (the
lamp level plays no part). Every lamp material of a car body is so; none has a slot of its own.
Nothing else turns tinting on (0x49B448's only callers are those two), and the only cars drawn
through them are `RaceCarModel`s, made for a race's entries (`RaceEntryCar`; Photo Travel's
`RacePhotoMode` is a race of kind 4, [photo.md](photo.md)). Lamp materials are the car bodies'
alone: no wheel (`wheel/lod`, `wheel/menu`, the car files' own sets), wing (`wing/lod`,
`wing/menu`) or character model has one (`disc_lamp_materials_only_on_bodies`), so whether the
tinted span takes in the wheels and the wing makes no difference. The menus' cars (`mCarFace`,
`ShowRoomCar`, also the race display's car icons) are drawn untinted, yet ✔ show these lenses
unlit (PCSX2, Arcade's Car Selection, the Peugeot 206 S16 '99, `peug0010`, one of the bodies
that draw lamp materials with the brake off: its tail lamps dark red from the side, as ours with
the brake off, not the bright red of its lamp materials lit); ❓ how that draw leaves their
emission out has not been read.

On many bodies the brake switch's lit lenses are lamp materials, so only the ramp lights them:
the Impreza Rally Car '99's (`impreza_wrc_99`, `subr0006`) case 1 adds 20 triangles at the
nearest level, all of lamp materials. Of the 807 `car/lod` bodies (built with their first paint,
`disc_tail_lamps_by_lamp_materials`): case 1 adds lamp materials alone on 349, lenses of their
own emission alone on 325, both on 53; 12 light theirs by script only; 21 draw lamp materials
with the brake off too (`mits0030`..`mits0035`, ...: lit by the ramp alone); 12 add more lamp
materials at night (lamp level 1: the R32 Skyline GT-Rs `niss0077`..`niss0082`, `niss0007`,
`nism0003`, ...), lit by the ramp as the others, beside their night lenses of their own
emission; 59 have no brake lamp of any of these kinds (the 1886 cars, most race cars). `car/open`
(77) and `car/menu` (807) bodies likewise. ✔ By picture: at the Nürburgring, without the ramp the
Impreza Rally Cars '99, '01 and '03 and the 22B (`impreza_22b_98`, all but its high stop lamp)
brake with their tail lamps dark, with it they light as the original's '99 does; the Lancer
Evolution rally car's lit lenses carry their own emission and look the same either way; on
Route 5 at night the R32 GT-R's ring lamps glow with the brake off and their centres light with
it. (Ours: `RaceWorld`'s brake ramp per car and the ghost's, set on the car's draw items as
`DrawItem::lamp`, the shared engine's emission x the factor on lamp materials; the lamp glows'
brake list takes the same ramp; ours sets the factor on all the car's items. The menus' cars
and the race display's icons keep the factor 0: their lamp materials unlit, as above.)

### Wheels as the game places them

Per wheel i (0 front left, 1 front right, 2 rear left, 3 rear right; side = i & 1) the model
keeps: hub position, spin, steering and camber angles (degrees), spin speed, tire width W, tire
radius R, rim radius r. The body's program draws a wheel where it calls callback 11 + i, and
only there. Callback 11 + i then multiplies the program's matrix there (on all but three bodies
the body's own) by, in this order:

1. translate(hub)
2. rotate about y by the steering angle
3. rotate about z by the camber, negated on the right
4. translate(-W / 2, 0, 0) on the left, (+W / 2, 0, 0) on the right: from the hub's middle to
   the outer face

The body's program draws the brake parts here (unscaled shapes of the body set, in metres),
under the colour scale (1, 1, 1, glow) the callback sets (offset 0 first): the disc's glow is
their added shape (an orange ring picture, unlit, no depth writes), whose strength is that alpha.
The race's sponsor gives the glow per wheel (vf24, 0x3D75F0): **heat² x `Env0` +0x4C / `Env0`
+0x38**, heat the simulation's wheel +0xA4 (0x3F3A28 read at the step's end: the brake's heat,
0..1, physics.md); the environment reached as car +0x08 -> +0x04 -> +0x80 (the same chain
reads +0xEA0 and +0x1794). Tsukuba: 0.2 / 2.0, so a disc at full heat adds its ring at 0.1.
Callback 15 + i goes on:

5. rotate about x by the spin angle
6. scale by r, all three axes
7. on the right: rotate about y by 180 degrees
8. draw tire model (side) of the front or rear tire set, with texture list 0 (still) or 1
   (turning)
9. `SYM` wheel models only: scale (1, 1, -1)

and callback 36 + i draws the wheel model in the same matrix (with the culled face swapped
for `SYM`). Command 0x58 after each ends the scaling.

Three bodies (`menu` and `lod` alike; test `disc_wheel_callbacks`) do not call all four: the
three-wheelers, `benz0001` (the Benz Patent Motor Wagen) and `daih0017` (the Midget), call no
11 + 1, so their one front wheel is wheel 0, in the middle (their front tread is 0); `dmlr0001`
(the Daimler Motor Carriage) calls no 11 + 1 and calls 11 under translate(0.58, 0, 0), its front
half track: its wheel 0 model is the whole front axle, both wheels, about 1.4 m across, around the
model's x = 0, drawn once in the middle. The race view and showroom here draw only the wheels
the body calls, each under that matrix (`mdls::RegisterReads::callbacks`).

Callback 11 + i's value: with the eye taken into the frame after step 4 (x negated on the
right, so +x runs inwards from the outer face), 1 when x > -d r and the eye's distance from
the axle is at most R (1 + x / (d r)), d the wheel set's extension float (d = 0: whenever
x > 0; d < 0: never), else 0.

Where the values come from:

- **Tire size** (program 0x34BA30, per axle, from the tire's `TIRESIZE` row): W = width byte
  x 5 mm; rim inches = the rim byte, / 10 when it is above 60; rim radius = inches x 0.0127 m;
  sidewall H = W x aspect byte x 0.05; **R = rim radius + H**. A fitted wheel of another size
  changes the rim radius by its inches and the sidewall by the opposite (rim radius at least
  0.0254, sidewall at least 0.0127); R stays. **r = R - H**.
- **Tire shape**: when the car loads, each axle's tire set is reshaped in place (program
  0x458A30): with r_in and r_out the smallest and largest distance of its vertices from the
  axle and x_max their largest |x|, every vertex gets x x (W / r) / x_max and its distance d
  from the axle becomes 1 + (d - r_in) x (H / r) / (r_out - r_in). Scaled by r the tire is W
  wide, r inside and R outside.
- **Hub**: x from the simulation's wheel (at rest -+ the half track), z = -+ half the
  wheelbase (front at -z), y = (R - q + x_s) - x', x' the suspension's coordinate and x_s its
  value at rest (the shared engine's suspension block,
  [physics.md](../../engine/gt3r/docs/specs/physics.md)): **y = R - q at rest**, q the ride
  height, so the tire stands q below the body's underside, on the road. y is then limited to
  (info +0x58 / +0x5C) - R: the tire does not go through the arch. The model applies the limit
  to every hub it is given (0x4514A0, the race's and replays' wheel places each frame; none
  where the value is 0), so a car whose suspension travels past it, as the AC Cobra's does
  driven hard (6.6 cm at Tsukuba), keeps its tires under the arch (`race::drawn_hub`). From the database (as the
  simulation reads it 🔎 not run against the original): wheelbase `CHASSIS` +0x04; half
  track = (tread - 2 x offset) / 2, tread `RACINGMODIFY` +0x02 / +0x04 (u16 mm; 0 the
  three-wheelers' front: one wheel in the middle), offset +0x13 / +0x14 (s8 mm); ride height
  `SUSPENSION` +0x04 front, +0x0A rear (u16 mm). R34:
  treads 1480 / 1490, no offset, ride height 130, 245/40R18 (R 0.327, r 0.229): hubs at
  (-+0.740, 0.197, -1.3325) and (-+0.745, 0.197, 1.3325), free to rise to y = 0.284 / 0.328.
  `CHASSIS` +0x12 / +0x14 is the width across the tires the half track is cut down to on
  some tire kinds, +0x16 / +0x18 the arch limits above; neither is a tire's size.
- **Angles**: spin = -(the wheel's angle); steering and camber the simulation's (camber from
  the suspension's travel). All are blended between the last two simulation steps by the
  frame's position between them.
- **Body**: translate(position), rotate y, x, z by the body's angles, as the car's matrix.

A still car (the showroom's rule, `GT4Model::ShowRoomCarParamSponsor`): the same with x = -+
half track, y = R - q, z = -+ wheelbase / 2, no angles.

### The turning-wheel pictures

The model keeps a spin speed per wheel: s = (the wheel's turn in one simulation step, radians)
x the course environment's wheel-blur factor (`Env0` +0xEA0 🔎 as the shared engine's) x
57.2958. In the views drawn with blur kind 2 or more it is also multiplied by exp(-20 x d), d
the distance the hub moved on screen since the last draw (in units of the half screen).

- **Tire**: texture list 1 instead of 0 when |s| > 5 (one step: still or turning).
- **Wheel face**: the wheel set's callback gets the still set's number n from the program and
  binds to slot 2: set n with blur kind 0; set n + 1 instead when |s| > 5 with kind 1 (the
  prepared turning picture, one level); with kind 2 and above a picture the game makes by
  smearing set n round the axle by s (program 0x453BB0 🔎 not read). The race passes the kind
  per view ❓.

### A car in a race

`RaceCarModel` (a `VehicleModel`) holds a `GT4Model::CarModel` and reads the car through a
`RaceCarParamSponsor` (the showroom and replays have their own). Each frame it copies the
brake state, the per-wheel values and the lamp level into the model; drawing is:

- **Reflections**: the body's, wheels' and wing's reflection passes (kind 2) weigh the reflection picture by the
  course's factors, C0 = `Env0` +0x34 and C1 = +0x34 x +0x30 (0x397CE0 sets the draw's every frame), but where the
  program switches to its constant ones (0x57). ✔ At Times Square (0.85, 0.85: nothing head-on) the original's memory
  has C0 = C1 = 0.85 during the shoot; the photo's car then comes out within 2 to 4 levels of the original's
  (it was 14 to 25 levels lighter with a constant weight of 1).
  The reflection passes add by the frame's alpha (ALPHA 0x58, Cs x Ad + Cd). Lamp covers and glass are drawn blended
  (ALPHA 0x44) with the alpha write-masked (FBMSK 0xFF000000), so through a cover the frame alpha is what was drawn
  behind it. Where a cover's picture is clear (texel alpha 0) the cover draws nothing at all: ✔ the Mazda 787B
  (`mazd0013`) draws its headlamp covers so, clear over the lamps and 5 to 40 cm in front of them, and the original
  (PCSX2) shows the covers' shine over the lamps. Here a reflection pass over a cover weighs its clear texels by the
  surface drawn behind it (the shared engine's `gtm1` reflection weights; 400 of the 807 race bodies have reflections
  over such clear texels), its other texels by the cover's own alpha (`disc_car_lamp_covers_reflect_what_lies_behind`).
  GT3's cars draw theirs the same way (its Altezza RS200's tail lamps, its own 787B's headlamps).
  Soft cut-outs are drawn blended under the alpha test GREATER 0x7F with AFAIL RGB_ONLY (0x1C 06 7F, 0x2F 03): texels
  at full alpha write depth, the others only blend their color, so what is drawn later shows through them. The Celica
  ST185 rally car (`toyt0042`) draws the frame over its rear window so, before the window's glass and the roof's stickers
  (the shared engine's `gtm1::soft_cutout_ref`; `disc_car_soft_cutouts_write_no_depth_where_clear`).
- **Body**: the wing (callback 47's state 1), then model 0 with the callback above. The body's
  level of detail is the first 0x07 switch at the program's top level (size 3). `car/lod` is
  the race's file, `car/menu` the showroom's.
- **Shadows** (0x451D18), in a frame of their own that the sponsor gives (`RaceCarParamSponsor`): its place (virtual 8)
  the car's point below its body's place (car + 0x894: [photo.md](photo.md)), its angles (virtual 7) the car's heading
  and two tilts, car + 0x678 and + 0x67C, which 0x35D350 makes from the four wheels' ground heights (front pair against
  rear, left pair against right; 🔎 the measures they are divided by not followed): one flat plane through the ground
  under the tires, off the road as on it. In that frame the shadows are lifted by the sponsor's virtual 16 (0.02 m), and
  the projection is changed for them (0x452418 then 0x49AB58): its near and far planes are taken from it, each moved
  0.008 m further out, and it is made again from those. The shadows' depths therefore come out as those of points
  nearer the eye: a point d from the eye gets about the depth of one d x n / (n + 0.008) away, n the view's near
  plane (0.1 m for a car's own cameras, [camera.md](camera.md): 7.4% of the way to the eye, 0.4 m at 6 m), which
  keeps the shadow whole over ground that rises a few centimetres above the plane. A wall or curb nearer the eye than
  that shows the shadow through it too. A menu's car face draws its shadows through this same function (0x156950 →
  0x451A00 → 0x451D18) with the showroom's sponsor, whose virtual 16 (0x459D60) is 0: the same 0.008 m projection
  change and no lift ([menu.md](menu.md), car faces). **A car lit by two or more lamps** (the night's courses,
  [course.md](course.md); the count is 0x38E7F8's, +0x230) throws a shadow from each: the race's car draw
  (`RacePS2Base::vf112` 0x340950) sets each lamp's direction and color (0x38F168) and draws model 1 alone through
  `RaceCarModel::vf26` (0x390728 → 0x451EE0 → 0x4524B8), lifted 0.02 m with the projection change at 0.005 m, then the rest
  through 0x451D18 without model 1. One car (🔎 the one followed) has all its lamps' shadows, the others two at most. With
  fewer lamps 0x451D18 draws them all. Nothing else calls 0x451EE0: no menu draws through it. ❓ Here the lamps' shadows
  take 0.008 m as the others do. The race draws the shadows after the course and before any car. Drawn:
  - model 1 flattened onto y = 0 along the light: x += lx x y, z += lz x y, y = 0, (lx, lz)
    the race's light vector taken into that frame; colour offset = the race's shadow colour,
    alpha = shadow alpha x a second factor;
  - model 2 (the shape under the car) with the same colour and the shadow alpha;
  - model 3 when the course's headlamp-pool brightness is above 0 (`Env0` +0x58 🔎), with
    that as its alpha.
  ❓ The light vector and shadow colour are globals of the race (0x8465A0, 0x8465B0); their
  source in the course has not been read. The race view here takes the shared engine's fields
  of `Env0` for them (+0xA60 colour, +0xA6C alpha, +0xA70 / +0xA74 / +0xA78 direction and
  length) and for model 1's second factor the lit shade factor +0xAB0 at face value (2.0 on Tsukuba), each car's
  share of it where the road is shaded (`CarLight::shadow`), the alpha held at 1 past it. ✔ In a PCSX2 GS dump of
  the original (Tsukuba by day, a chase view): the two shapes go to the GS in one draw state, model 1's vertices then
  model 2's, with alpha 107 / 128 inside model 1 and 53 / 128 inside model 2 (both falling to 0 at their outer edges):
  2.0 to 1, the lit factor at face value (over +0x38 it came out half as dark). The state: untextured, Gouraud, fogged
  (FGE), color (0, 0, 2), ALPHA (Cs - Cd) x As + Cd, no destination alpha test (DATE 0) and the frame's alpha not
  written (FBMSK 0xFF000000), depth tested GEQUAL and not written (ZMSK). No pixel is covered twice by one shape's own
  triangles; where model 2 lies over model 1 both blend, darker there.
  Here the plane is the one through the ground under the four wheels (`race::wheel_ground`): under each tire's lowest
  point, at the simulation's ground height for the wheel (`WheelState::ground`, its ground record's height, kept from
  the last find while the record misses), as the game's frame takes them. A state without them (a replay file, the
  rail simulation, a film) takes the road's height there (the highest surface at or below the wheel's center), and
  the tire's lowest point where no road lies under it. So a car in the air leaves its shadow on the road; lifted 0.02 m, and the projection change is made by drawing
  the shadows scaled toward the eye by n / (n + 0.008) (`CarVisual::ShadowView`): the same picture with the depth of
  the projection's change when its far plane is far away, n the view's near plane (the mirror's 0.1 m); they are drawn
  in the list's order, after the course and before the cars, so a car covers them. ✔ Motegi West, the car stopped on
  the grass of the verge: the shadow whole under it, which broke up in patches without the change; on the road and by
  the wall beside the verge as before.
- (The race view here: the lamp lists go to the shared engine's car lamp glows with the lamp's
  first axis, its third axis as the viewing axis, its place, half sizes and test point; the
  glow's color white for the first list and red for the other two 🔎 by eye, the record's own
  color not having been found, at the strengths below.)
- **Lamp glows** (RaceCarModel::vf36 0x3911D0: none while the car's lamp level, +0x1680, is 0): the info block's three
  lamp lists, the first at the course's headlamp brightness or, for a lamp with a flashing pattern, the pattern's, the
  brake list at the brake brightness x the ramp (flag bit 0) or while braking, the tail list at the tail brightness
  without glare (🔎 `Env0` +0x1794 / +0x1798 / +0x179C; 0 on the daytime courses).
- **The lamp level** (RaceBase::vf38 0x3882F8 through RaceCarModel::vf43, per car at the race's start): the course's night
  flag (`Env0` +0x10 bit 15), but 1 for the pace car `r34_gtr_v_gtcolor_pc_01` (the program's name for it, 0x68D018)
  whatever the course: in a daytime race (B-5's) its lit lenses and its glows, which by day are its flashing lamps alone.
  Its lit list: two headlamps and two blue lamps beside them, then ten flashing ones: the roof bar's (±0.25 pattern 1,
  ±0.40 pattern 2), two at the front corners and two low at the front (pattern 2, the last with phase 0.45), two low at
  the back (z 2.34, pattern 2, phases 0.45 and 0).
- **Flashing patterns** (0x391778 builds them once into 0x844348; vf3 0x390DD8 steps each pattern's time by 1/60 a
  frame, less its period when past it): pattern 1 a period of 0.4 s with one flash of 0.25 s; pattern 2 a period of
  0.9 s with five flashes of 0.05 s, 0.05 s apart. A lamp's strength (0x3916E0): t = the pattern's time + its phase
  (+0x68), less the period when past it; k = trunc(t / spacing), 0 from the pattern's count on; t' = t - k x spacing,
  0 past the flash's length; else 1 - x² for x = t' / (length / 2) - 1. ✔ Ours by picture: the pace car's roof bar and
  rear lamps flashing in B-5 and with the car alone at Tsukuba (a daytime course).

### The exhaust's flame (`race/after_fire.mdl`)

The afterfire the player hears is the flame they see: one object per car (the sponsor's, its vf2 0x3D6C18 to start,
vf3 0x3D6D30 to step) decides both, and the sound takes its "started" latch ([sound.md](sound.md), "The afterfire").

**The object** (sponsor +0x10..+0x6B): four flames of {t, size, roll, rate, on} (0x14 bytes each from +0x10), the
strength's last state (+0x60), the latch (+0x64) and a random seed (+0x68, 0x54321098 at the start, all flames off).

**A step** (RaceCarModel::vf3 0x390C90 steps it by 1/60 s a frame): the strength s (0x3F33A8: the car's chance while
the shift's moment is set, else 0); *rising* = s > 0.1 now and not last step (the state is kept). On a rise a random
number r is drawn, and the rise starts nothing when s < r. Then for each of the four flames in order:
- an **on** flame: t += step × rate; past 1 it goes off (t = 0).
- an off flame, on a rise that starts: on; rate = 1 / (0.1 + 0.1 r₁) (it lasts 0.1 .. 0.2 s); t = −rate × (0.01 + 0.02 r₂)
  (it shows 0.01 .. 0.03 s late); roll = 360 r₃ degrees; size = 0.8 + 0.4 r₄; the latch set. (r₁ .. r₄ drawn in that
  order, so every flame that was off starts together, each with numbers of its own.)

The latch is read and cleared by the sound (0x3D6F30, from 0x3B6B78).

**The random number** (0x578598 on the seed): seed = seed × 17 + 17 (32 bits); v = seed xor (seed rotated 16 bits);
the float is v / 2³² with the bit after v's top bit dropped: for v's top set bit h, 2^(h − 32) × (1 + m), m the bits
below h − 1 as a fraction of 2^(h − 1), kept to 23 bits (0 for v = 0). Always under 1.

**The draw** (0x452AC8 through RaceCarModel::vf28; the model set `race/after_fire.mdl`, loaded at 0x3EFB78): the car
info's exhaust ends (+0x38), end i showing flame i mod 4 (its t, size, roll); nothing for a flame with t ≤ 0. Two passes,
with the same callback (GT4Model::CarModel::AfterFireCallback, 0x452F28): asked for id 0 it answers int(6 t) and sets the
morph weight (0x35 / 0x4C: the render state's +0xC30) to 6 t − int(6 t), clamped to 0 .. 1.
- **The flame** (model 0): in the body's frame (the car model's own matrix), moved to the end's position, turned about
  y by atan2(dx, dz) and about x by −asin(dy) (degrees, d the end's direction), so the model's +z runs along d, then
  about z by the roll, scaled by the course's flame size (`Env0` +0x17C4) × size. The model: a flame along +z from
  the end; its program switches on id 0 between six shapes (0 .. 5), each with two key shapes it blends by the morph
  weight, each frame's second key its next's first, so over its life the flame grows smoothly from 0.04 m long to 1 m
  (0.07 m to 0.34 m to a side).
- **The glow** (model 1): in the car's ground frame (the sponsor's vf8 point and vf7 angles: the body's axes at the
  point a film's CPRM virtual 8 gives, under the body), lifted 0.02 m with the depth bias the shadows take (0x452418),
  moved to (x, 0, z) of the end, turned about y by atan2(dx, dz) only, scaled by the course's glow size (`Env0` +0x17C8)
  × size. The model: a quad on y = 0, 1.12 m across, from 0.19 m in front of the end to 0.94 m behind it, with six
  shapes (6 .. 11) chosen and blended the same way (the same quad in each).
- Both under the course's flame color, `Env0` +0x17B4 .. +0x17C0 (RGBA; 0x8465C8, set at 0x398718), the sizes at
  0x8465D8 / 0x8465DC; when the RGBA is all 0 the six values read 1 (0x397C38). Every course on the US disc looked at (Tsukuba,
  Nürburgring, Deep Forest, Seoul, Grand Canyon, High Speed Ring) has 0.52, 0.47, 0.45, 1 and sizes 1, 1: about 1 under
  the race picture's scale of 2.
- Both models' programs set the blend to ALPHA 0x48 (Cs × As + Cd): the flame and the glow add to what is behind.
- (The race view here: the flames are stepped by each car's sound (`CarSound`, once a 1/60 s step, and again from their
  start in a replay of the run, from its recorded inputs), so the flame drawn is the one heard; the glow's ground frame is the plane on the road under
  the wheels that the shadows take; the morph weight in 8 steps; the course's color multiplies the vertex
  colors. ✔ By picture: the Camaro LM Race Car's two side exits and the M3 GTR's right one at Tsukuba, on upshifts at
  full throttle, the flame and its glow on the road for about 0.15 s. Not compared with the original's picture.)

### What a car's script reads

31 of the 807 race bodies carry a script (header +0x5C; the body's program runs it with 0x43
before the shapes that use its registers). The header's table at +0x54 names the set's
registers (`u32 name, u16 count, u16 first register`, sorted by name), the table at +0x4C the
values it wants from the game, by name (`u32 name, u16 count, u16 index`). A car offers eleven
(program table 0x6AAB70); the script reads value i of that table with its opcode 0x12 and the
operand 0x8000 + i.

| Name | Value | Bodies using it |
|---|---|---|
| `brake` | the simulation's brake value (float, 0 = off) | 27 |
| `taillamp` | the brake ramp, 0..1 over four frames | 0 |
| `timezone` | the lamp level (int: callback 7's value) | 0 |
| `time` | the model's time in milliseconds (int, CarModel +0x34): trunc(1000 x 1/60) = 16 more a frame (RaceCarModel::vf3 → 0x4511E0 → 0x451110) | 4 |
| `engineRPM` | engine speed: in a race the vehicle's vf23 (RaceCarParamSponsor 0x3D75C8: int(F +0x738), the race display's), set by RaceCarModel vf22 → 0x451AB0; 0 in a showroom (ShowRoomCarParamSponsor::vf23) | 2 (`benz0001`, `dmlr0001`) |
| `pedalLeft`, `pedalRight` | the driver's (RaceCarModel::vf31 0x391068 → 0x451578, from the posture's block +0x54 .. +0x5C that 0x3B1DB0 fills): cockpit style 1 (kind 0x0A) both the record's +0x14 (the throttle's follower, 0x405470) less up to half on the side the wheel turns to; style 3 (lever kind 3) the record's +0xD8 and +0xC8 (the gear change's second and third lever turns over 0.0873, 0x412C78); otherwise 0 (as made, 0x450980) | 2 (`dmlr0001`, `nike0001`) |
| `steering` | the steering value (callback 5's morph weight) | 0 |
| `steering_rot` | the steering wheel's angle, radians (callback 8's) | 0 |
| `dirtiness` | the car's dirt (the body's draw also sets a render value to 1 - it 🔎) | 0 |
| `wing` | the first moving-aero value (callback 6's) | 0 |

- **Brake lamps by script** (27 race bodies, `car/lod`: `ac__0014`, `bmw_0002`, ...; 21 menu bodies, `car/menu`): registers
  `gtalc<n>` and `gtala<n>` per lamp; the script sets `gtalc` to 1 and `gtala` to 1 while `brake` is above 0, else 0, and
  the program draws the lit lens under `0x54 gtalc, gtalc, gtalc, gtala`: a colour scale whose alpha switches the lens on.
  The scale stays in force for the draws after it until the next one (the game keeps it in one place, 0x70002AF0, and
  sends it with every draw): on 10 of the 27 bodies the program goes on from the lens to shapes drawn without blending
  under the same scale. The AC 427 draws its rear plate (shape 98, texture set 5) that way, at every level of detail.
  With the scale's alpha 0 the lens shows nothing, and those shapes show as they do with the brake on: ✔ the original
  (PCSX2, Tsukuba, chase view) shows the AC 427's "427" plate with the brake off and on, only the lenses changing.
  Here each body is built with the registers its script gives with the brake off and on (`mdls::still_registers`); a
  draw under a colour scale whose alpha is 0 is left out when every packet of every shape it draws blends (the packet's
  GIF tag, PRIM.ABE), and kept otherwise (`mdls::to_gtm1`). ✔ The BMW 120i's and the AC 427's lenses lit only while
  braking; on all 27 bodies the brake off and on draw the same unblended triangles (`disc_brake_lamps_by_script_keep_opaque`).
- **The cars with a script** (`gt4tool car-scripts`; 1,691 car files, 8,366 model sets, 57 with a script on 31 models):
  the brake lamps above (reading `brake`); the pace car's band (`niss0088`, `time`); `benz0001` (`engineRPM`, `time` →
  three turns, 0x48); `dmlr0001` (`engineRPM`, the pedals, `time` → two morphs and two turns; its menu body the turns
  only); `nike0001` (the pedals, `time` → two morphs). No script reads `timezone`, `steering`, `steering_rot`,
  `dirtiness`, `wing` or `taillamp`.
- **The pace car's light bar** (`niss0088`, `r34_gtr_v_gtcolor_pc_01`): its script sets `builtin_tw0` = (time mod 1000) /
  1000 (and `builtin_br0` 0), the weight of a 0x4C morph whose second key moves the u of a band of 14 vertices around the
  bar's middle box (x ±0.21 .. ±0.29, y 1.27 .. 1.35, z 0.30 .. 0.40; nearest level of detail only) by +2: a 32 x 16 beam
  picture swept across it twice a second; from behind the band shows little.
- **Moving parts** (`benz0001`, `dmlr0001`, `nike0001`; `gt4tool car-scripts <disc> --show car/lod/<file>` lists a set's
  program and its registers frame by frame): registers `builtin_ra<n>`, `builtin_rx / ry / rz<n>` (an angle in degrees and
  an axis, command 0x48) and `blend_tw<n>`, `blend_br<n>` (morph weights, 0x4C, clamped by the script below 1; a 0x4D switch
  picks the key shapes, 0 here). The programs turn a part in its own frame: push, translate to the pivot, push, 0x48, push,
  translate back, the shapes. `benz0001`: three turns, each step the angle less 0.06 x `engineRPM` degrees (36 a step at
  600 rpm), wrapped to -360 .. 0: the horizontal flywheel about y at (0, 0.459, 1.076), and about x the crank at
  (0.098, 0.691, 1.077) and the pulleys and belts at (0, 0.246, 0.129). `dmlr0001`: two turns the same way about x (at
  (0, 0.257, 0.98) and (-0.004, 0.246, 0.27)) and two morphs, `blend_tw2` from `pedalLeft` and `blend_tw3` from
  `pedalRight`. `nike0001`: two morphs, `blend_tw0` from `pedalLeft` and `blend_tw1` from `pedalRight`. Neither car has a
  driver: the pedals come only through RaceCarModel +0x1670, which 0x3B5700 sets for cockpit kinds 1, 2, 5, 6, 7, 0x0A,
  0x0E and 0x0F or a car with its own driver set (0x38FE30), and both are kind 0 without one. So their pedals stay 0 and the
  morphs at their first key (the Daimler's lever kind 3 would take the gear change 0x412C78's levers; of the 807 race cars
  only `benz0001`, `dmlr0001` and `ford0013` have lever kinds 3 to 5, all cockpit kind 0). In a showroom the engine
  speed is 0: nothing turns.
- **How they are drawn here** (`CarVisual`, `mdls::register_reads`, `Scene::turned`): each register turn's shapes (those
  drawn from the command until the stack level it turned is popped) are a model of their own, drawn in the body's frame
  times P⁻¹ R P, R the command's matrix from the registers and P the program's matrix just before it (the shapes are
  decoded with the turn left out, at v P; turned they stand at v R P). The shapes the blend weights move are taken out of
  the body into a band with their vertices at each weight's 1. Every car has its own state (`CarVisual::Motion`: the
  script's cells, the model's time, the turns, its band), stepped with the car's brake, engine speed and pedals each frame
  shown, in races and replays (whose records keep the engine speed); the menus draw the parts at rest. ✔ By picture: the
  Benz's flywheel, crank and pulleys turn step by step at the start's 100 rpm, in place (benz/fly.png, diff.png in the
  round's notes); the Daimler's front pulley turns.

The script's two "ask the game" opcodes (0xC0, 0xC1) go to the callback's third and fourth
entry points, which a car leaves at their defaults (0).

### The driver in the car (+0x34)

Code: `src/gt4r/race/driver_figure.*`, `gt4tool race <disc> driver <model>`.

**Which set.** The car's own set (+0x34, on 801 of the 807 race cars; 0x38FE30 gives it to the
car's `RaceDriverModel`, a `HumanModel`, at RaceCarModel +0x5E0, and to a second one at +0xE20 for a
co-driver). On most cars it is a 3,464-byte set: one dark head-and-shoulders board (R34: 27
vertices, 0.5 m wide) whose symbol `CRANIUM` = 0 draws it at the skeleton's node of that name;
the ten single-seat racers (cockpit kind 0x11, `pscl0001`, `audi0015`...) carry a whole figure:
`SKINNING` = 0 (the suit, by the bones), `SCAPULA` = 1 (empty), `CRANIUM` = 2 (the helmet). A car
without a set (0x3B5438, by the info block's cockpit kind) takes a file of `character/`: kind 1
one of {driver2, driver, driver3} by the car's figure number mod 3, 2 driver4, 5 and 7 classic1, 6
classic2, 0x0A driver_nike, 0x0E driver, 0x0F driver_mtr with a co-driver, else driver_nike;
other kinds none (0x20 never comes here: those cars have their own set). On this disc only
`cthm0001` (kind 1) and `toyt0030` (0x0F) go that way, and the open bodies of `car/open/` (none has a set; the MR-S's
is kind 1, its roofed body's a board of kind 0x20). **The figure number**: RaceBase::vf38 passes RaceCarModel +0x345C when
it is 0, 1 or 2, else -1, and then 0x3B5438 takes the car's slot (+0x14) mod 3. Every car is made with +0x345C = 2
(0x3B4BD0); Arcade's single race (0x111498) and 0x112620 set the player's car to 2, the other race launchers to the game
object's byte +0x3D0 (❓ not traced), a replay to its record's. So kind 1 is `driver3` (the orange and red suit and red
helmet), as the original shows on an open MR-S at Tsukuba; `driver` and `driver2` wear white. `character/driver.mdl`: five models,
`RHAND_BONE` 0 and `LHAND_BONE` 1 (the gloves), `SKINNING` 2, `CRANIUM2` 3, `CRANIUM` 4, 20 bones.
**Cockpit kind 0 with a set of its own** (`nike0001`, the Nike One; `ford0013`, the Model T, which Single Race refuses):
0x3B5700 sets RaceCarModel +0x1670 for them (0x38FE30 succeeds), and 0x403260 resets the driver's record and stops there
(it steps nothing for kind 0). ✔ Yet the original draws no driver: PCSX2, Arcade Single Race at Tsukuba, the Nike One in
the opening TV shots and in the chase view, no figure at the seat (-0.30, 0.38, 0) the parts block gives nor anywhere
above the shell. 🔎 What keeps it from drawing is not read; ours draws none for kind 0 (`figure_class`), which matches.

**The skeleton** (HumanModel +0x10, the "pdiRiderman" body library 0x414000-0x424000): 20 nodes,
names in program table 0x622A50: PELVIS, L/RTHIGH, L/RSHANK, L/RFOOT, LOWER_SPINE, MIDDLE_SPINE,
SCAPULA, L/RUPARM, L/RFOREARM, CRANIUM, L/RCLAVICLE, L/RHAND, NECK (`_BONE` on the limbs); node i
at the skeleton + {0, 0x70, 0x110, 0x1B0, 0xC0, 0x160, 0x200, 0x250, 0x2A0, 0x2F0, 0x360, 0x400,
0x3B0, 0x450, 0x4A0, 0x4F0, 0x540, 0x590, 0x5E0, 0x630} (0x41A988): f32 x3 position, then a unit
quaternion (x, y, z, w) at +0x10 (to a matrix by 0x4875B0), **in the car's frame**. It is built
(0x419F80) from 15 sizes in every driver set's extension record 0x800000 (the same on all:
0.177, 0.4513, 0.469, 0.25, 0.01, 0.1239, 0.16, 0.112, 0.0797, 0.1416, 0.1505, 0.39, 0.292, 0.262,
0.0974) and record 0x800001 (two floats to +0x708 / +0x70C, else 0.5 / 0.25). The bones of a set
are matched to the nodes by name (0x3B0D18); a model named by a symbol is drawn at its node's
matrix (0x3B1070), the skinned model by the palette (node x inverse bind); the extra symbol
`CRANIUM2` (0x6219C0) is drawn by the CRANIUM bone's palette matrix (its coordinates are the
stored pose's, like the skinned model's).

**The posture** (`race/driver_posture.*`, `posture_solver.*`, `posture_hands.*`, `posture_math.*`): each frame
StandardComputeDriverPostureCaller → 0x3B19F0 → 0x3B2568, with a flag that is 1 in a race (RaceCarModel's virtual 30,
0x390F70 → 0x38DB30). The class of a figure by the cockpit kind (0x38D710 ...): 0 none, 0x10 / 0x11 *torso* (the
single-seaters), 0x20 / 0x21 *board* (the closed cars' head and shoulders), else whole.
- **A board sits still**: one posture when the car is made (0x3B4040: hands on the wheel, feet on the pedals, the eyes 5 m
  ahead), in the car's frame. ✔ Every bone of the six closed cars of `03-race/state_before_first_corner_chase`. Its draw program turns culling off (GTM1 command 0x2E), so the board shows from behind as well as from the front and sides; ours keeps that (`DriverModels`, `program_cull`).
- **A torso moves** (0x3B2708), in the **course's** frame: the legs off, plain hands on the wheel, no twist of the body, the
  head by the gaze. So the feet keep (+-0.089, -0.920, 0) in saved states, as if never posed, and the upper body holds places
  in the course.
- Its inputs: the car's geometry, the parts block (NormalCarGeometry: wheel +0x00, column +0x0C, the wheel's radius +0x18,
  pedals +0x1C, seat +0x34, recline +0x40, lever +0x4C, its pivot +0x58 and scale +0x64, its kind +0x6A, +0x6C, +0x78, +0x7C,
  the co-driver's seat +0xC4; SpecialCarGeometry's and MTRGeometry's own numbers for kinds 0x0A and 0x0F); the tuning object
  0x846468 (0x44F5A0; its cockpit offsets are zero); the driver's record, two kept a step apart (car +0x9A0 + 0x370 x seat,
  +0x160 and +0x260) and blended by the frame's time (0x386818 with the wheel's and hands' round-trip rules of 0x403BD8);
  the car's place and turn.
- The solver 0x416FD8 → 0x4173B0 → 0x41CB20 / 0x41D140 / 0x41E678 / 0x41EFE0: pelvis, spine, clavicles and arms to the
  handles, legs to the pedals, neck and head to the gaze, on quaternions (0x4872xx .. 0x4895xx) in the program's order of
  operations, EE floats.
- A figure shows while the view's size factor / depth / 420 is 0.025 at least (0x3B1750, the set's record 0x800001 beside it).

✔ `gt4r_diff <disc> posture <eeMemory.bin>...`: the program's own routines run on saved states' memory against ours, 264
solves in eight states (36-driver-sky's Chaparral 2J, Pescarolo C60 and MGF, 25-sound-cars, 20-race-chase): every bone and
every input bit for bit. (The program leaves two floats of `wrist_phase` unwritten; not compared.)

**What the driver does** (`race/driver_state.*`; the record's step 0x403260, every simulation step; the newest record is
+0x160, the one before it +0x260; the filters +0x40, the hands' states +0x30):
- *the wheel* (0x403F90): -0.4 x the steering command's follower (F +0x664), 480 degrees each way (90 in a car with a yoke,
  lever kind 1); its rate kept over four steps;
- *the hands* (0x410E60 → 0x40FC78 a hand): with the wheel until the end of their turn (2.98 / 2.83 rad less a tenth of the
  wheel's rate, the outer sides the longer); then to a new place on the rim, near the top while the wheel turns under half a
  turn a second, across it when faster, the way over or along the rim by where the other hand is, at 1.1 x the wheel's rate
  (14.05 .. 28.1 rad/s) x a table over the way (0x622A20); the other hand follows beside it (1.885 rad). Hands a quarter
  turn apart for 0.25 s, or crossed for 2 s, go back (0x411150);
- *the elbows* (0x406388) and *the clavicles* (0x4053A8) by the hands' angles;
- *the body* (0x40D0A0: the seat's velocity and acceleration from step to step, turned into the car; springs of 90 with a
  damper of 20, a push under 3 m/s² none, over a cap of 4,000 (along) or 1,000 (across) x the step kept for later): the nod
  (0x4043C8: +0x0C 0 .. 5 degrees from a rest of 1.25, +0x04), the lean (0x404890: +0x08 toward what is down for the seat,
  4 degrees at most, +0x00, +0x64, +0x68), the heave (0x4051E0: +0x10, 2 cm off the seat at most).

- *the gaze* (0x40DDC0, `race/driver_gaze.*`): the record's +0x58 .. +0x60, the place looked at in the car's frame, follows a
  target (filters +0x7C .. +0x84) on springs per axis (k 50, damping 14.14; a co-driver 25 and 10; the speed at most 7.5 m/s):
  the point 2.5 m from the eye (the seat + 0.8 m up) toward the target, held within 60 degrees of straight ahead (beyond 178
  degrees straight up the cone's side); on a run's first step it is put there at once. The target in the usual state (the ints'
  +0x1C = 1): the computer driver's aim (0x350CE8: the driver object's F +0x61C / +0x620, the height where the car was put on
  the road), relative to the seat in the car's frame (0x40DA48): within 60 degrees of ahead as it is, else turned onto the
  60-degree edge, none if more than 45 degrees behind the side; its height to the eye's within 15 degrees left alone, at most 30
  beyond. Without an aim, or when the wheel has stood within 2.5 degrees for 2 s with the aim more than 5 degrees to a side
  (the tuning object's +0x70, +0x74, +0x6C), the place 6.25 m ahead of the seat turned by the front wheels' mean angle (30
  degrees at most). ✔ `GT4R_POSTURE_GAZE=1 gt4r_diff <disc> posture <states>`: the car run on at 30 m/s, 1,680 steps of six
  figures in four states (36-driver-sky's Chaparral 2J and Pescarolo C60) with the program's aim, place and target bit for
  bit. Not ported: the glances (states 0, 2 to 11: slow or stopped it looks aside, at random one way, at the car nearest for a
  while, at random moments a short look away, the LCG 0x900D309 of the step's seed).
- Here the aim is our computer driver's (`sim::ai::Field`), 🔎 at the car's own height.
- *the gear change* (0x411FB0 → 0x412018, `race/driver_gear.*`, `DriverState::gear_step`; the driver's figure, not a
  co-driver's nor a head-and-shoulders board's, of a car whose lever layout is of kind 1 or 4). The layout is the car's
  +0x1080 .. +0x108C, set at the race's set-up (DynamicsConductor::vf28 → 0x385410 → 0x446178) from the car's `GEAR` part:
  +0x2C the kind, +0x2A (s8) the first gear's slot, +0x2B (s8) reverse's slot, +0x24 the forward gears. The lever's place
  for a gear (0x411EB0): kind 1 a gate, slot s = the gear (at most the forward gears) + the first slot - 1, reverse its slot;
  x = ((s - 1) / 2 - 1) / 2 for s over 0, (s / 2 - 2) / 2 else (integer halves toward 0), y 1 for odd s, -1 for even; kind 4
  x 0, y 1 for reverse, -1 forward; other kinds 0, 0. The record: +0x1C the hand (0 on the wheel, 0.5 on the lever, 1 back),
  +0x20 / +0x24 the lever, +0x28 / +0x2C the grip's turns, +0x30 the left foot; the filters +0x1C .. +0x2C their rates,
  +0x6C the rest at the lever, +0x70 the lever's wait, +0x78 the wheel's hold-off; the ints +0x00 the gear the lever is in,
  +0x04 the car's gear, +0x18 the phase. The phases: 0 on the wheel: a gear that the lever puts elsewhere (kinds 1 and 4)
  → 2, a reach → 1; 1 / 2 (a hand past 0.5 mirrored) → 3 / 4; 3 / 4 the hand at the table 0x622A20 (0x4145C8) over twice
  its place x 1 (a reach) or 2.5 (a shift) until 0.5 → 5 (no shift) or 6; 5 at the lever (the grip it would take, 0x411628
  on a copy) → 6 when the gear changes; 6 the lever along the gate (0x411628: a sixth of a second's wait, then off the
  gear's column to the middle row, across, and along the column; springs 60 with damping 3 when 0.75 or more from the
  middle and 30 undamped across, at most 30 and 15 a second; the grip 0.7854 rad across the rows, 0.0349 rad across the
  gate) → 7 there, the gear held; 7 the hand rests 0.5 s (the tuning object's +0x30) → 8 (mirrored under 0.5) → 9 back to
  the wheel at the table x 0.5 .. 0.8 (0.0955 x the grip angle of the hand on the lever's side + 0.5) → 0 at 1. From 3
  .. 9 a gear the hand has not put in → 2, a reach → 1; no shift and no reach at 3 .. 5 → 8. The grip: springs of 1,520,
  damping 80, within 0.7854 and 0.0349 rad. The left foot (5 a second): 1 while the race's countdown holds a car stopped
  (0x40D588: the seat's speed ahead under 0.5 km/h), else 5 x the hand over its first fifth, 1, and down again over its last.
  The hand is the left when the lever is left of the seat (CarGeometry vf18 < vf2).
  *The reach* (0x40CA58, lever kind 1 only): a want to shift soon, while the wheel has stood within 18 degrees for a while
  (+0x78: 1 past it, less a quarter a second; 0x40D5C8) and not stopped in the countdown: with the shown engine speed r =
  int(car +0x738) (0x350ED0: a spring of 1,000, damping 50, after the rpm F +0x4FA; 0x350EB0 at the start), the up-shift
  U (0x36BEE0; 99,999 in reverse and top gear) and the gear's down-shift D (0x36BF28; -99,999 under second): an up-shift
  near in first r > U - 1,000 with the throttle pedal over 0.2, in the others r > U - 300 over 0.7; a down-shift near: in
  the gear 0x36BF68 gives at the lesser of the computer driver's two target speeds (D +0x24, +0x28) r < D - 1,000, else
  on the throttle r < D, off both pedals r < D + 500, on the brake r < D + 1,000 (and that gear lower: more than one).
  *The hands' hold on the rim* (0x4113B8 → 0x4104B8, record +0x80 / +0x84, 0 .. 1 at 5 a second): the hand on the lever's
  side of the wheel (in the cockpits but kinds 0, 0x0F, 0x10, 0x11, 0x20) lets go while the phase is 1 .. 8.
  ✔ `gt4r_diff <disc> gear <state>`: 13,147 calls of 0x411EB0, 0x40CA58 and 0x411628 on drawn inputs equal; `gt4r_diff
  <disc> posture <states>` with `GT4R_POSTURE_GEAR=1` (the gear, engine speed and pedals driven; `GT4R_POSTURE_LAYOUT=
  1,1,6,5` another layout put in): the Chaparral's and the Pescarolo's 1,440 steps in each of four layouts, every phase,
  equal bit for bit, and the posture (its inputs and its 20 bones) on 204 records taken in the change. Of the race cars
  only three have a moving driver and such a lever: `cthm0001` (the Caterham Seven Fire Blade, kind 1), `auni0001` and
  `chap0002` (kind 4); the head-and-shoulders boards (most closed cars; 41 cars have a stock gearbox of kind 1) never run it. Seen: the
  Caterham at Tsukuba shifting first to second, the left hand on the lever's knob at 0.5. Here the shown engine speed is
  kept beside the driver (`RaceWorld`), the target speeds are our computer driver's (`Field::least_target`; none in a
  replay); the hold-off by the countdown is our session's. Not here: lever kinds 3 .. 5 (0x412C78, 0x413FC8, 0x414130;
  cockpit styles 3 .. 5, which only three kind-0 cars have), cockpit styles 1 and 2 (the lying and the MTR cars, whose
  gearboxes are of kind 0).

✔ 1,920 steps of the Pescarolo, the Chaparral and their like in four states, the car shaken and turned and the follower swung
from lock to lock
(`gt4r_diff posture`): every field of these bit for bit. Not ported: the gaze's glances,
the eyes, the right foot; the
other cockpit styles (motorcycles and lever cars) keep the rest. Here the follower is of the front wheels' mean angle (the
same in a replay); the program's is of the steering command.

### Paints in the database

A `VARIATION<language>` row (52 bytes; a car's rows share the id that its
`CAR_VARIATION_<language>` row holds):

```
+0x00 u32 string number   (the same on all of a car's rows; +0x08 repeats it) ❓
+0x04 u32 paint number, from 1: Pat0's paint (number - 1). The rows are not in order
+0x0C u32 string number: the colour's name
+0x10 f32 x4  the body's box in mm: height above y = 0, width, length ahead of and behind
              the origin (R34: 1243.9, 1779.8, 2262.8, 2335.1)
+0x20 f32     ❓ (R34 2.01, the Miata 1.65)
+0x24 4 x {u8 r, g, b, u8 kind}: the colour chips, up to four (kind 0: none after the
              first; 1 and 3 seen on single colours ❓ plain / metallic)
```

Checked on the R34 (`niss0021`: 7 paints) and the MX-5 (`mazd0039`: 4): the palettes of Pat0
paint (number - 1) average to the row's chip (R34 paint 2: chip 18 23 62, the blue).
❓ How a race picks an opponent's paint (`ENEMY_CARS`) has not been read.
