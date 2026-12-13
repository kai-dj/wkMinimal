# wkMinimal – research notes

These are the working notes from development, kept as they were written (English, dated, with the
test results of each step). They are the most useful part of this repo if you want to learn how the
module finds its way around WA.exe. Addresses are for **W:A 3.8.1** (CD = Steam), relative to the
image base 0x400000.

# Goal (aik, idea 2026-11-27, started 2026-12-02)

No decorative graphics: everything drawn as what the game really computes with, as flat shapes –
worm = its hitbox in white, land grey, water a blue line, projectiles red … Side project next to
wkHatFun (replaces WMP as the "research for fun" track). Many steps can be automated (sprite
replacement at load time, shapes from the game's own data).

# Step 1: water (DONE in code 2026-12-02, untested in game)

The water fill is drawn through the game's DrawRect (3.8.1 `0x541F40`):
`__fastcall(queue, 0, layer, x1, y1, x2, y2, colour)`, coordinates 16.16, ret 0x18.
`Water=line` replaces it by one line at the water level. Bubbles can be removed at load time.

- 2026-12-02: line tested by aik („sehr nice“); water colour value = palette index 0x78 (120).

- **Hatching** (`Hatch=1`, `HatchSpacing=10`, `HatchDepth=1000`): 45° lines below the water line via the
  game's DrawPolyline (0x541DD0, the rope; same palette colours) – one zig-zag: down a hatch line,
  1 spacing along the bottom (`HatchDepth` px down, meant to be off screen), up the next one, 1 spacing
  along the water line; chunks of ≤ 128 points (render queue is a fixed buffer). Grid fixed in world
  x (no crawling when the camera moves). No layer argument → in front of land like the rope.

- Test checklist (aik): water as a line on every detail level; line moves with rising water
  (sudden death); worms/objects sinking still look right; log shows the water colour value
  (`water rect … colour 0x…`) → then pick a fixed blue for `LineColour`.

# Step 2: flat land (DONE 2026-12-03, tested by Claude via replay export – `land-flat-test.png`)

`[Land] Land=flat`, `LandColour=RRGGBB` (default 808080). No sprite or bitmap is touched: palette \#3 (display
+0x311C+12) holds every colour of the map (land, its texture, the edge/grass – max. 112). The palette object marks
changed slots itself (+0x404 per slot, +0x708 for the palette – set by the colour → slot function 0x5412B0 in 3.8.1)
and the display uploads them; so once per frame (from the DrawRect hook) every used slot is set to `LandColour` and
marked. Result: the land is one flat silhouette; craters and new land stay grey (same palette). Log: `land: 112 of 112 map colours set to …`. Side effect to keep in mind: anything else drawn with palette \#3 colours turns grey too.

# Hitboxes – what is definitive, where to find it

