# wkMinimal – "absolute minimal Worms" (proof of concept)

A WormKit module for **Worms Armageddon 3.8.1** that throws away the decorative graphics and draws
what the game actually computes with: worms as their 9×16 collision mask, mines and projectiles as
their hitboxes, the land as one flat grey silhouette, the water as a single line. Since 2026-12-12 it
goes further "under the hood": the real areas of gas, fire and explosions, mine trigger zones, crate
types, trails – things the game knows but doesn't show.

![Hitboxes instead of sprites](docs/hitbox-test.png)

> [!WARNING]
> **Research / learning material – not for playing seriously.**
> - It is *hard to play*: no animations, no sprites, no weapon graphics. You see shapes, not worms.
> - It has *cheat potential*: it shows things the normal graphics hide – exact hitboxes,
>   objects behind background decoration, explosion sizes, mine trigger zones, invisible worms' trails.
>
> Use it offline, in replays, or with friends who agree. **Never in league, ranked or high-score games.**

## Online: it announces itself

So that nobody uses it unnoticed, wkMinimal tells the **game room** whenever it is active – when you
enter a game lobby (host or client, also the lobby after a game) and, as host, whenever a new player
joins:

> *&lt;your nick&gt; is using wkMinimal: a research WormKit that draws hitboxes instead of graphics and
> shows what waves and decoration hide. Not for fair games!*

