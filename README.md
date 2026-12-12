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
| 2 | land in one flat colour (palette #3), crater rims dark, sky stays | ✓ tested |
| 3 | lowest detail level forced, new land (girders, arrows) grey | ✓ tested |
| 3 | mines, projectiles, arrows, oil drums, crates as their collision masks | ✓ tested |
| 3 | worms as their 9×16 mask in team colour, aim stripe that grows with the charge | ✓ tested |
| 4 | "pure minimal": no original world sprite left (`Sprites=none`) | ✓ tested |
| 4 | invisible worms as outline, poisoned worms marked | ✓ tested |
| 4 | gas cloud = its real poison area (diamond), fire = its burn area (square, heat colours), oil drum fills with heat | ✓ tested |
| 4 | crates by type, air strike plane as a box, placement preview | ✓ tested |
| 4 | mine trigger zone (diamond, distance 48), explosion rings (dashed = possible, solid = happening) + fill | experimental – see below |
| 4 | trails behind projectiles / worms (`[Trails]`, hotkeys Ctrl+T, Ctrl+Shift+T) | ✓ tested |
| – | lobby announcement | ✓ entering a room tested online; on player join untested |
| – | game chat announcement (also in the replay) | ✓ online + offline + chat box closed |

**Published as is – the explosion research is not finished.** The rings show the radius the game passes
to its explosion, but it's not cross-checked yet whether that matches the crater in every case (scheme
strengths, charge), whether there is a wider push/shock-wave radius without damage (or damage without land
removal), and why a mine sometimes seems to explode twice a few pixels apart. Treat the rings as "close,
probably right", not as a measuring tool. If you find out more, issues are welcome.

Also open: team colours are not exact yet, no indicator for maximum charge, no marker for the active
worm, parachute/jetpack states have no minimal indicator, mine fuse number is lost, hats from
[wkHatFun](https://github.com/kai-dj/wkHatFun) disappear with the worm sprites. Drawing a lot (many
mines + fire + long trails) can hit W:A's render queue limit (~64 KB per frame) – then worms or labels
drawn later vanish for that frame.

A ready-built DLL is on the [releases page](https://github.com/kai-dj/wkMinimal/releases) – building
it yourself was only a hurdle, not a safeguard (the announcement is). No support promises – it's a
playground.

## Changes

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
`wkMinimal.dll` and `wkMinimal.ini` next to `WA.exe`, enable *Options → Advanced → Load WormKit
modules*. Windows may need the [Universal C Runtime](https://support.microsoft.com/help/2999226)
(already there on Windows 10/11).

To build it yourself you need mingw-w64 (32 bit) and the [MinHook](https://github.com/TsudaKageyu/minhook) source tree:

```sh
MINHOOK_DIR=/path/to/minhook ./build.sh        # → build/wkMinimal.dll
```

Copy `build/wkMinimal.dll` and `config/wkMinimal.ini` next to `WA.exe`, enable *Options → Advanced →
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