- **FOUND 2026-12-02: `Gfx.dir\masks.img`** holds the collision shapes as pixels (512×64, 1 colour,
  Team17-compressed) → `tools/masks.py` writes `masks.png` + `masks.txt` (ASCII). The worm mask is
  the 9×16 shape from worms2d.info *User:Etho/Physics Engine* (aik's hint, private research there –
  matches pixel for pixel). Other shapes (circles, rounded boxes, diamond, dots 6/5/4/3 px, three
  tilted shapes each above a worm mask, a 101 px bar …): which object uses which is still open →
  find the code that cuts masks.img into pieces (offsets per mask) in Ghidra.
  2026-12-03: `masks-sheet.png` (21 shapes, ×10, numbered with size and position in masks.img) +
  `masks-overview-x8.png` (whole sheet). Lead for the assignment: every game object has `MaskIndex` at +0x38
  (`CGameTask`, Project X type `CGObject`) → a small logger (class, sprite, MaskIndex per object)
  maps shape ↔ object without reading the cutting code.
  **Tried 2026-12-03** (`[Research] Objects=1`, walks the task tree from a worm's RENDER<sub>SCENE</sub>; 7 replays): MaskIndex =
  Land 1, Mine 2, Missile 2, Worm 3, Oildrum 9 – missile and mine share 2, so it is **not** the masks.img shape number
  (rather a collision group). Next lead: masks.img is loaded at 0x56E8E8 (3.8.1, relative to base 0x400000) and handed to
  a 0xB64-byte object built by 0x57ACB0 (also stored at game+0x4CC) – that object cuts the image into shapes.
  aik's guess: \#9 = the thought bubble (T key), \#10–13 = its small trailing bubbles → masks.img is "shapes to fill",
  not only collision.
  **Solved 2026-12-03** (static: `ConstructDDGame` / `Landscape_CutMasks` 0x57BD20; dynamic: logger searches every object
  for the mask pointers, 5 replays): the collision mask of an object sits at **+0xDC** (pxdata's unclear "ColMask").

  | mask (rect in masks.img, anchor) | stored at | used by |
  |----|----|----|
  | \#3 7×5 (45,7)–(52,12), anchor 48,9 | DDGame+46C | **mine and projectiles** (class 8, 11) – aik guessed right |
  | \#2 9×16 worm, anchor 17,19 | DDGame+470 | worm (class 18) |
  | \#21 20×27 "shield", anchor 495,22 | DDGame+488 | **oil drum** (class 30) |
  | \#4 circle 19×18 | DDGame+474 + Landscape+8C | not seen yet |
  | \#1 24×29 (0,32) | DDGame+478 | not seen (crate? – no crate in the test replays) |
  | \#20 bar 101×18 | DDGame+484 | not seen |
  | 1-px at (0,0) and (45,7) | DDGame+47C/480 | not seen |
  | \#6 vase, \#7 square, \#8 diamond, \#9 "bubble", dots \#10–13, 32×32 cells (256..352, 0..64) incl. \#14/16/18 and worms \#17/#19 | Landscape+90..C4 | land functions; no object holds them |

  Unused in masks.img: worm copy \#15 (cell 256,32) and \#5 (3×3 at 65,0).
  The landscape set is owned by the land, not by objects – speaks against the thought bubble for \#9 (HUD), but not
  proven. Next: hook the function that consumes a mask object (reads +0xDC) and log mask pointer + caller → covers
  the landscape set too. Logger output: `research/maskrefs-all.log` (high offsets are neighbouring objects – ignore).
  By-product: CTaskMissile vtable = 0x664438 (class 11). WA.exe is relocated
  under Wine (run-time vtables at varying bases) – addresses in our notes are relative to 0x400000.
  Etho's page also: g = 0.24, 50 fps, friction 0.96 (0.99 low gravity), climb 14 px / decline 13 px,
  fall damage after 142 px, "Wormmask = SpriteX + 25, SpriteY + 21" (mask offset in the worm sprite?).

- **Projectiles**: per weapon `collision_radius` (16.16) in the weapon table (WormForge
  `crates/weapons/src/wep.rs`: offset 0x48, cluster 0x10C) → exact, readable at run time.

- **Landscape**: collision = the land bitmap (`CColMask`, 1-bit masks, see `projectx/pxdata.txt`)
  → "land grey" = draw the collision bitmap itself, exact by definition.

- **Worms**: shape = masks.img (above); still open: how it is positioned per frame – start at `CEnv::CheckCollision(Ex)` (3.6.31 `0x4D37C0` / `0x4D37F0`,
  map to 3.8.1 via the Ghidra version tracking) and the worm constructor (`CTaskWorm`, vtable
  `0x6644C8`); probably a radius/box in the object (`CGObject` fields). Rope research already has
  the worm–land collision call `0x4FB9D0` (from aik's ninja-rope research).

- **Mines, barrels, crates**: `CMineParams.Radius` (PX types) and object fields – same search.

Draw the shapes with the game's `DrawPolyline` (the rope's line) or as DrawRect.

# Step 2b: crater rims and sky (2026-12-03)

aik's first game with flat land: destroyed land looked grey too. Cause: palette \#3 holds land, soil texture
**and** the sky gradient → all three were grey. Now (`classifyLand`, once at the first worm render, before any crater):

- sky = the smooth run at the end of the used-slot list (16 colours on aik's map) → untouched;
- soil texture = Landscape+0x90C (CBitmap 256×256, 8 bit, pixels = slots), land image = Landscape+0x910
  (CBitmap, map size 1920×696) – the game draws the land from it and cuts craters into it;
- the land shares all soil colours (near black) → land pixels in soil colours are moved to a pure land slot,
  the soil texture is pointed to one slot → that slot = `HoleColour` (default 282828), all other slots = `LandColour`.
- Palette \#3 was full (no free slot, +0x504 = 0) – hence the remapping instead of a new slot.

Tested on aik's replay (2026-12-03 17.55.39) ✓. Fully destroyed land shows the sky (as in the game).
Ideas: `HoleColour` = sky colour ("rims vanish"), force low detail level (background layers).

# Step 3: detail, new land, objects and worms as hitboxes (2026-12-03 evening, aik's 2nd test game)

Tested headless on `2026-12-03 18.26.55 [Offline] …` (bow, girders, mines, oil drums, crates); picture `hitbox-test.png`.

- **Detail** (`[Display] MaxDetail=0`): detail level = `int` at DDGame+0x764C (0..5, the water code reads it at
  0x505AC5 via `[task+0x2C]`; the detail key adds ±1 at 0x52CEFD). Clamped at every worm render. At detail 5 the
  background decoration (bottles, plants …) is drawn in map colours → looked like land; at 0: black sky, no clouds.
- **New land** (girders, arrows stuck in the land): drawn into the land image in sprite colours → swept every 2nd
  worm render to the land slot (log: "new land pixels", e.g. 51 px per arrow, 1400 px per girder).
- **Masks per object**: CColMask at object+0xDC (`MaskFromImg` 0x57DB20: +0xC w, +0x10 h, +0x14/+0x18 anchor,
  +0x1C… 32 bitmaps, one per sub-pixel shift; get pixel = vtable+0x10). 2nd game adds: crate → \#1 24×29,
  arrow → 1-px mask (+0x480), class 21 "Cross" → 7×5. Landscape masks (`0x57AAC0`) = shape + copy grown by 5 px
  → most likely the stamps that cut holes (shape) and the soil rim (grown copy) – drill, blowtorch, bullets.
- **Objects** (`[Objects] Mode=hitbox`): HandleMessage of mine 0x6643E8, missile 0x664438, arrow 0x664198,
  oil drum 0x664338, crate 0x664298 hooked; RENDER<sub>SCENE</sub> draws the mask with DrawRect instead (filled if ≤ 64 px,
  else 1-px outline), colour = nearest sprite-palette colour to `ObjectColour`. Lost with it: the mine fuse number.
- **Worms** (`[Worms] Mode=hitbox`): the worm's own render runs with every sprite skipped (`DrawSpriteLocal`, pattern
  from wkHatFun, + the wave stub), so name/health labels stay. Skipped sprites tell facing (0x40000 = right) and
  aiming (`crshair*.spr`); the bobbing arrow (`arrowdnb`) and the charge blobs (`blob.spr`) vanish too. Then the
  9×16 mask filled in team colour (+0xFC team, 1-based) or white, and while aiming a red stripe in the aim
  direction (+0x24C: 0x8000 horizontal, 0x10000 up) from 7 px out, 10 px long + up to 40 px with the charge
  (+0x248, 0..0x10000) = the minimal charge bar. Tested ✓ (stripe grows, projectile leaves as 7×5 rect).
- Open: red team vs. red objects (same colour); active worm has no marker any more (arrow hidden); the arrow as
  projectile is a single pixel; mine fuse; flying worms (rope, jetpack …) not checked; hats (wkHatFun) disappear
  with the worm sprites.

# aik's live test (2026-12-03, replay 18.46.56) + fixes

- [x] hitboxes fit, rope, parachute, detail key, girders grey. The 101×18 bar = **concrete donkey** (aik's guess, log ✓).
- ✗ aim stripe invisible live (visible headless, also with wkHatFun in the test prefix) → now also detected by worm
  state (0x67 aiming, 0x68 charging), sprite list 8 → 32, an "aim check" line is always logged (15×) for the next test.
- ✗ team colours: PX "Alliance" (CTaskTeam+0x40) is 0 for all teams in 3.8.1 → colour now from the active worm's
  crosshair / arrow file name (`crshair[rbgypc].spr`, `arrowdn?.spr`), remembered per team.
- New: `Crater=1` – 1-px circle around projectiles, radius = explosion value (launchdata +0x15C, explosion +0x0C,
  field 4 "damage": bazooka 50, another 75) – looks like the crater size, aik to judge.
- Wishes: parachute (and similar states) need a minimal indicator; weapon line first.

# aik's 2nd live test (2026-12-03 evening) – open points

- Aim stripe ✓ visible now. Wanted: an indicator for **maximum** charge (e.g. a tick at full length), so the
  strength can be judged.
- Crater circle: the crater also depends on the charge/power of the shot → radius must become dynamic in the end.
- Team colours still off: crosshairs probably use stronger colours than the name labels → take the label colour
  (find where labels get their colour) instead of nearestSlot of a guessed RGB.
- Idea (aik): **physics test maps** for wkMinimal research – "lab conditions" maps to test things reproducibly.
- Module disabled in the CD prefix after the session (`Enabled=0` in wkMinimal.ini, symlinks stay).

# Plan from aik (2026-12-03)

- **Projectiles next**: red circles of `collision_radius` at the object position (`PosX/PosY` +0x84/+0x88, 16.16),
  their sprites hidden. Way in: walk the task tree per frame (or hook the render message of missile objects
  like wkHatFun does for worms), radius from the weapon data (`CTaskMissile` +0x15C `CWeaponLaunch`).

- **Worms**: only the hitbox shape (masks.img 9×16), white or – switchable – in team colour; a minimal red
  stripe for the aim direction; a minimal form for the charge bar (bazooka etc.).

- No land outline (misunderstanding – aik never wanted one).

- **Detail level**: a real minimal Worms shows no background details even on high detail – force (or behave like)
  the lowest detail level (aik 2026-12-03).

- Craters (aik): fully destroyed land is removed (background shows), the rims of the remaining land get the soil
  texture; with background details part of it also changes the background layer.

# Next steps (ideas)

- sky gradient / background layers / clouds / debris off (ini switches each, "minimalist5000");
- worm hitbox → worm as a white shape (replace the worm sprites at load time or skip + draw);
- projectiles as red circles of `collision_radius`;
- (land: flat colour done in step 2 – no outline wanted)

## 2026-12-13: explosions, collision mask, render budget (summary, W:A 3.8.1 CD)

- **Collision mask**: `Landscape (DDGame+0x20) + 0x914`, CBitmap, 1 bit per pixel, **LSB first**, pitch = width / 8.
  The land picture (`+0x910`, 8 bit) is drawn, the mask is what's solid; they differ at crater rims (soil texture
  painted partly on solid land, mostly where land is gone) and on some maps at decorative pixels. `Land=flat` now
  copies the mask into the picture every other frame (display only – the masks after a whole replay were bit-identical
  with and without it).
- **Crater**: landscape vtable `0x66B208` +8 = `0x57C820` `__thiscall(land, size, x, y)`. size ≤ 100: one of 16
  precomputed stamps (`Landscape+0x8 + (size·15/100)·4`, 23×23 … 211×211) = hole + 5-px painted rim; measured hole
  radius 50 → 49, 60 → 62, 90 → 87, 100 → 100. size > 100 (game version > 5): a circle of radius size (max 200).
- **Damage + push**: `0x4FF390` – `R = (m·size + 2) · 2 px`, Euclidean distance to the object centre (DDGame+0x5C4 =
  vector normalisation 0x5755D0 / 0x575590 by version), amount `size · (R − d) / R` added to the object's +0xD4 and used
  for the push as well → no push-only zone. `0x5506F0` (Manhattan, `(m·size + 1) · 4`) moves something with position
  at +0x40/+0x44 – probably visual particles.
- **Double Damage**: utility (fire type 4 / 0x13 → `0x51E8C0`) toggles bit 4 in the team flag word
  `DDGame+0x4628 + team·0x51C` (bit 0 low gravity, 1 fast walk, 2 laser sight, 3 invisibility, 5 crate spy). At turn
  start (`0x55FDA0`) or on use, the game sets the global multiplier `DDGame+0x5F0 = 2`; turn end → 1. Applied on impact:
  crater (`0x506120` passes 0x5F0·size), worm damage (`CTaskWorm::Message 0x510B40`, after the falloff), push,
  close combat (`0x51DCF0`), CPU estimate (`0x54A130`). Global for the turn – mines and drums too.
- **Dud mines** (`CTaskMine` message `0x5072E0`): when the fuse ends with a worm within 2·power + 10, duds on in the
  scheme and the game's random number says so → +0x138 = 1, fuse/triggered 0, trigger range +0x120 = −1 → never again.
- **Render budget**: the render queue holds 65 220 bytes (polyline = 0x1C + 12·points). wkMinimal hooks the root task's
  message (3.8.1: CTurnGame, `0x55DC00`) and draws its optional lines after the game's own, by priority. Camera centre
  `DDGame+0x8CEC/+0x8CF0` (16.16), view size `DDGame+0x77AC/+0x77B0` (from WormForge).