It only talks in the game room (as "greentext", like wkTerrainSync's version line), never in the
WormNET channels.

A lobby line can scroll by unseen when everyone clicks ready fast. So wkMinimal **also says it once in
the game itself**, one second after the start (frame 50), as a normal chat line from you:

> *[wkMinimal] I'm using a research WormKit that draws hitboxes and shows what waves and decoration
> hide. Not for fair games!*

It goes through the game's own message queue – the same message the game builds when you type and press
Enter – so every player sees it and it is **part of the replay**: online, offline and in single-player
games that never had a lobby. It is not sent again when a replay is played back.

So a replay tells you whether wkMinimal was on – a quick check is
`grep -a "\[wkMinimal\]" *.WAgame`. That's a self-declaration, not a seal: nothing in open source can
*prove* a module was absent, and anybody can type the line by hand. It's meant for honest players who
want to be seen being honest – "cheating in the open" instead of hiding.

There is no ini switch for either, and if the module can't find the lobby or game chat functions
(other game version), it **stays completely off**. Yes, the source is open and you could remove the
announcement – but then you've built your own cheat on purpose, which is a different thing from
installing a fun module.

**Author's wish:** the MIT licence lets you do almost anything with this code, and I'm not going to
change that. But please keep the announcement in forks and copies, and don't remove it, or ask someone
(or some AI) to remove it, in order to use the overlay unnoticed online. That is not what I published
this for.

> Tested: WormNET game room (announcement when entering ✓), online games host + client via Direct IP
> (game chat line ✓, in the replays), offline/hotseat games with the chat box never opened (✓ 3 of 3,
> in the replays). Not tested: the re-announcement when a player joins. Before 2026-12-12 the game chat
> line could fail to appear – see [Changes](#changes).

## Status

A proof of concept that grew step by step (each step tested in game, notes in
[docs/research-notes.md](docs/research-notes.md)):

| step | what | state |
|---|---|---|
| 1 | waves and bubbles hidden, water fill → one line + 45° hatching | ✓ tested |
| 2 | land in one flat colour, drawn straight from the collision mask (pixel-exact: what you see is solid); crater rims hidden | ✓ tested (replay export) |
| 3 | lowest detail level forced, new land (girders, arrows) grey | ✓ tested |
| 3 | mines, projectiles, arrows, oil drums, crates as their collision masks | ✓ tested |
| 3 | worms as their 9×16 mask in team colour, aim stripe that grows with the charge | ✓ tested |
| 4 | "pure minimal": no original world sprite left (`Sprites=none`) | ✓ tested |
| 4 | invisible worms as outline, poisoned worms marked | ✓ tested |
| 4 | gas cloud = its real poison area (diamond), fire = its burn area (square, heat colours), oil drum fills with heat | ✓ tested |
| 4 | crates by type, air strike plane as a box, placement preview | ✓ tested |
| 4 | mine trigger zone (diamond, distance 48); resting mines/drums in a dark red, dud mines grey without ring | ✓ tested (dud: replay export) |
| 4 | explosion rings = the hole the land loses (measured), Double Damage ×2 with a 2-px line; damage/push area dashed (Ctrl+R) | ✓ replay export, live partly |
| 4 | trails behind projectiles / worms (`[Trails]`, hotkeys Ctrl+T, Ctrl+Shift+T), thinned, kept within the render budget | ✓ tested |
| 4 | on-screen notes top left (EGA font) for every in-game toggle (Ctrl+I: on / brief / off) | ✓ tested |
| – | lobby announcement | ✓ entering a room tested online; on player join untested |
| – | game chat announcement (also in the replay) | ✓ online + offline + chat box closed |

**Published as is – alpha.** The explosion rings are now measured against the game's collision mask (see Changes),
but not every weapon and scheme setting is cross-checked, and only one map was measured in detail. Treat them as
"very close", not as a certified measuring tool. If you find a case where they are off, issues are welcome.

Also open: team colours are not exact yet, no indicator for maximum charge, no marker for the active
worm, parachute/jetpack states have no minimal indicator, mine fuse number is lost, hats from
[wkHatFun](https://github.com/kai-dj/wkHatFun) disappear with the worm sprites. W:A's render queue holds ~64 KB per
frame; wkMinimal now draws its optional lines last and only as far as they fit (a note says when something was
left out), but W:A's own drawing plus many mines and fires can still fill it.

A ready-built DLL is on the [releases page](https://github.com/kai-dj/wkMinimal/releases) – building
it yourself was only a hurdle, not a safeguard (the announcement is). No support promises – it's a
playground.

## Changes

**2026-12-13 – 0.2.0-alpha (as is):**
- **Land drawn from the collision mask** (`Land=flat`): the game paints crater rims with its soil texture – partly on
  land that stays solid, mostly where the land is gone – and some maps have picture pixels without collision. Now the
  picture is exactly the collision mask (`Landscape+0x914`, 1 bit per pixel). Crater rims are hidden by default
  (`HoleColour=000000`). Frayed edges you see are real.
- **Fix: grey land that worms fell through**: in one live game the start-of-game detection fired again in the middle of
  a match, and the land colours were classified a second time on the already recoloured palette. A reset now needs a
  real new game (frame < 500); the cause of the false alarm is logged.
- **Explosion rings measured**: solid ring = the hole (size 50 → 49 px, 90 → 87, 100 → 100; the game's 16 hole stamps
  include a 5-px painted rim without collision). **Double Damage** is a global ×2 for the whole turn of the team that
  used it, applied when something explodes (crater, damage, push – also mines and drums blowing up in that turn); rings
  then ×2 with a 2-px line. **Damage + push** share one radius, `(m·size + 2) · 2` px to the object's centre, falling
  off linearly – there is no push-only shock wave. Shown dashed with Ctrl+R.
- **Render budget**: trails, explosion fill and water hatching are drawn at the end of each picture, by priority, only
  what is on screen, and only as much as fits; trails are thinned (Ramer–Douglas–Peucker). Whole matches with all
  trails kept now stay without dropouts in the tests.
- **On-screen notes** (top left, IBM EGA font by VileR, CC BY-SA 4.0): every in-game toggle says what it switched to;
  Ctrl+I cycles on / brief / off.
- Mines/drums at rest in a dark red (`RestColour`), dud mines (they never go off again) light grey without ring.
- Defaults: trails for projectiles, this turn only. The shared code (announcement, log, scan) now lives in
  `third_party/wkcommon/`.


**2026-12-12 (evening) – "under the hood" update + chat fix, first release:**
- **Game chat announcement missing offline when the chat box stayed closed**: W:A moves chat lines from
  its chat queue into the game (screen + replay) only while the chat box is open (offline input step and
  online network step both check it). Online the line got through anyway in all tests; offline it stayed
  in the queue – not shown, not in the replay (3 of 8 test games). Now wkMinimal empties the queue itself
  offline, with the game's own function, right after sending the line.
- New display features (table above): pure minimal mode, gas/fire/heat areas, crates, mine zones,
  explosion rings, trails. The explosion rings are not fully researched yet (see Status).
- First release with a ready-built DLL.

**2026-12-12 – fix, please update:**
- **Possible crash / memory damage in the 2nd match of a session** (e.g. after the lobby that follows a
  game): wkMinimal kept pointers into the first match – the land bitmap, the render queue, the collision
  masks. In the next match `Land=flat` kept writing into the freed land bitmap of the first one, and the
  land colours were wrong. Now everything per match is reset when a new match starts.
- **The game chat announcement could stay away**: it hung on a function that only runs while someone uses
  the chat (in one game it came after ~3½ minutes, in short games never). Now it is sent one second into
  every game (frame 50) on every machine, and the game itself builds the line – the same function that runs
  when you type a chat line and press Enter.
  Known gap: a client that has not had its turn yet shows the line in its own replay, but the host's replay
  may miss it (seen in a test; on screen both lines seemed to arrive – not checked further). The lobby
  announcement covers that case anyway.
- Both found while building [wkBallisticHistory](https://github.com/kai-dj/wkBallisticHistory), which
  grew out of this code. If you forked wkMinimal, you probably want these two fixes too.

## Building and installing

Easiest: the zip from the [releases page](https://github.com/kai-dj/wkMinimal/releases) – put
`wkMinimal.dll`, `wkMinimal.ini` and the folder `wkMinimal\` (font for the notes) next to `WA.exe`, enable *Options → Advanced → Load WormKit
modules*. Windows may need the [Universal C Runtime](https://support.microsoft.com/help/2999226)
(already there on Windows 10/11).

To build it yourself you need mingw-w64 (32 bit) and the [MinHook](https://github.com/TsudaKageyu/minhook) source tree:

```sh
MINHOOK_DIR=/path/to/minhook ./build.sh        # → build/wkMinimal.dll
```

Copy `build/wkMinimal.dll`, `config/wkMinimal.ini` and `data/*` (as folder `wkMinimal\`) next to `WA.exe`, enable *Options → Advanced →
Load WormKit modules*. Every part can be switched in the ini (`Water=normal`, `Land=normal`,
`Mode=normal` …); `Enabled=0` turns it off. The log `wkMinimal.log` lands next to the DLL.
Only tested under Wine/Proton on Linux.

## Learning from it

Everything in `src/wkMinimal.cpp` is found by byte pattern at runtime (no fixed addresses, nothing
written blindly), and the comments say how each function was found. Good places to start:

- **water**: hooking the game's DrawRect and replacing three rectangles by one line;
- **flat land**: changing palette slots and letting the game re-upload them;
- **hitboxes**: `Gfx.dir\masks.img` holds the collision shapes; `tools/masks.py` dumps them
  (`masks.py <W:A>/DATA/Gfx/Gfx.dir` → `masks.png` + `masks.txt`); every object keeps its mask at +0xDC;
- **worms**: skipping all sprites of one worm's render and drawing the mask instead.

[docs/research-notes.md](docs/research-notes.md) has the full development notes with the dead ends.

## How it was made

Built with heavy AI assistance (Claude): aik decided what to build and where to look, tested every
step in the game and read the code; most of the code and the notes were written with the AI. The
research notes say who found what (e.g. aik's guesses for the mask assignment).

## Licence

MIT (see `LICENSE`). Third-party parts: `THIRD_PARTY.md`. No game files are included.
