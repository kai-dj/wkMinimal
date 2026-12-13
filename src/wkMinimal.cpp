// wkMinimal – WormKit module for Worms Armageddon: "absolute minimal worms" (aik, 2026-12-02).
// Goal: no decorative graphics, everything drawn as what the game really computes with
// (hitboxes in flat colours, water as a line …).
//
// FAIRNESS NOTE (please keep this note in forks and copies): this is a research / learning module. It shows
// things the normal graphics hide, so it announces itself in every online game lobby (see "lobby
// announcement" below) and refuses to run if it can't. The MIT licence allows you to remove that – the
// author asks you not to. A copy without the announcement, used in online games, is a cheat, and that is
// not what this code was published for.
//
// Water: the water is drawn as one line (Water=line); bubbles can be removed (Bubbles=0).
//
// Settings: wkMinimal.ini next to the DLL. Log: wkMinimal.log (LogDir in the ini).
// Hooking via MinHook; everything found by byte pattern, nothing written blindly.
#include <windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "MinHook.h"
#include "wk/announce.h"
#include "wk/ini.h"
#include "wk/log.h"
#include "wk/mem.h"
#include "wk/scan.h"
#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <vector>
#include <ctype.h>
#include <math.h>

// ---------------------------------------------------------------- settings & log
using wk::logf;
using wk::readable;

extern "C" {
DWORD g_waveSprite = 0x26C;      // sprite id (low 16 bits) of the water waves
DWORD g_minLayer = 0;            // hide wave rows with layer ≥ this (0 = all rows)
DWORD g_active = 1;              // 0 = draw everything (module idle)
DWORD g_hideAll = 0;             // worms as hitboxes: set while a worm renders → every sprite is skipped
DWORD g_hideWorld = 0;           // [Display] Sprites=none: every world sprite is skipped (inventory: noteSprite)
void __cdecl noteSprite(DWORD sprite, DWORD layer, int x, int y, DWORD caller);
DWORD g_hidden[32];               // sprite arguments (id | flags) skipped during that render
DWORD g_nHidden = 0;
void *g_origDrawLocal = nullptr;
extern "C" void stubDrawLocal();
void *g_origDraw = nullptr;      // trampoline to the original function
void *g_origProcessSprite = nullptr;
}
static int g_waterMode = 0;       // 0 normal, 2 line (water fill rectangles)
static DWORD g_lineColour = 0;    // 0 = the water's own colour
static DWORD g_lineLayer = 0x20000;
static int g_lineWidth = 1;
static int g_hatch = 1, g_hatchSpacing = 10, g_hatchDepth = 1000;   // 45° hatching below the line
static DWORD g_hatchColour = 0;   // 0 = like the line
static bool g_noBubbles = false;  // Bubbles=0: bubble*.spr fully transparent
static const char *g_loadingFile = nullptr;
static DWORD g_display = 0;       // DD_Display (from the sprite loaders) – palette objects at +0x311C
static int g_landMode = 0;        // [Land] Land=flat: every colour of palette #3 (map) becomes LandColour
static DWORD g_landColour = 0x808080;   // R | G<<8 | B<<16 (the palette object's format)
static DWORD g_holeColour = 0x282828;   // [Land] HoleColour: colours of the soil texture shown in craters/tunnels
static BYTE *g_ddgame = nullptr;        // found from a worm's task (see findDDGame)
static BYTE g_slotKind[256];            // 0 = unknown, 1 = land, 2 = hole texture (from the landscape bitmaps)
static bool g_classified = false;
static std::string g_iniPath, g_dllDir;
static int g_maxDetail = -1;         // [Display] MaxDetail: clamp the detail level (DDGame+0x764C, 0..5); -1 = off
static int g_landSlot = -1;          // a pure land slot (LandColour) for pixels that became land (girders, arrows)
static BYTE *g_landImg = nullptr;    // Landscape+0x910
static int g_research = 0;          // [Research] Objects=1
static const char *g_spriteName[1024];   // sprite id → file name (from the loader)
static int g_wormMode = 0;          // [Worms] Mode=hitbox
// Inventory for Sprites=none: every distinct world sprite we skip, logged once (what still needs an indicator).
// Some hidden sprites get a minimal marker at their position instead (x/y 16.16 world coordinates):
//   fire (petrol*.spr = burning napalm/flames on the ground, flame*.spr) → small orange triangle.
enum { SK_UNKNOWN = 0, SK_PLAIN, SK_FIRE, SK_WORM, SK_CURSOR, SK_PLANE, SK_BLAST };
static void placementMarker(int kind, int x, int y);
static void spriteMarker(int kind, int x, int y, int size);
static BYTE g_blastSize[1024];   // circle25/elipse50/circl100 … → 25/50/100
static BYTE g_spriteKind[1024];
static const char *baseName(const char *n) {        // "gfx0\name.spr|name.spr" → "name.spr"
    const char *b = strrchr(n, '|'); if (b) return b + 1;
    b = strrchr(n, '\\'); return b ? b + 1 : n;
}
void queuePeek();
extern "C" void __cdecl noteSprite(DWORD sprite, DWORD layer, int x, int y, DWORD caller) {
    queuePeek();
    DWORD id = sprite & 0xFFFF;
    if (id >= 1024) return;
    {   // research: who draws it (distinct sprite/caller pairs; caller as 3.8.1 address, image base 0x400000)
        static std::set<unsigned long long> pairs;
        DWORD rva = caller - (DWORD)GetModuleHandleA(nullptr) + 0x400000;
        if (pairs.size() < 200 && pairs.insert((unsigned long long)id << 32 | rva).second)
            logf("sprite %s drawn from 0x%08lX\n", g_spriteName[id] ? baseName(g_spriteName[id]) : "?", rva);
    }
    BYTE &k = g_spriteKind[id];
    if (k == SK_UNKNOWN) {
        const char *n = g_spriteName[id] ? baseName(g_spriteName[id]) : "";
        // A worm sprite reaching this point is drawn OUTSIDE a worm's own render (those are caught first, g_hideAll):
        // W:A's placement preview at the mouse (start placement, teleport) – seen in wkBallisticHistory.
        // not worms though they start with w: woman (weapon), wcrate, wexhaust (jetpack flame), wormhit* (hit stars) –
        // 2026-12-12: the first two of those drew stray worm outlines next to a jetpacking/hit worm
        static const char *notWorm[] = {"woman", "wcrate", "wexhaust", "wormhit", "wind", "water", "wave"};
        bool wormSprite = n[0] == 'w' || n[0] == 'W';
        for (const char *nw : notWorm) if (!_strnicmp(n, nw, strlen(nw))) wormSprite = false;
        // explosion graphics: circle25/50/75 + circl100, elipse25/50/75 + elips100 (number = explosion size)
        bool blast = !_strnicmp(n, "circ", 4) || !_strnicmp(n, "elip", 4);
        if (blast) { int v = 0; for (const char *c = n; *c; c++) if (*c >= '0' && *c <= '9') v = v * 10 + (*c - '0'); g_blastSize[id] = (BYTE)(v > 0 && v < 256 ? v : 50); }
        k = (!_strnicmp(n, "petrol", 6) || !_strnicmp(n, "flame", 5)) ? SK_FIRE
          : !_strnicmp(n, "cursor", 6) ? SK_CURSOR
          : !_strnicmp(n, "airjet", 6) ? SK_PLANE
          : blast ? SK_BLAST
          : wormSprite ? SK_WORM : SK_PLAIN;
        static const char *what[] = {"", "", " (fire: drawn from the fire object)", " → placement worm outline", " → mouse arrow",
                                     " → plane box", " → blast rings"};
        logf("hidden sprite %s (id %lu, flags %lX, layer %lX)%s\n", g_spriteName[id] ? g_spriteName[id] : "?", id,
             sprite >> 16, layer, what[k]);
    }
    if (k == SK_CURSOR) {   // cursorr.spr / cursorb.spr …: the letter is the placing team's colour (like crshair?.spr)
        const char *n = g_spriteName[id] ? baseName(g_spriteName[id]) : "";
        const char *pos = n[0] ? strchr("rbgypc", tolower(n[6])) : nullptr;
        extern int g_cursorColour; g_cursorColour = pos && n[6] ? (int)(pos - "rbgypc") : -1;
    }
    if (k == SK_WORM || k == SK_CURSOR) placementMarker(k, x, y);
    if (k == SK_PLANE || k == SK_BLAST) spriteMarker(k, x, y, g_blastSize[id]);
}
int g_cursorColour = -1;
static int g_wormTeamColour = 1;    // [Worms] Colour=team|white

// ---------------------------------------------------------------- hook stubs
// Same logic, different stack layout: skip the call (pop the arguments) when the sprite is a
// wave and the layer is in range, otherwise continue in the original function. EAX is free on
// entry in both versions (the function loads it first).
extern "C" void stubRet14();
extern "C" void stubRet18();
asm(R"(
.intel_syntax noprefix
.globl _stubRet14
_stubRet14:                            # 3.7.2.1: layer, x, y, sprite, frame
    cmp  dword ptr [_g_hideAll], 0
    je   5f
    mov  eax, [esp+0x10]
    jmp  _hideSprite14
5:  cmp  dword ptr [_g_active], 0
    je   1f
    mov  eax, [esp+0x10]
    and  eax, 0xFFFF
    cmp  eax, [_g_waveSprite]
    jne  1f
    mov  eax, [esp+4]
    cmp  eax, [_g_minLayer]
    jb   1f
    ret  0x14
1:  jmp  dword ptr [_g_origDraw]
.globl _stubRet18
_stubRet18:                            # 3.8.1: layer, x, y, ?, sprite, frame
    cmp  dword ptr [_g_hideAll], 0
    je   6f
    mov  eax, [esp+0x14]
    push ecx
    mov  ecx, [_g_nHidden]
    cmp  ecx, 32
    jae  7f
    mov  [_g_hidden+ecx*4], eax
    inc  dword ptr [_g_nHidden]
7:  pop  ecx
    ret  0x18
6:  cmp  dword ptr [_g_hideWorld], 0
    je   11f
    push dword ptr [esp]               # caller (return address; args: layer +4, x +8, y +0xC, ?, sprite +0x14)
    push dword ptr [esp+0x10]          # y      (+0xC + one push)
    push dword ptr [esp+0x10]          # x      (+8 + two pushes)
    push dword ptr [esp+0x10]          # layer  (+4 + three pushes)
    push dword ptr [esp+0x24]          # sprite (+0x14 + four pushes)
    call _noteSprite
    add  esp, 20
    ret  0x18
11: cmp  dword ptr [_g_active], 0
    je   2f
    mov  eax, [esp+0x14]
    and  eax, 0xFFFF
    cmp  eax, [_g_waveSprite]
    jne  2f
    mov  eax, [esp+4]
    cmp  eax, [_g_minLayer]
    jb   2f
    ret  0x18
2:  jmp  dword ptr [_g_origDraw]
.globl _stubDrawLocal
_stubDrawLocal:                        # DrawSpriteLocal: ECX scene, EAX y, stack layer, x, sprite, frame, ret 16
    cmp  dword ptr [_g_hideAll], 0
    jne  9f
    cmp  dword ptr [_g_hideWorld], 0
    jne  12f
    jmp  dword ptr [_g_origDrawLocal]
12: push dword ptr [esp]               # caller (stack: ret, layer +4, x +8, sprite +0xC)
    push eax                           # y (EAX)
    push dword ptr [esp+0x10]          # x      (+8 + two pushes)
    push dword ptr [esp+0x10]          # layer  (+4 + three pushes)
    push dword ptr [esp+0x1C]          # sprite (+0xC + four pushes)
    call _noteSprite
    add  esp, 20
    ret  16
9:  push ecx
    mov  ecx, [_g_nHidden]
    cmp  ecx, 32
    jae  10f
    push eax
    mov  eax, [esp+20]                 # sprite (ret, layer, x, sprite + 2 pushes)
    mov  [_g_hidden+ecx*4], eax
    pop  eax
    inc  dword ptr [_g_nHidden]
10: pop  ecx
    ret  16
_hideSprite14:
    push ecx
    mov  ecx, [_g_nHidden]
    cmp  ecx, 32
    jae  8f
    mov  [_g_hidden+ecx*4], eax
    inc  dword ptr [_g_nHidden]
8:  pop  ecx
    ret  0x14
.att_syntax
)");

// ---------------------------------------------------------------- pattern search
static const BYTE *g_base = nullptr;
static DWORD g_size = 0;

static inline BYTE *find(const char *name, const BYTE *pat, const char *mask, const BYTE *from = nullptr) {
    return wk::scanPatternPtr(name, pat, mask, from);
}

// ---------------------------------------------------------------- install
static void install() {
    // 1. draw function: "push 0x1026D" … "call rel32" within the next 0x30 bytes
    static const BYTE pushFront[] = {0x68, 0x6D, 0x02, 0x01, 0x00};
    BYTE *push = find("push 0x1026D", pushFront, "xxxxx");
    BYTE *fn = nullptr;
    for (BYTE *q = push; q && q < push + 0x30; q++)
        if (*q == 0xE8) { fn = q + 5 + *(int32_t *)(q + 1); break; }
    if (!fn) { logf("draw function not found – waves stay\n"); }
    else {
        // 2. stack size from the first "ret imm16" of the function
        int ret = -1;
        for (BYTE *q = fn; q < fn + 0x200; q++)
            if (*q == 0xC2 && q[2] == 0x00 && (q[1] == 0x14 || q[1] == 0x18)) { ret = q[1]; break; }
        void *stub = ret == 0x14 ? (void *)&stubRet14 : ret == 0x18 ? (void *)&stubRet18 : nullptr;
        logf("draw function at 0x%08lX, ret 0x%X\n", (DWORD)fn, ret);
        if (!stub) logf("unknown calling convention – waves stay\n");
        else if (MH_CreateHook(fn, stub, &g_origDraw) == MH_OK && MH_EnableHook(fn) == MH_OK)
            logf("hook active (sprite 0x%lX, layers >= 0x%lX hidden)\n", g_waveSprite, g_minLayer);
        else logf("hook FAILED\n");
    }
}

// ---------------------------------------------------------------- sprite load hooks (bubbles)
typedef DWORD(__fastcall *LoadSprite_t)(DWORD, DWORD, int, int, int, int, const char *);
static LoadSprite_t origLoadSprite = nullptr;
static DWORD __fastcall hookLoadSprite(DWORD display, DWORD edx, int palette, int id, int a4, int vfs,
                                       const char *fileName) {
    const char *prev = g_loadingFile;
    g_loadingFile = fileName;
    if (id > 0 && id < 1024 && fileName && !g_spriteName[id]) g_spriteName[id] = _strdup(fileName);
    g_display = display;
    DWORD ok = origLoadSprite(display, edx, palette, id, a4, vfs, fileName);
    g_loadingFile = prev;
    if (fileName && (strstr(fileName, "layer") || (id & 0xFFFF) == 620 || (id & 0xFFFF) == 621))
        logf("sprite %s → id %d (0x%X)\n", fileName, id, id);
    return ok;
}

// Water/terrain sprites come through a second loader (wkTerrainSync: LoadSpriteFromTerrain,
// __thiscall(display, palette, id, vfs, fileName), ret 0x10).
typedef DWORD(__fastcall *LoadTerrainSprite_t)(DWORD, DWORD, int, int, int, const char *);
static LoadTerrainSprite_t origLoadTerrainSprite = nullptr;
static DWORD __fastcall hookLoadTerrainSprite(DWORD display, DWORD edx, int palette, int id, int vfs, const char *fileName) {
    const char *prev = g_loadingFile;
    g_loadingFile = fileName;
    g_display = display;
    DWORD ok = origLoadTerrainSprite(display, edx, palette, id, vfs, fileName);
    g_loadingFile = prev;
    logf("terrain sprite %s → id %d (0x%X)\n", fileName ? fileName : "(null)", id, id);
    return ok;
}

static bool endsWith(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !_stricmp(s + a - b, suffix);
}
static bool isBubble(const char *n) {
    const char *base = strrchr(n, '\\') ? strrchr(n, '\\') + 1 : n;   // "dir\\name.spr|name.spr" → last part
    const char *bar = strrchr(base, '|');
    if (bar) base = bar + 1;
    return !_strnicmp(base, "bubble", 6) && endsWith(base, ".spr");
}

extern "C" void __cdecl onSpriteProcessed(BYTE *sprite) {
    if (!g_loadingFile || !sprite) return;
    const char *n = g_loadingFile;
    if (!g_noBubbles || !isBubble(n)) return;   // Bubbles=0: bubbles fully transparent
    if (readable(sprite, 0x70) < 0x70) return;
    int frames = *(WORD *)(sprite + 0x16);
    BYTE *table = *(BYTE **)(sprite + 0x28), *data = *(BYTE **)(sprite + 0x64);
    if (!table || !data || readable(table, 12 * frames) < (size_t)(12 * frames)) return;
    int done = 0;
    for (int f = 0; f < frames; f++) {
        BYTE *e = table + 12 * f;
        int x1 = *(WORD *)(e + 4), y1 = *(WORD *)(e + 6), w = *(WORD *)(e + 8) - x1, h = *(WORD *)(e + 10) - y1;
        BYTE *px = data + *(DWORD *)e;
        if (w <= 0 || h <= 0 || readable(px, (size_t)w * h) < (size_t)w * h) continue;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                px[y * w + x] = 0;
        done++;
    }
    logf("bubbles removed: %s, %d of %d frames\n", n, done, frames);
}

extern "C" void hookProcessSprite();
asm(R"(
.intel_syntax noprefix
.globl _hookProcessSprite
_hookProcessSprite:                    # sprite in EAX, palette in ECX, file data on the stack, ret 4
    push ebp
    mov  ebp, esp
    push eax
    push dword ptr [ebp+8]
    call dword ptr [_g_origProcessSprite]
    push eax
    push dword ptr [ebp-4]
    call _onSpriteProcessed
    add  esp, 4
    pop  eax
    mov  esp, ebp
    pop  ebp
    ret  4
.att_syntax
)");

static void installDither() {
    // patterns from wkJellyWorm / wkTerrainSync (rm-rf-worms, WTFPL), as used in wkHatFun
    static const BYTE loadPat[] = "\x55\x8B\x6C\x24\x0C\xF7\xC5\x00\x00\x00\x00\x56\x8B\xF1\x74\x0A\x5E\xB8\x00\x00\x00\x00\x5D\xC2\x14\x00\x53\x8B\x5C\x24\x10\x8D\x43\xFF\x83\xF8\x02\x0F\x87";
    static const BYTE procPat[] = "\x51\x8B\x54\x24\x08\x53\x55\x8B\x2D\x00\x00\x00\x00\x56\x8D\x72\x04\x83\xC6\x04\x57\x8B\xF8\x8B\x46\xFC\x01\x05\x00\x00\x00\x00\x89\x77\x60\x0F\xB7\x1E\x83\xC6\x02\x89\x77\x68\x66\x89\x5F\x14";
    BYTE *load = find("LoadSprite", loadPat, "??????x????xxxxxxx????xxxxxxxxxxxxxxxxx");
    BYTE *proc = find("ProcessSprite", procPat, "??????xxx????xxxxxxxxxxxxxxx????xxxxxxxxxxxxxxxx");
    static const BYTE terrPat[] = "\x53\x8B\x5C\x24\x0C\xF7\xC3\x00\x00\x00\x00\x56\x8B\xF1\x74\x0A\x5E\xB8\x00\x00\x00\x00\x5B\xC2\x10\x00\x8B\x4C\x24\x0C\x8B\x06\x8B\x50\x14\x51";
    BYTE *terr = find("LoadTerrainSprite", terrPat, "??????x????xxxxxxx????xxxxxxxxxxxxxx");
    if (terr && MH_CreateHook(terr, (void *)&hookLoadTerrainSprite, (void **)&origLoadTerrainSprite) == MH_OK &&
        MH_EnableHook(terr) == MH_OK)
        logf("terrain loader hooked\n");
    if (!load || !proc) { logf("sprite hooks not available in this version\n"); return; }
    if (MH_CreateHook(load, (void *)&hookLoadSprite, (void **)&origLoadSprite) == MH_OK && MH_EnableHook(load) == MH_OK &&
        MH_CreateHook(proc, (void *)&hookProcessSprite, &g_origProcessSprite) == MH_OK && MH_EnableHook(proc) == MH_OK)
        logf("sprite hooks active\n");
    else logf("sprite hooks FAILED\n");
}

// ---------------------------------------------------------------- water fill → line (+ hatching)
// DrawPolyline (3.8.1 0x541DD0, render command 8 – the rope; found for a stun-gun lightning experiment): EAX = scene,
// EDI = point count, stack: points (x, y, 0 – 16.16, 12 bytes each), palette colour; ret 8.
// No layer argument: drawn like the rope, in front of the landscape (as the water fill is).
extern "C" void *g_drawPolyline;
void *g_drawPolyline = nullptr;
extern "C" void __cdecl drawPolyline(void *scene, DWORD count, const void *points, DWORD colour);
asm(R"(
.intel_syntax noprefix
.globl _drawPolyline
_drawPolyline:
    push ebp
    mov  ebp, esp
    push edi
    push dword ptr [ebp+20]
    push dword ptr [ebp+16]
    mov  edi, [ebp+12]
    mov  eax, [ebp+8]
    call dword ptr [_g_drawPolyline]
    pop  edi
    pop  ebp
    ret
.att_syntax
)");
// One zig-zag polyline (aik: lines "/", bottom left → top right): down-left along a 45° hatch line, 1 spacing along the bottom (deep, off
// screen), up-left along the next hatch line, 1 spacing along the water line (drawn there anyway) …
// Sent in chunks of ≤ 128 points (the render queue is a fixed buffer; a too big command is dropped).
// Render budget (side quest, 2026-12-12/13): the queue holds 65 220 bytes per picture, a polyline costs 0x1C + 12 per
// point, and when it is full, later commands are silently dropped – W:A's own worms and labels included. So everything
// optional is drawn through a Budget: it knows how much may still go in and refuses the rest.
struct Budget {
    int free = 0, cmds = 0, skipped = 0;
    bool take(int points) {
        int bytes = 0x1C + 12 * points;
        if (bytes > free || cmds <= 0) { skipped += bytes; return false; }
        free -= bytes; cmds--; return true;
    }
};
static inline int qFreeOf(void *q) { return q ? ((int *)q)[0] : 0; }        // free bytes (counts down)
static inline int qCountOf(void *q) { return q ? ((int *)q)[0x4001] : 0; }  // commands (hard cap 0x800)
// Visible part of the world: camera centre DDGame+0x8CEC/+0x8CF0 (16.16), view size in pixels DDGame+0x77AC/+0x77B0
// (WormForge offsets.rs, GameWorld = our DDGame; water level +0x5E0 matches). Plus a margin, also in case a zoom
// module shows more than that. (First try 2026-12-13 used display +0x3560/+0x3564 – that is half the screen size,
// not the camera: the "visible" box stayed around 0,0 and the hatching vanished.)
static int g_viewMargin = 64;
static bool viewport(int &x0, int &y0, int &x1, int &y1) {
    BYTE *dd = g_ddgame;
    if (!dd || readable(dd + 0x77AC, 8) < 8 || readable(dd + 0x8CEC, 8) < 8) return false;
    int cx = *(int *)(dd + 0x8CEC) >> 16, cy = *(int *)(dd + 0x8CF0) >> 16, w = *(int *)(dd + 0x77AC), h = *(int *)(dd + 0x77B0);
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
    x0 = cx - w / 2 - g_viewMargin; y0 = cy - h / 2 - g_viewMargin; x1 = cx + w / 2 + g_viewMargin; y1 = cy + h / 2 + g_viewMargin;
    {   static DWORD gen = 0xFFFFFFFF; extern DWORD g_matchGenPublic; static int n = 0, calls = 0;
        if (gen != g_matchGenPublic || n < 3) { if (gen != g_matchGenPublic) n = 0; gen = g_matchGenPublic; n++;
            logf("view: centre %d,%d size %dx%d -> %d..%d, %d..%d\n", cx, cy, w, h, x0, x1, y0, y1); } }
    return true;
}
// depth = how far the zig-zag reaches below the water line (16.16): the bottom of the screen when it is known.
static void drawHatch(void *scene, int x1, int x2, int water, int d, DWORD colour, Budget &b) {
    if (!g_drawPolyline || g_hatchSpacing < 2 || d <= 0) return;
    const int s = g_hatchSpacing << 16;
    static int32_t pts[128 * 3];
    int n = 0, x = x1 - (x1 % s), top = 1;   // grid fixed in world coordinates: no crawling
    bool ok = true;
    auto put = [&](int px, int py) {
        if (n == 128) { if (ok) ok = b.take(n); if (ok) drawPolyline(scene, n, pts, colour); pts[0] = pts[3 * 127]; pts[1] = pts[3 * 127 + 1]; n = 1; }
        pts[3 * n] = px; pts[3 * n + 1] = py; pts[3 * n + 2] = 0; n++;
    };
    put(x, water);
    while (x < x2 + d) {                    // "/" lines: from the water line down to the left
        if (top) { put(x - d, water + d); put(x - d + s, water + d); }
        else     { put(x + s, water); put(x + 2 * s, water); x += 2 * s; }
        top = !top;
    }
    if (n > 1 && ok && b.take(n)) drawPolyline(scene, n, pts, colour);
}

// ---------------------------------------------------------------- flat land
// Palette object (see wkHatFun): +0x4 + 4*slot colour (R | G<<8 | B<<16), +0x404 BYTE per slot "changed",
// +0x606 WORD used count, +0x608 used slot list, +0x708 WORD "palette changed" – the colour → slot function
// (0x5412B0 in 3.8.1) sets both flags when it adds a colour, and the display uploads marked slots.
// Palette #3 holds the map's colours (land, max. 112) → set them all to one colour and mark them.
// Landscape (DDGame+0x20): +0x91C land bitmap, +0x920 soil texture for holes (256 wide, its indices shifted past the
// land's) – both CBitmap (vtable 0x664144, +0x8 data, +0x10 pitch, +0x14 width, +0x18 height). Read once at game
// start (before any crater): every index in the land bitmap = land, every index in the texture = hole.
// Palette #3 (registration order, 3.8.1, found 2026-12-03 on aik's test game): land colours, then from
// Landscape+0x8F0 (first slot of the soil texture shown at crater rims) the soil colours, then the sky gradient
// as a smooth run at the end. Sky stays untouched, soil → HoleColour, land → LandColour.
static bool smoothStep(DWORD a, DWORD b) {
    for (int k = 0; k < 24; k += 8) { int d = (int)(a >> k & 0xFF) - (int)(b >> k & 0xFF); if (d < -12 || d > 12) return false; }
    return true;
}
static void classifyLand(BYTE *pal, int used) {
    if (g_classified || !g_ddgame || used < 2) return;
    g_classified = true;
    BYTE *land = *(BYTE **)(g_ddgame + 0x20);
    memset(g_slotKind, 0, sizeof g_slotKind);   // a new match brings a new palette and new landscape bitmaps
    g_landSlot = -1;
    g_landImg = nullptr;
    // soil texture (Landscape+0x90C, CBitmap: +8 data, +0x10 pitch, +0x14 w, +0x18 h, 8 bit): its pixels are the
    // slots shown at crater rims. Only slots >= the soil start count – a soil colour equal to a land colour shares
    // the (earlier) land slot and stays land.
    static bool inSoil[256];
    memset(inSoil, 0, sizeof inSoil);
    BYTE *img = *(BYTE **)(land + 0x90C);
    if (img && readable(img, 0x20) >= 0x20) {
        BYTE *data = *(BYTE **)(img + 8);
        int pitch = *(int *)(img + 0x10), w = *(int *)(img + 0x14), h = *(int *)(img + 0x18);
        if (data && w > 0 && h > 0 && pitch >= w && readable(data, (size_t)pitch * h) >= (size_t)pitch * h)
        {
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) inSoil[data[y * pitch + x]] = true;
            char line[1200]; int k = 0;
            for (int v = 0; v < 256; v++) if (inSoil[v]) k += sprintf(line + k, "%d ", v);
            logf("land: soil texture values: %s\n", line);
        }
        else logf("land: soil texture unreadable (%dx%d pitch %d)\n", w, h, pitch);
    }
    int sky = used - 1;   // index into the used list where the sky run starts
    while (sky > 0 && smoothStep(*(DWORD *)(pal + 4 + 4 * pal[0x608 + sky - 1]), *(DWORD *)(pal + 4 + 4 * pal[0x608 + sky]))) sky--;
    if (used - sky < 4) sky = used;   // no gradient found
    int nl = 0, ns = 0, nk = 0;
    for (int i = 0; i < used; i++) {
        BYTE sl = pal[0x608 + i];
        g_slotKind[sl] = i >= sky ? 3 : 1;
        (g_slotKind[sl] == 1 ? nl : nk)++;
    }
    // The land texture may share colours with the soil texture (exact colour → same slot), so recolouring slots
    // cannot separate them. Give the soil its own slot instead (what the game's colour → slot function 0x5412B0 does
    // with a free slot) and point every soil texture pixel to it – once, before the first crater.
    // Land image (Landscape+0x910, CBitmap like the texture): which slots does the land itself use?
    static bool inLand[256];
    memset(inLand, 0, sizeof inLand);
    BYTE *limg = *(BYTE **)(land + 0x910);
    bool haveLand = false;
    if (limg && readable(limg, 0x20) >= 0x20) {
        BYTE *data = *(BYTE **)(limg + 8);
        int pitch = *(int *)(limg + 0x10), w = *(int *)(limg + 0x14), h = *(int *)(limg + 0x18);
        logf("land: land image vt %06lX %dx%d pitch %d\n", *(DWORD *)limg - (DWORD)g_base + 0x400000, w, h, pitch);
        if (data && w > 0 && h > 0 && pitch >= w && readable(data, (size_t)pitch * h) >= (size_t)pitch * h) {
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) inLand[data[y * pitch + x]] = true;
            haveLand = true;
        }
    }
    if (haveLand) g_landImg = limg;
    // Ghost land (aik 2026-12-13, glitch: grey land where worms fall through): some maps hold image pixels that are
    // NOT land – the game draws them dark/black (cave backdrop), collision lives in its own 1-bit mask
    // (Landscape+0x914, PX "BitMask"). Palette recolouring cannot see that, so such pixels are cleared (0 = no
    // land in the picture) – display only, collision untouched. Bit order is checked both ways (fewer misses wins).
    if (haveLand) {
        BYTE *mk = *(BYTE **)(land + 0x914);
        if (mk && readable(mk, 0x20) >= 0x20) {
            BYTE *md = *(BYTE **)(mk + 8);
            int mp = *(int *)(mk + 0x10), mw = *(int *)(mk + 0x14), mh = *(int *)(mk + 0x18), depth = *(int *)(mk + 0xC);
            BYTE *data = *(BYTE **)(limg + 8);
            int pitch = *(int *)(limg + 0x10), w = *(int *)(limg + 0x14), h = *(int *)(limg + 0x18);
            logf("land: collision mask %dx%d pitch %d depth %d (image %dx%d)\n", mw, mh, mp, depth, w, h);
            if (md && depth == 1 && mw == w && mh == h && mp * 8 >= w && readable(md, (size_t)mp * mh) >= (size_t)mp * mh) {
                long nImg = 0, missMsb = 0, missLsb = 0, bitNoImg = 0;
                for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                    BYTE b = md[y * mp + (x >> 3)];
                    bool msb = b & (0x80 >> (x & 7)), lsb = b & (1 << (x & 7));
                    if (data[y * pitch + x]) { nImg++; if (!msb) missMsb++; if (!lsb) missLsb++; }
                    else if (msb || lsb) bitNoImg++;
                }
                bool useMsb = missMsb <= missLsb;
                long miss = useMsb ? missMsb : missLsb;
                logf("land: %ld image pixels, without collision: %ld (msb) / %ld (lsb) -> %s; collision (either order) without image: %ld\n",
                     nImg, missMsb, missLsb, useMsb ? "msb" : "lsb", bitNoImg);
                if (miss > 0 && miss < nImg / 2) {   // a sane mask: clear the ghost pixels
                    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                        BYTE b = md[y * mp + (x >> 3)];
                        bool on = useMsb ? (b & (0x80 >> (x & 7))) : (b & (1 << (x & 7)));
                        if (!on) data[y * pitch + x] = 0;
                    }
                    logf("land: %ld ghost pixels (no collision) cleared from the picture\n", miss);
                }
            }
        }
    }
    for (int i = 1; i < 256 && g_landSlot < 0; i++) if (haveLand && inLand[i] && !inSoil[i] && g_slotKind[i] == 1) g_landSlot = i;
    int soilSlot = -1, shared = 0;
    for (int i = 1; i < 256; i++) if (inSoil[i]) { if (haveLand && inLand[i]) shared++; else if (soilSlot < 0) soilSlot = i; }
    if (haveLand && shared) {
        // land pixels in soil colours → a pure land slot (all land is one colour anyway); then the soil slots are
        // the soil's own. Works because the game draws the land from this bitmap and cuts craters into it.
        int pure = -1;
        for (int i = 1; i < 256 && pure < 0; i++) if (inLand[i] && !inSoil[i] && g_slotKind[i] == 1) pure = i;
        if (pure > 0) g_landSlot = pure;
        if (pure > 0) {
            BYTE *data = *(BYTE **)(limg + 8);
            int pitch = *(int *)(limg + 0x10), w = *(int *)(limg + 0x14), h = *(int *)(limg + 0x18), n = 0;
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { BYTE &v = data[y * pitch + x]; if (inSoil[v] && v) { v = (BYTE)pure; n++; } }
            logf("land: %d land pixels in soil colours moved to land slot %d\n", n, pure);
            for (int i = 1; i < 256; i++) if (inSoil[i]) inLand[i] = false;
            shared = 0;
            for (int i = 1; i < 256; i++) if (inSoil[i] && soilSlot < 0) soilSlot = i;
        }
    }
    if (soilSlot >= 0 && img) {   // soil-only slot exists: point every soil texture pixel to it
        BYTE *data = *(BYTE **)(img + 8);
        int pitch = *(int *)(img + 0x10), w = *(int *)(img + 0x14), h = *(int *)(img + 0x18);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { BYTE &v = data[y * pitch + x]; if (v) v = (BYTE)soilSlot; }
        g_slotKind[soilSlot] = 2;
    } else for (int i = 0; i < 256; i++) if (inSoil[i]) g_slotKind[i] = 2;   // no own slot: shared slots go dark
    ns = shared;
    logf("land: %d land, soil %s %d (%d soil colours shared with land), %d sky colours (from slot %d)\n", nl,
         soilSlot >= 0 ? "-> own slot" : "shares slots, none own", soilSlot, ns, nk, sky < used ? pal[0x608 + sky] : -1);
}

// Things that become land (girders, arrows stuck in the land, ...) are drawn into the land image in sprite colours
// (not palette #3) → point those pixels to the land slot. Every few frames; logs where it happened.
static void sweepLand() {
    if (!g_landMode || !g_classified || !g_landImg || g_landSlot < 0) return;
    // Write only into the land bitmap the current DDGame really has (DDGame may sit at the same address in the
    // next match before newMatch notices – then the old bitmap is freed memory).
    BYTE *land = g_ddgame && readable(g_ddgame + 0x20, 4) >= 4 ? *(BYTE **)(g_ddgame + 0x20) : nullptr;
    if (!land || readable(land + 0x910, 4) < 4 || *(BYTE **)(land + 0x910) != g_landImg) return;
    BYTE *data = *(BYTE **)(g_landImg + 8);
    int pitch = *(int *)(g_landImg + 0x10), w = *(int *)(g_landImg + 0x14), h = *(int *)(g_landImg + 0x18);
    if (!data || w <= 0 || h <= 0 || pitch < w) return;
    // The picture follows the collision mask (aik 2026-12-13: "frayed" land): Landscape+0x914, 1 bit per pixel,
    // LSB first, pitch = width/8 (checked against a whole match). Mask set → land slot, not set → 0 (nothing).
    // Why: the game paints crater rims with its soil texture – partly ON land that stays solid (6 016 pixels in aik's
    // replay), mostly where the land is gone (~49 000) – and some maps hold image pixels without collision. Recolouring
    // palette slots cannot separate those; the mask can. Display only: the game's logic uses the mask (masks of
    // Land=flat and Land=normal bit-identical after a whole replay).
    BYTE *mk = readable(land + 0x914, 4) >= 4 ? *(BYTE **)(land + 0x914) : nullptr;
    BYTE *md = mk && readable(mk, 0x20) >= 0x20 ? *(BYTE **)(mk + 8) : nullptr;
    int mp = md ? *(int *)(mk + 0x10) : 0;
    bool useMask = md && *(int *)(mk + 0xC) == 1 && *(int *)(mk + 0x14) == w && *(int *)(mk + 0x18) == h && mp * 8 >= w;
    int n = 0, x1 = w, y1 = h, x2 = -1, y2 = -1;
    const BYTE ls = (BYTE)g_landSlot;
    for (int y = 0; y < h; y++) {
        BYTE *row = data + y * pitch;
        const BYTE *mrow = useMask ? md + y * mp : nullptr;
        for (int x = 0; x < w; x++) {
            BYTE v = row[x], want;
            if (mrow) want = (mrow[x >> 3] >> (x & 7)) & 1 ? ls : 0;
            else { if (!v || g_slotKind[v]) continue; want = ls; }   // no mask: only new land in sprite colours
            if (v == want) continue;
            row[x] = want; n++;
            x1 = x < x1 ? x : x1; x2 = x > x2 ? x : x2; y1 = y < y1 ? y : y1; y2 = y > y2 ? y : y2;
        }
    }
    static int logged = 0;
    if (n && logged++ < 40) logf("land: %d pixels set to the collision mask (%s) at %d,%d..%d,%d\n", n, useMask ? "mask" : "no mask: sprite colours only", x1, y1, x2, y2);
}

static void flattenLand() {
    if (!g_landMode || !g_display) return;
    BYTE *pal = *(BYTE **)(g_display + 0x311C + 4 * 3);
    if (!pal || readable(pal, 0x710) < 0x710) return;
    int used = *(short *)(pal + 0x606), n = 0;
    static bool dumped = false;
    if (g_research && !dumped && used > 0) {
        dumped = true;
        for (int i = 0; i < used && i < 256; i++) { BYTE sl = pal[0x608 + i]; logf("pal3 #%3d slot %3d %06lX\n", i, sl, *(DWORD *)(pal + 4 + 4 * sl) & 0xFFFFFF); }
    }
    classifyLand(pal, used);
    if (!g_classified) return;   // wait for the first worm render (DDGame) – otherwise the sky would be greyed too
    for (int i = 0; i < used && i < 256; i++) {
        BYTE slot = pal[0x608 + i];
        if (!slot || g_slotKind[slot] == 3) continue;
        DWORD *c = (DWORD *)(pal + 4 + 4 * slot);
        DWORD want = g_slotKind[slot] == 2 ? g_holeColour : g_landColour;
        if ((*c & 0xFFFFFF) == want) continue;
        *c = (*c & 0xFF000000) | want;
        pal[0x404 + slot] = 1;
        n++;
    }
    if (!n) return;
    *(WORD *)(pal + 0x708) = 1;
    static int logged = 0;
    if (logged++ < 5) logf("land: %d of %d map colours recoloured (land %06lX, holes %06lX)\n", n, used, g_landColour, g_holeColour);
}

typedef int(__fastcall *HandleMessage_t)(BYTE *, DWORD, void *, int, int, void *);
typedef void(__fastcall *DrawRect_t)(void *, int, DWORD, int, int, int, int, DWORD);
static void *g_queue = nullptr;      // render queue (first DrawRect argument, same every frame)
static DrawRect_t origDrawRect = nullptr;
static int g_water = 0;           // water level (16.16) of the current frame, 0 = not seen yet
static bool g_frontStrip = false; // the 0x20001 strip came this frame → detail >= 1
static const int STRIP = 44 << 16;
void queuePeek();   // render demo, see below
// Render passes: the sky rect (layer 0x1B0000) comes once per picture (wkBallisticHistory) → pass counter.
static DWORD g_pass = 0;
// Hatching is not drawn here any more but in the extras pass (see "render budget"): here we only remember where the
// water is. (Before 2026-12-13 the hatching covered the whole water rect, x −2046..3966, plus 1000 px depth:
// ~1400 points ≈ 17 KB of the 65 KB render queue, every frame.)
static int g_hatchWater = 0, g_hatchX1 = 0, g_hatchX2 = 0; static DWORD g_hatchCol = 0, g_hatchPass = 0;
static void installDrawScaled();
static void __fastcall hookDrawRect(void *q, int edx, DWORD layer, int x1, int y1, int x2, int y2, DWORD colour) {
    static int logged = 0;
    g_queue = q;
    if (layer == 0x1B0000) g_pass++;
    installDrawScaled();   // on-screen notes: needs the display (known once sprites are loaded)
    queuePeek();
    if (g_research) {   // research: distinct (layer, colour) of DrawRect calls
        static DWORD seen[64]; static int ns = 0;
        DWORD key = (layer & 0xFFFFFF) << 8 ^ colour;
        bool f = false; for (int i = 0; i < ns; i++) if (seen[i] == key) { f = true; break; }
        if (!f && ns < 64) { seen[ns++] = key; logf("rect: layer 0x%lX colour 0x%08lX  x %d..%d y %d..%d\n", layer, colour, x1 >> 16, x2 >> 16, y1 >> 16, y2 == 0x7FFFFFFF ? -1 : y2 >> 16); }
    }
    flattenLand();
    if (!g_waterMode) { origDrawRect(q, edx, layer, x1, y1, x2, y2, colour); return; }
    bool back = layer == 0x1A0004 && y2 - y1 == STRIP, front = layer == 0x20001 && y2 - y1 == STRIP;
    bool deep = layer == 0x170000 && y2 == 0x7FFFFFFF;
    if (!back && !front && !deep) { origDrawRect(q, edx, layer, x1, y1, x2, y2, colour); return; }
    if (logged < 6) { logged++; logf("water rect layer 0x%lX x %d..%d y %d..%d colour 0x%08lX\n", layer, x1 >> 16, x2 >> 16, y1 >> 16, y2 == 0x7FFFFFFF ? -1 : y2 >> 16, colour); }
    if (back) { if (!g_water) g_water = y2; return; }
    if (front) { if (!g_water) g_water = y1 + (4 << 16); g_frontStrip = true; return; }
    // deep water: last call of the frame
    int water = g_water ? g_water : g_frontStrip ? y1 - (40 << 16) : y1 + (4 << 16);
    g_water = 0; g_frontStrip = false;
    if (g_waterMode == 2) {
        DWORD c = g_lineColour ? g_lineColour : colour;
        origDrawRect(q, 0, g_lineLayer, x1, water, x2, water + (g_lineWidth << 16), c);
        if (g_hatch) { g_hatchWater = water; g_hatchX1 = x1; g_hatchX2 = x2; g_hatchCol = g_hatchColour ? g_hatchColour : c; g_hatchPass = g_pass; }
    }
}
static void installWaterRects() {
    static const BYTE pat[] = {0x68, 0x00, 0x00, 0x17, 0x00, 0x33, 0xD2, 0xE8};
    BYTE *p = find("DrawRect (water)", pat, "xxxxxxxx");
    if (!p) { logf("water fill stays\n"); return; }
    BYTE *fn = p + 12 + *(int32_t *)(p + 8);
    bool ret18 = false;
    for (BYTE *q = fn; q < fn + 0x100; q++)
        if (q[0] == 0xC2 && q[1] == 0x18 && q[2] == 0x00) { ret18 = true; break; }
    if (!ret18) { logf("DrawRect at 0x%08lX: no ret 0x18 – unknown version, water fill stays\n", (DWORD)fn); return; }
    static const BYTE polyPat[] = "\x8b\x88\x04\x00\x01\x00\x8d\x14\x7f\x03\xd2\x03\xd2\x81\xf9\x00\x08\x00\x00\x53\x8d\x5a\x1c\x7d\x58\x56\x8b\x30\x2b\xf3\x78\x50\x89\x30";
    g_drawPolyline = find("DrawPolyline", polyPat, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
    if (MH_CreateHook(fn, (void *)&hookDrawRect, (void **)&origDrawRect) == MH_OK && MH_EnableHook(fn) == MH_OK)
        logf("DrawRect hooked at 0x%08lX\n", (DWORD)fn);
    else logf("DrawRect hook FAILED\n");
}


// ---------------------------------------------------------------- objects as hitboxes ([Objects] Mode=hitbox)
// Every game object keeps its collision mask (CColMask) at +0xDC (2026-12-03): +0xC width, +0x10 height,
// +0x14/+0x18 anchor (object position − mask origin), +0x1C bitmap for sub-pixel shift 0 (get pixel = vtable+0x10,
// __thiscall(x, y)). Mine + projectiles: 7×5, crate 24×29, oil drum "shield" 20×27, arrow 1 px, worm 9×16.
// Instead of the object's own RENDER_SCENE the shape is drawn with DrawRect: filled when small, else 1-px outline.
static int g_objMode = 0;
static DWORD g_objColour = 0;        // palette index (found: nearest to ObjectColour among the sprite colours)
static DWORD g_objRGB = 0x0000FF;    // R | G<<8 | B<<16
static DWORD g_objLayer = 0x20000;
struct Run { short y, x1, x2; };
struct Shape { int ax, ay, w, h, n; Run runs[512]; };
static std::map<DWORD, Shape *> g_shapes;
static bool g_objPicked = false;     // object colour chosen for this match (reset by newMatch)
typedef int(__fastcall *GetPixel_t)(void *, DWORD, int, int);
static Shape *shapeOf(BYTE *mask, bool fill = false) {
    DWORD key = (DWORD)mask ^ (fill ? 1 : 0);
    auto it = g_shapes.find(key);
    if (it != g_shapes.end()) return it->second;
    Shape *sh = nullptr;
    if (mask && readable(mask, 0x20) >= 0x20) {
        int w = *(int *)(mask + 0xC), h = *(int *)(mask + 0x10);
        BYTE *bmp = *(BYTE **)(mask + 0x1C);
        if (w > 0 && h > 0 && w <= 256 && h <= 256 && bmp && readable(bmp, 8) >= 8) {
            GetPixel_t get = *(GetPixel_t *)(*(BYTE **)bmp + 0x10);
            static bool px[256][256];
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) px[y][x] = get(bmp, 0, x, y) != 0;
            sh = new Shape(); sh->ax = *(int *)(mask + 0x14); sh->ay = *(int *)(mask + 0x18); sh->w = w; sh->h = h; sh->n = 0;
            int area = 0; for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) area += px[y][x];
            bool outline = !fill && area > 64;
            for (int y = 0; y < h && sh->n < 512; y++)
                for (int x = 0; x < w && sh->n < 512; x++) {
                    auto on = [&](int xx, int yy) { return xx >= 0 && yy >= 0 && xx < w && yy < h && px[yy][xx]; };
                    auto keep = [&](int xx) { return on(xx, y) && (!outline || !on(xx - 1, y) || !on(xx + 1, y) || !on(xx, y - 1) || !on(xx, y + 1)); };
                    if (!keep(x)) continue;
                    int x2 = x; while (x2 + 1 < w && keep(x2 + 1)) x2++;
                    sh->runs[sh->n++] = {(short)y, (short)x, (short)x2};
                    x = x2;
                }
            logf("objects: mask %p %dx%d anchor %d,%d area %d -> %d runs (%s)\n", mask, w, h, sh->ax, sh->ay, area, sh->n, outline ? "outline" : "filled");
        }
    }
    g_shapes[key] = sh;
    return sh;
}
static int g_craterMode = 1;   // [Objects] Crater=1: 1-px circle of the explosion size around projectiles
// Explosion preview rings as polylines (one render command, or 16 for dashed – the render queue holds ~0x800).
// Solid = active danger (flying projectile, triggered mine, drum about to go off), dashed = passive potential
// (oil drum, mine waiting). Radius = explosion power for now (to be checked against real craters).
// Double Damage (3.8.1, Ghidra 2026-12-13): the utility toggles bit 4 (0x10) of the team's flag word
// DDGame+0x4628+team·0x51C (FireFinal type 4 / 0x13 → 0x51E8C0; neighbours: bit 0 low gravity, 1 fast walk, 2 laser
// sight, 3 invisibility, 5 crate spy). At the start of that team's turn (0x55FDA0) – or at once when used mid-turn
// (0x55DD58) – the game sets the GLOBAL multiplier DDGame+0x5F0 = 2; turn end puts it back to 1 (0x55C205, 0x5607FD).
// The weapon's numbers stay as they are: the multiplier is applied when something explodes – crater radius
// (0x506120: landscape vtable+8 gets 0x5F0 · size), worm damage (CTaskWorm::Message 0x510B40: 0x5F0 · damage after the
// distance falloff), push reach of objects (0x4FF390: (0x5F0 · size + 2) · 2 px; 0x5506F0: (0x5F0 · size + 1) · 4 px),
// close-combat hits (0x51DCF0) and the CPU's damage estimate (0x54A130). Global = for this turn EVERYTHING that blows
// up is doubled: also mines and oil drums, whoever placed them.
static int dmgMult() {
    if (!g_ddgame || readable(g_ddgame + 0x5F0, 4) < 4) return 1;
    int m = *(int *)(g_ddgame + 0x5F0);
    return m >= 1 && m <= 4 ? m : 1;
}
static void ringRaw(int cx, int cy, int r, DWORD colour, int style);
// Three radii per explosion of size s (3.8.1, 2026-12-13), m = Double Damage multiplier:
//  - damage + push: CGameTask 0x4FF390 – R = (m·s + 2) · 2 px, EUCLIDEAN distance to the object's centre (DDGame+0x5C4 =
//    0x5755D0/0x575590, both normalise the vector); amount = s · (R − d) / R, added to the object's +0xD4 (= damage taken,
//    the worm multiplies it by m again in CTaskWorm::Message), push ∝ the same amount. Same R for damage and push.
//  - hole: landscape vtable+8 0x57C820 with m·s: ≤ 100 one of 16 stamps (radius ≈ m·s + 5 incl. the rim), > 100 a circle.
//  - 0x5506F0 (Manhattan, (m·s + 1) · 4 px) pushes something with position at +0x40/+0x44 – not a CGameTask, probably
//    visual particles; not drawn.
// Main ring = the hole (what the land loses, aik 2026-12-13). Ctrl+R ([Objects] KeyRings) adds the damage + push area
// as a dashed ring around it (about twice as far).
static int g_ringsExtra = 0;
// Hole radius for size m·s, measured in the collision mask (Landscape+0x914) after a whole match (aik's replay
// 2026-12-13 19.18.15): size 50 → 49, 60 → 62, 90 → 87, 100 → 100. The +8 stamps are the hole GROWN by 5 px (the
// rim the game paints dark, without collision) → hole = half the stamp − 5; the 16 stamps make it jump in ~6-px steps.
static int craterRadius(int ms) {
    if (ms > 100) return std::min(ms, 200);
    BYTE *land = g_ddgame && readable(g_ddgame + 0x20, 4) >= 4 ? *(BYTE **)(g_ddgame + 0x20) : nullptr;
    int k = std::clamp(ms, 0, 100) * 15 / 100;
    BYTE *st = land && readable(land + 8 + 4 * k, 4) >= 4 ? *(BYTE **)(land + 8 + 4 * k) : nullptr;
    if (st && readable(st + 0x14, 4) >= 4 && *(int *)(st + 0x14) > 10 && *(int *)(st + 0x14) < 500) return *(int *)(st + 0x14) / 2 - 5;
    return ms;
}
static int damageRadius(int size) { return (dmgMult() * size + 2) * 2; }
// Explosion ring for size s: the hole; Double Damage = 2-px line (r and r+1) so the state shows.
// dmgStyle: how the Ctrl+R damage ring is drawn (1 dashed; resting mines/drums: 0 solid in their dim colour – aik).
static void ring(int cx, int cy, int size, DWORD colour, int style, int dmgStyle = 1) {
    int m = dmgMult(), R = craterRadius(m * size);
    ringRaw(cx, cy, R, colour, style);
    if (m > 1) ringRaw(cx, cy, R + 1, colour, style);
    if (g_ringsExtra) { int Rd = damageRadius(size); ringRaw(cx, cy, Rd, colour, dmgStyle); if (m > 1) ringRaw(cx, cy, Rd + 1, colour, dmgStyle); }
}
// Colours for objects at rest (aik 2026-12-13): waiting mines / cold drums get solid rings in a darker red instead of
// dashed ones (many dashed rings made the picture restless and cost much budget); dud mines are drawn just a little
// lighter than the land, without any ring.
static DWORD nearestSlot(DWORD rgb);
static DWORD g_restRGB = 0x0A2476, g_restCol = 0, g_dudCol = 0;
static void restColours() {
    static DWORD gen = 0xFFFFFFFF; extern DWORD g_matchGenPublic;
    if (gen == g_matchGenPublic || !g_display) return;
    gen = g_matchGenPublic;
    g_restCol = nearestSlot(g_restRGB);
    DWORD l = g_landColour, d = 0;
    for (int sh = 0; sh < 24; sh += 8) d |= (DWORD)std::min(255, (int)(l >> sh & 0xFF) + 0x20) << sh;
    g_dudCol = nearestSlot(d);
    logf("colours: resting rings slot %lu, dud mines slot %lu (land %06lX -> %06lX)\n", g_restCol, g_dudCol, l, d);
    for (int k = 1; k <= 2; k++) { BYTE *pal = *(BYTE **)(g_display + 0x311C + 4 * k);   // dark reds on offer
        if (pal && readable(pal, 0x710) >= 0x710) { int used = *(short *)(pal + 0x606); char line[600]; int q = 0;
            for (int i = 0; i < used && i < 256 && q < 560; i++) { BYTE sl = pal[0x608 + i]; DWORD c = *(DWORD *)(pal + 4 + 4 * sl) & 0xFFFFFF;
                int r = c & 0xFF, g = c >> 8 & 0xFF, b = c >> 16; if (r > 2 * g + 10 && r > 2 * b + 10 && r < 0xC0) q += sprintf(line + q, "%d:%02X%02X%02X ", sl, r, g, b); }
            logf("colours: palette #%d dark reds (slot:RRGGBB) %s\n", k, q ? line : "-"); } }
    for (int k = 1; k <= 2; k++) { BYTE *pal = *(BYTE **)(g_display + 0x311C + 4 * k);
        if (pal && readable(pal, 0x710) >= 0x710 && g_restCol < 256) logf("colours: palette #%d slot %lu = %06lX (resting, wanted %06lX)\n", k, g_restCol, *(DWORD *)(pal + 4 + 4 * g_restCol) & 0xFFFFFF, g_restRGB); }
}
static void ringRaw(int cx, int cy, int r, DWORD colour, int style) {   // style 0 solid, 1 dashed, 2 dotted
    if (!g_queue || !g_drawPolyline || r <= 0 || r > 1000) return;
    // points: solid rings adapt to their size (a point every ~6 px, 12..32) – small rings were as expensive as big
    // ones; dashed/dotted keep their fixed pattern
    const int N = style == 2 ? 48 : style == 1 ? 32 : std::clamp((int)(r * 6.2832 / 6), 12, 32);
    int32_t pts[(48 + 1) * 3];
    for (int i = 0; i <= N; i++) {
        double a = 2 * 3.14159265358979 * i / N;
        pts[3 * i] = (cx << 16) + (int)lround(cos(a) * r * 65536.0);
        pts[3 * i + 1] = (cy << 16) + (int)lround(sin(a) * r * 65536.0);
        pts[3 * i + 2] = 0;
    }
    if (style == 0) { drawPolyline(g_queue, N + 1, pts, colour); return; }
    for (int i = 0; i < N; i += style == 2 ? 3 : 2) {
        if (style == 2) {   // dot: a 1-px stub at the point
            int32_t d[6] = {pts[3 * i], pts[3 * i + 1], 0, pts[3 * i] + 0x10000, pts[3 * i + 1], 0};
            drawPolyline(g_queue, 2, d, colour);
        } else drawPolyline(g_queue, 2, pts + 3 * i, colour);
    }
}
// ---------------------------------------------------------------- trails ([Trails], aik 2026-12-12)
// A line behind projectiles and/or worms. Points are recorded at each render of the object (only when it moved ≥ 1 px),
// each with its game frame (GS+0x5CC, the frame counter – the gas cloud's "every 11 frames" uses it) and its turn
// (counted at message 0x18 = turn end). A gap of > 3 frames (object gone, address reused) starts a new segment.
//   Length = frames of tail shown per segment (0 = whole), Keep = turn | turns:N | all (how long trails stay).
struct TrailPt { int x, y, frame, turn; };
struct TrailSeg { DWORD colour; int lastFrame; size_t simpDone = 0; std::vector<TrailPt> pts; };
static std::vector<TrailSeg> g_trails;
static std::map<BYTE *, int> g_trailOf;   // object → index in g_trails
static int g_trailProj = 0, g_trailWorms = 0, g_trailLength = 0, g_trailKeepTurns = 1;   // keep 0 = all
static int g_turn = 0, g_turnFrame = -1, g_lastFrame = 0;
static size_t g_trailPoints = 0;
static const size_t TRAIL_MAX_POINTS = 30000;
static std::map<BYTE *, DWORD> g_wormTrailColour;   // worm → its drawn colour (team), for its trail
static void notify(const char *fmt, ...);
static int g_noteMode = 2;   // 2 = on (typed, Seconds), 1 = brief (at once, 1.5 s), 0 = off – Ctrl+I
static void notifyForce(const char *fmt, ...);
static int frameOf(BYTE *obj) {
    BYTE *gs = readable(obj + 0x2C, 4) >= 4 ? *(BYTE **)(obj + 0x2C) : nullptr;
    return gs && readable(gs + 0x5CC, 4) >= 4 ? *(int *)(gs + 0x5CC) : g_lastFrame;
}
// Thinning (aik 2026-12-13: "trails of older turns without dropouts"): a trail point is recorded every game frame,
// but a flight arc is smooth – Ramer-Douglas-Peucker keeps only the points the line really needs: everything that
// lies within eps of the simplified line is dropped (straight pieces shrink to their ends, bounces and curves stay).
// eps grows a little with age: 0.7 px while recording, 1 px once the turn is over, 1.5 px from three turns back
// (a worm walking over pixel terrain makes 1-px stairs – below 0.7 px nothing would be saved there).
// (Each pass works on the already thinned line, so errors could add up – that's why it runs only at those steps.)
static void rdp(TrailSeg &s, size_t from, size_t to, double epsPx) {
    if (to >= s.pts.size() || to < from + 2) return;
    const double e2 = epsPx * epsPx * 65536.0 * 65536.0;   // squared, in 16.16 units
    std::vector<char> keep(to - from + 1, 0);
    keep.front() = keep.back() = 1;
    std::vector<std::pair<size_t, size_t>> stack{{from, to}};
    while (!stack.empty()) {
        auto [a, b] = stack.back(); stack.pop_back();
        if (b < a + 2) continue;
        double ax = s.pts[a].x, ay = s.pts[a].y, dx = s.pts[b].x - ax, dy = s.pts[b].y - ay, len2 = dx * dx + dy * dy;
        double best = -1; size_t bi = a;
        for (size_t i = a + 1; i < b; i++) {
            double px = s.pts[i].x - ax, py = s.pts[i].y - ay, d2;
            if (len2 <= 0) d2 = px * px + py * py;
            else { double c = px * dy - py * dx; d2 = c * c / len2; double t = (px * dx + py * dy) / len2;
                   if (t < 0) d2 = px * px + py * py; else if (t > 1) { double qx = px - dx, qy = py - dy; d2 = qx * qx + qy * qy; } }
            if (d2 > best) { best = d2; bi = i; }
        }
        if (best > e2) { keep[bi - from] = 1; stack.push_back({a, bi}); stack.push_back({bi, b}); }
    }
    size_t w = from;
    for (size_t i = from; i <= to; i++) if (keep[i - from]) s.pts[w++] = s.pts[i];
    size_t removed = to + 1 - w;
    s.pts.erase(s.pts.begin() + w, s.pts.begin() + to + 1);
    g_trailPoints -= removed;
    if (s.simpDone > to) s.simpDone -= removed; else if (s.simpDone > w - 1) s.simpDone = w - 1;
}
static void trailClear() { g_wormTrailColour.clear(); g_trails.clear(); g_trailOf.clear(); g_trailPoints = 0; g_turn = 0; g_turnFrame = -1; }
static void trailTurnEnd(int frame) {
    if (frame == g_turnFrame) return;   // one turn end per frame, however many objects get the message
    g_turnFrame = frame; g_turn++;
    size_t before = g_trailPoints;
    if (g_trailKeepTurns > 0) {
        int oldest = g_turn - g_trailKeepTurns + 1;   // drop points of turns that are over
        for (auto &s : g_trails) {
            size_t k = 0; while (k < s.pts.size() && s.pts[k].turn < oldest) k++;
            if (k) { g_trailPoints -= k; s.pts.erase(s.pts.begin(), s.pts.begin() + k); s.simpDone = s.simpDone > k ? s.simpDone - k : 0; }
        }
    }
    // thin the turns that just reached age 1 and age 3 (see rdp above), run by run
    for (auto &s : g_trails) {
        for (int age : {1, 3}) {
            int t = g_turn - age;
            size_t a = 0;
            while (a < s.pts.size() && s.pts[a].turn != t) a++;
            size_t b = a; while (b + 1 < s.pts.size() && s.pts[b + 1].turn == t) b++;
            if (a < s.pts.size()) rdp(s, a, b, age == 1 ? 1.0 : 1.5);
        }
    }
    {   static int tl = 0; if (tl++ < 40) logf("turn end at frame %d -> turn %d (%u trail points, %u after thinning, %u segments)\n", frame, g_turn,
                                            (unsigned)before, (unsigned)g_trailPoints, (unsigned)g_trails.size()); }
}
static void trailPoint(BYTE *obj, int x, int y, DWORD colour) {
    int f = frameOf(obj); g_lastFrame = f;
    auto it = g_trailOf.find(obj);
    if (it == g_trailOf.end() || f - g_trails[it->second].lastFrame > 3 || f < g_trails[it->second].lastFrame) {
        g_trails.push_back({colour, f, 0, {}});
        g_trailOf[obj] = (int)g_trails.size() - 1;
        it = g_trailOf.find(obj);
    }
    TrailSeg &s = g_trails[it->second];
    s.lastFrame = f; s.colour = colour;
    if (!s.pts.empty() && abs(s.pts.back().x - x) < 0x10000 && abs(s.pts.back().y - y) < 0x10000) return;
    s.pts.push_back({x, y, f, g_turn}); g_trailPoints++;
    // thin while recording: every 64 new points, all but the newest few (the line keeps growing at its end)
    if (s.pts.size() > s.simpDone + 64 + 4) { size_t to = s.pts.size() - 4; rdp(s, s.simpDone, to, 0.7); s.simpDone = s.pts.size() - 4; }
    if (g_trailLength > 0 && s.pts.size() > (size_t)g_trailLength * 2) {   // keep memory bounded: older than the tail
        size_t cut = s.pts.size() - g_trailLength; s.pts.erase(s.pts.begin(), s.pts.begin() + cut); g_trailPoints -= cut;
        s.simpDone = s.simpDone > cut ? s.simpDone - cut : 0; }
    while (g_trailPoints > TRAIL_MAX_POINTS && !g_trails.empty()) {   // "all": drop the oldest segments
        g_trailPoints -= g_trails.front().pts.size(); g_trails.erase(g_trails.begin());
        g_trailOf.clear();   // indices moved – live objects simply start new segments
    }
}
// Live trail hotkeys (purely local drawing – can never desync). Default Ctrl+T: off → projectiles → worms → both;
// Ctrl+Shift+T: keep this turn → last 3 turns → whole match. Ini: [Trails] KeyWhat=, KeyKeep= (e.g. "Ctrl+T", "F9", "none").
struct HotKey { int vk = 0; bool ctrl = false, alt = false, shift = false; };
static HotKey g_keyWhat, g_keyKeep, g_keyRings, g_keyNotes;
static char g_keyWhatName[32] = "", g_keyKeepName[32] = "", g_keyRingsName[32] = "", g_keyNotesName[32] = "";
static HotKey parseKey(const char *spec) {
    HotKey k; std::string s; for (const char *c = spec; *c; c++) if (*c != ' ') s += (char)toupper((unsigned char)*c);
    if (s.empty() || s == "NONE") return k;
    size_t start = 0;
    while (true) {
        size_t plus = s.find('+', start);
        std::string part = s.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        if (plus == std::string::npos) {
            if (part.size() == 1 && isalnum((unsigned char)part[0])) k.vk = part[0];
            else if (part.size() >= 2 && part[0] == 'F' && isdigit((unsigned char)part[1])) k.vk = VK_F1 + atoi(part.c_str() + 1) - 1;
            else if (part.rfind("0X", 0) == 0) k.vk = (int)strtol(part.c_str(), nullptr, 16);
            return k;
        }
        if (part == "CTRL") k.ctrl = true; else if (part == "ALT") k.alt = true; else if (part == "SHIFT") k.shift = true;
        start = plus + 1;
    }
}
static void pollTrailKeys() {
    static DWORD last = 0; static bool wasWhat = false, wasKeep = false, wasRings = false, wasNotes = false;
    DWORD now = GetTickCount(); if (now - last < 30) return; last = now;
    DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid != GetCurrentProcessId()) { wasWhat = wasKeep = wasRings = wasNotes = false; return; }
    auto held = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    auto down = [&](const HotKey &k) { return k.vk && held(k.vk) && held(VK_CONTROL) == k.ctrl && held(VK_MENU) == k.alt && held(VK_SHIFT) == k.shift; };
    bool w = down(g_keyWhat), k = down(g_keyKeep);
    if (w && !wasWhat) {
        int m = (g_trailProj ? 1 : 0) | (g_trailWorms ? 2 : 0);
        m = (m + 1) & 3; g_trailProj = m & 1; g_trailWorms = (m >> 1) & 1;
        logf("hotkey: trails projectiles %d worms %d\n", g_trailProj, g_trailWorms);
        static const char *what[4] = {"off", "projectiles", "worms", "projectiles + worms"};
        notify("trails: %s  (%s)", what[m], g_keyWhatName);
    }
    if (k && !wasKeep) {
        g_trailKeepTurns = g_trailKeepTurns == 1 ? 3 : g_trailKeepTurns == 3 ? 0 : 1;
        logf("hotkey: trails keep %d turns (0 = all)\n", g_trailKeepTurns);
        notify("trails kept: %s  (%s)", g_trailKeepTurns == 1 ? "this turn" : g_trailKeepTurns == 0 ? "whole match" : "last 3 turns", g_keyKeepName);
    }
    bool r = down(g_keyRings), n = down(g_keyNotes);
    if (r && !wasRings) {
        g_ringsExtra = !g_ringsExtra;
        logf("hotkey: damage rings %d\n", g_ringsExtra);
        notify("blast rings: %s  (%s)", g_ringsExtra ? "hole + damage/push area (dashed)" : "hole only", g_keyRingsName);
    }
    if (n && !wasNotes) {
        g_noteMode = (g_noteMode + 2) % 3;   // on → brief → off → on
        logf("hotkey: notes mode %d\n", g_noteMode);
        static const char *nm[3] = {"off", "brief", "on"};
        notifyForce("notes: %s  (%s)", nm[g_noteMode], g_keyNotesName);
    }
    wasWhat = w; wasKeep = k; wasRings = r; wasNotes = n;
}
// Trails are drawn by age, newest first: this turn, then the turn before … – so when the budget runs out, the oldest
// go first. Pieces outside the screen cost nothing (bounding box test). Returns false if something did not fit.
struct TrailRun { int age; size_t seg, from, to; };
static bool trailDraw(Budget &b, bool haveView, int vx0, int vy0, int vx1, int vy1, int minAge, int maxAge) {
    if (!g_queue || !g_drawPolyline || !(g_trailProj || g_trailWorms)) return true;
    static std::vector<TrailRun> runs; runs.clear();
    for (size_t si = 0; si < g_trails.size(); si++) {
        const TrailSeg &s = g_trails[si];
        size_t from = 0;
        if (g_trailLength > 0) { int last = s.pts.empty() ? 0 : s.pts.back().frame; while (from < s.pts.size() && s.pts[from].frame < last - g_trailLength) from++; }
        for (size_t a = from; a < s.pts.size();) {
            size_t e = a; while (e + 1 < s.pts.size() && s.pts[e + 1].turn == s.pts[a].turn) e++;
            int age = g_turn - s.pts[a].turn;
            size_t start = a > from ? a - 1 : a;   // join to the previous run: no gap at turn changes
            if (age >= minAge && age <= maxAge && e > start) runs.push_back({age, si, start, e});
            a = e + 1;
        }
    }
    std::stable_sort(runs.begin(), runs.end(), [](const TrailRun &p, const TrailRun &q) { return p.age < q.age; });
    static int32_t pts[128 * 3];
    bool all = true;
    for (const TrailRun &r : runs) {
        const TrailSeg &s = g_trails[r.seg];
        if (haveView) {
            int x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
            for (size_t i = r.from; i <= r.to; i++) { int x = s.pts[i].x >> 16, y = s.pts[i].y >> 16;
                x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
            if (x1 < vx0 || x0 > vx1 || y1 < vy0 || y0 > vy1) continue;
        }
        int n = 0; bool ok = true;
        for (size_t i = r.from; i <= r.to && ok; i++) {
            pts[3 * n] = s.pts[i].x; pts[3 * n + 1] = s.pts[i].y; pts[3 * n + 2] = 0; n++;
            if (n == 128) { ok = b.take(n); if (ok) drawPolyline(g_queue, n, pts, s.colour); pts[0] = pts[3 * 127]; pts[1] = pts[3 * 127 + 1]; n = 1; }
        }
        if (ok && n > 1) { ok = b.take(n); if (ok) drawPolyline(g_queue, n, pts, s.colour); }
        if (!ok) all = false;
    }
    return all;
}
struct BlastFill { int cx, cy, size; };
static std::vector<BlastFill> g_blastFill;   // explosion fills of this picture, drawn in the extras pass
// Markers for hidden sprites without an object of our own: airstrike planes (airjet*.spr) → a box outline,
// explosion graphics (circle*/elipse*, number = size) → two concentric rings in the object colour.
struct CraterRec { int x, y, r, size; DWORD tick; };   // size = what the landscape got (m·s)
static std::deque<CraterRec> g_craters;   // recent holes: the explosion fill takes its radius from here
static void spriteMarker(int kind, int x, int y, int size) {
    if (!g_queue || !g_drawPolyline || !g_objColour) return;
    int cx = x >> 16, cy = y >> 16;
    if (kind == SK_PLANE) {
        const int u = 1 << 16, w = 24, h = 9;
        int32_t pts[5 * 3] = {x - w * u, y - h * u, 0, x + w * u, y - h * u, 0, x + w * u, y + h * u, 0, x - w * u, y + h * u, 0, x - w * u, y - h * u, 0};
        drawPolyline(g_queue, 5, pts, g_objColour);
    } else if (kind == SK_BLAST) {
        // the acute explosion: its area filled with concentric 1-px rings, 3 px apart (aik 2026-12-12)
        // Fill = the graphic's own size (0x506120 hands the UNmultiplied size to the effect calls 0x547310/0x547510 –
        // probably where the graphic comes from, unchecked); with Double Damage the real crater is bigger → its outline as a 2-px ring on top.
        // The fill costs ~1000 points (≈ 13 KB of the 65 KB queue) for a size-100 blast – eight cluster blasts at once
        // filled the queue on their own (2026-12-13). So: the outline at once, the fill in the extras pass
        // (end of the picture, by priority, see "render budget").
        // Radius: the hole the game cut here (crater hook, last 3 s, ≤ 12 px away) – exact, Double Damage included.
        // Without one: the stamp for size × multiplier. (The graphic itself is chosen from the UNmultiplied size –
        // with Double Damage it looked smaller than the hole, aik 2026-12-13.) Ctrl+R: damage area dashed around it.
        int R = craterRadius(size * dmgMult()); DWORD now = GetTickCount();
        // the crater hook knows m·s exactly → hole and damage area from it
        int Rd = damageRadius(size);
        for (auto it = g_craters.rbegin(); it != g_craters.rend(); ++it)
            if (now - it->tick < 3000 && abs(it->x - cx) <= 12 && abs(it->y - cy) <= 12) { Rd = (it->size + 2) * 2; R = craterRadius(it->size); break; }
        ringRaw(cx, cy, R, g_objColour, 0);
        if (dmgMult() > 1) ringRaw(cx, cy, R + 1, g_objColour, 0);
        if (g_ringsExtra) ringRaw(cx, cy, Rd, g_objColour, 1);
        if (g_blastFill.size() < 64) g_blastFill.push_back({cx, cy, R});
    }
}
static DWORD nearestSlot(DWORD rgb);
// Diamond |dx|+|dy| = r: the mine's trigger range (CTaskMine::GetTarget 0x507140 uses Manhattan distance
// between mine and worm centres, 3.8.1, 2026-12-12). One solid line in a dimmed colour: dotted cost ~48 render
// commands per mine, which many mines would push past the render queue's ~0x800.
static void triggerDiamond(int cx, int cy, int r) {
    if (!g_queue || !g_drawPolyline || r <= 0 || r > 400) return;
    restColours(); DWORD dim = g_restCol;   // same dark red as the resting ring (aik: holds the mine display together)
    if (!dim) return;
    int32_t p[5 * 3] = {cx << 16, (cy - r) << 16, 0, (cx + r) << 16, cy << 16, 0, cx << 16, (cy + r) << 16, 0,
                        (cx - r) << 16, cy << 16, 0, cx << 16, (cy - r) << 16, 0};
    drawPolyline(g_queue, 5, p, dim);
}
static void drawCircle(int cx, int cy, int r, DWORD colour) {
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        const int pts[8][2] = {{x, y}, {y, x}, {-y, x}, {-x, y}, {-x, -y}, {-y, -x}, {y, -x}, {x, -y}};
        for (auto &p : pts) { int px = cx + p[0], py = cy + p[1]; origDrawRect(g_queue, 0, g_objLayer, px << 16, py << 16, (px + 1) << 16, (py + 1) << 16, colour); }
        y++;
        if (err < 0) err += 2 * y + 1; else { x--; err += 2 * (y - x) + 1; }
    }
}
static bool drawHitbox(BYTE *obj, DWORD colour = 0xFFFFFFFF, bool fill = false, int everyNthRow = 1, int fromRow = 0) {
    if (colour == 0xFFFFFFFF) colour = g_objColour;
    if (!g_queue || !origDrawRect || readable(obj, 0xE0) < 0xE0) return false;
    Shape *sh = shapeOf(*(BYTE **)(obj + 0xDC), fill);
    if (!sh) return false;
    int px = *(int *)(obj + 0x84) >> 16, py = *(int *)(obj + 0x88) >> 16;
    for (int i = 0; i < sh->n; i++) {
        const Run &r = sh->runs[i];
        int x = px - sh->ax + r.x1, y = py - sh->ay + r.y;
        if (everyNthRow > 1 && (r.y % everyNthRow)) continue;
        if (r.y < fromRow) continue;
        origDrawRect(g_queue, 0, g_objLayer, x << 16, y << 16, (px - sh->ax + r.x2 + 1) << 16, (y + 1) << 16, colour);
    }
    return true;
}
static DWORD nearestSlot(DWORD rgb) {   // rgb = R | G<<8 | B<<16, among palettes #1/#2
    long best = 0x7FFFFFFF; DWORD slot = 0;
    for (int k = 1; k <= 2 && g_display; k++) {
        BYTE *pal = *(BYTE **)(g_display + 0x311C + 4 * k);
        if (!pal || readable(pal, 0x710) < 0x710) continue;
        int used = *(short *)(pal + 0x606);
        for (int i = 0; i < used && i < 256; i++) {
            BYTE sl = pal[0x608 + i]; DWORD c = *(DWORD *)(pal + 4 + 4 * sl) & 0xFFFFFF;
            int dr = (int)(c & 0xFF) - (int)(rgb & 0xFF), dg = (int)(c >> 8 & 0xFF) - (int)(rgb >> 8 & 0xFF), db = (int)(c >> 16) - (int)(rgb >> 16);
            long d = 3L * dr * dr + 4L * dg * dg + 2L * db * db;
            if (d < best) { best = d; slot = sl; }
        }
    }
    return slot;
}
static void pickObjColour() {
    if (!g_display) return;
    long best = 0x7FFFFFFF;
    for (int k = 1; k <= 2; k++) {   // sprite (#1) and water (#2) palettes – #3 (map) gets recoloured
        BYTE *pal = *(BYTE **)(g_display + 0x311C + 4 * k);
        if (!pal || readable(pal, 0x710) < 0x710) continue;
        int used = *(short *)(pal + 0x606);
        for (int i = 0; i < used && i < 256; i++) {
            BYTE sl = pal[0x608 + i]; DWORD c = *(DWORD *)(pal + 4 + 4 * sl) & 0xFFFFFF;
            int dr = (int)(c & 0xFF) - (int)(g_objRGB & 0xFF), dg = (int)(c >> 8 & 0xFF) - (int)(g_objRGB >> 8 & 0xFF), db = (int)(c >> 16) - (int)(g_objRGB >> 16);
            long d = 3L * dr * dr + 4L * dg * dg + 2L * db * db;
            if (d < best) { best = d; g_objColour = sl; }
        }
    }
    logf("objects: colour slot %lu (nearest to %06lX)\n", g_objColour, g_objRGB);
}
template <int N> struct ObjHook {
    static HandleMessage_t orig;
    static int __fastcall fn(BYTE *self, DWORD edx, void *sender, int type, int size, void *data) {
        if (type == 0x18) trailTurnEnd(frameOf(self));
        // trails: recorded at the simulation step (message 2, once per game frame) – not at render, which a slow
        // machine or a video export skips (2026-12-12: a 2 fps export broke every trail into single points)
        if (type == 2 && N == 1 && g_trailProj && g_objColour) trailPoint(self, *(int *)(self + 0x84), *(int *)(self + 0x88), g_objColour);
        if (type == 3 && N == 4 && readable(self, 0x270) >= 0x270) {   // research 2026-12-12: crate types (CCrateDesc at +0x110, PX)
            static std::set<BYTE *> seen;
            if (seen.size() < 50 && seen.insert(self).second) {
                BYTE *d = self + 0x110;
                logf("crate %p at %d,%d type %d amount %d weapon %d weapons %d health %d highlight %d wtype %d\n", self,
                     *(int *)(self + 0x84) >> 16, *(int *)(self + 0x88) >> 16, *(int *)(d + 0x14), *(int *)(d + 0x18), *(int *)(d + 0x1C),
                     *(int *)(d + 0x20), *(int *)(d + 0x13C), *(int *)(d + 0x150), *(int *)(d + 0x154));
            }
        }
        if (type == 3 && N == 3 && readable(self, 0x180) >= 0x180) {   // research 2026-12-12: oil drum "heat" – log changed fields
            static std::map<BYTE *, std::vector<DWORD>> last; static int lines = 0;
            auto &v = last[self];
            std::vector<DWORD> now((DWORD *)(self + 0xF8), (DWORD *)(self + 0x180));
            if (!v.empty() && lines < 400) {
                char s[600]; int k = 0;
                for (size_t i = 0; i < now.size() && k < 520; i++)
                    if (now[i] != v[i]) k += sprintf(s + k, " %X:%lX>%lX", (unsigned)(0xF8 + 4 * i), v[i], now[i]);
                if (k) { lines++; logf("drum %p at %d,%d%s\n", self, *(int *)(self + 0x84) >> 16, *(int *)(self + 0x88) >> 16, s); }
            }
            v = now;
        }
        if (type == 3 && g_objMode) {
            if (!g_objPicked && g_display) { g_objPicked = true; pickObjColour(); }
            DWORD col = g_objColour;
            restColours();
            bool dud = N == 0 && readable(self, 0x140) >= 0x140 && *(int *)(self + 0x138) != 0;
            if (dud && g_dudCol) col = g_dudCol;
            else if ((N == 0 || N == 3) && g_restCol) col = g_restCol;   // mines + drums in the dark "resting" red (aik: fewer signal-red things = calmer picture)
            if (dud) { static std::set<BYTE *> seenDud; if (seenDud.size() < 50 && seenDud.insert(self).second) logf("mine %p is a dud (+0x138), trigger %d\n", self, *(int *)(self + 0x120)); }
            if (N == 4 && readable(self, 0x128) >= 0x128) {   // crates: CCrateDesc at +0x110, type +0x14 (2 = health → green)
                // type 1 = weapon, 2 = health, 4 = utility (test 2026-12-12) – colours as BGR for nearestSlot
                static DWORD green = 0, wood = 0, blue = 0; static DWORD gg = 0xFFFFFFFF; extern DWORD g_matchGenPublic;
                if (gg != g_matchGenPublic && g_display) { gg = g_matchGenPublic; green = nearestSlot(0x20E020); wood = nearestSlot(0x2080D0); blue = nearestSlot(0xFFA040); }
                int ct = *(int *)(self + 0x110 + 0x14);
                DWORD pick = ct == 2 ? green : ct == 1 ? wood : ct == 4 ? blue : 0;
                if (pick) col = pick;
            }
            if (col && drawHitbox(self, col)) {
                // Dud (CTaskMine message 0x5072E0, 2026-12-13): when the fuse runs out with a worm within 2·power + 10, scheme
                // duds on and the game's random number says so, the mine sets +0x138 = 1, fuse and "triggered" to 0 and
                // its trigger range +0x120 to −1 (0 before game version 0x1F) → it never goes off again. No ring then.
                if (N == 0 && !dud && readable(self, 0x130) >= 0x130) {
                    // Mine (3.8.1 Message 0x5072E0, 2026-12-12): explodes with power +0x124 (CreateExplosion(100, power, 0, team));
                    // +0x128 != 0 = triggered, fuse +0x118 counts down 20 per frame. Waiting = dashed ring, triggered = solid.
                    // Trigger range: GetTarget(+0x120) in the mine's step: |dx|+|dy| <= +0x120 → dim diamond.
                    int power = *(int *)(self + 0x124); bool armed = *(int *)(self + 0x128) != 0;
                    int trig = *(int *)(self + 0x120);
                    int mx = *(int *)(self + 0x84) >> 16, my = *(int *)(self + 0x88) >> 16;
                    if (armed) ring(mx, my, power, g_objColour, 0); else if (g_restCol) ring(mx, my, power, g_restCol, 0);
                    if (!armed && trig > 0 && trig < 200) triggerDiamond(mx, my, trig);
                    static std::set<BYTE *> seenMine;
                    if (seenMine.size() < 100 && seenMine.insert(self).second)
                        logf("mine %p trigger %d power %d fuse %d armed %d (+0x124 power, +0x120 trigger, +0x118 fuse)\n", self, trig, power, *(int *)(self + 0x118), armed);
                }
                if (N == 3 && readable(self, 0x114) >= 0x114) {
                    // Oil drum (0x504DF0): CreateExplosion(100, 50, …) + fire. +0x44 set = goes off this frame → solid.
                    bool now = *(int *)(self + 0x44) != 0 || *(int *)(self + 0x104) >= 50;
                    if (now) ring(*(int *)(self + 0x84) >> 16, *(int *)(self + 0x88) >> 16, 50, g_objColour, 0);
                    else if (g_restCol) ring(*(int *)(self + 0x84) >> 16, *(int *)(self + 0x88) >> 16, 50, g_restCol, 0);
                }
                if (N == 3 && readable(self, 0x114) >= 0x114) {
                    // Oil drum heat (found 2026-12-12): +0x104 counts up while fire touches the drum; at 0x32 = 50 it goes
                    // off (+0x110 0 → 1/2). Shown abstractly (aik): the drum's outline fills up from the bottom with heat.
                    int heat = *(int *)(self + 0x104);
                    Shape *full = heat > 0 ? shapeOf(*(BYTE **)(self + 0xDC), true) : nullptr;
                    if (full) {
                        int rows = heat >= 50 ? full->h : full->h * heat / 50;
                        drawHitbox(self, col, true, 1, full->h - rows);
                        static int hl = 0;
                        if (hl < 30) { hl++; logf("drum %p heat %d/50 -> %d of %d rows filled\n", self, heat, rows, full->h); }
                    }
                }
                if (N == 1 && g_craterMode && readable(self, 0x180) >= 0x180) {   // missile: launchdata +0x15C, explosion +0x0C
                    int *ex = (int *)(self + 0x15C + 0x0C);
                    static std::set<BYTE *> seenMissile;
                    if (seenMissile.size() < 300 && seenMissile.insert(self).second) { logf("missile %p launch: size %d speed %d | explosion flags %X bias %d push %d damage %d var %d | Double Damage x%d\n", self,
                        *(int *)(self + 0x15C), *(int *)(self + 0x160), ex[0], ex[1], ex[2], ex[3], ex[4], dmgMult()); }
                    int r = ex[3];
                    if (r > 0 && r < 200) ring(*(int *)(self + 0x84) >> 16, *(int *)(self + 0x88) >> 16, r, g_objColour, 0);
                }
                return 0;
            }
        }
        return orig(self, edx, sender, type, size, data);
    }
};
template <int N> HandleMessage_t ObjHook<N>::orig = nullptr;
static void installDrawLocal() {
    // DrawSpriteGlobal and DrawSpriteLocal share their first bytes; Local follows Global at +0x80 (wkHatFun)
    static const BYTE pat[] = "\x8B\x91\x00\x00\x00\x00\x81\xFA\x00\x00\x00\x00\x56\x57\x8B\x7C\x24\x10\x8B\xF0\x7D\x5B\x8B\x01\x83\xC0\xE8\x78\x54\x89\x01\x8D\x44\x08\x04\x89\x84\x91\x00\x00\x00\x00\x8B\x91\x00\x00\x00\x00";
    BYTE *g = find("DrawSpriteGlobal", pat, "??????xx????xxxxxxxxxxxxxxxxxxxxxxxxxx????xx????");
    if (!g) return;
    BYTE *fn = g + 0x80;
    if (MH_CreateHook(fn, (void *)&stubDrawLocal, &g_origDrawLocal) == MH_OK && MH_EnableHook(fn) == MH_OK)
        logf("worms: DrawSpriteLocal 0x%08lX hooked\n", (DWORD)fn);
}
// ---------------------------------------------------------------- gas clouds ([Objects] Gas=1)
// CTaskGass (vtable 0x669E50, 3.8.1 CD; Message 0x554A70). Found 2026-12-12 (Ghidra): every 11 frames the cloud
// calls 0x554980(self, r) with r = min + (max - min) * progress + 12 (min +0x50, max +0x54, progress +0x44 in
// 16.16, 0..1 = lifetime), and that poisons (message 0x51) every object with |dx| + |dy| <= r – a *diamond*
// (Manhattan distance), not a circle. Position X/Y +0x34/+0x38 (16.16). So we draw exactly that diamond.
static int g_gasMode = 1;
static DWORD g_gasSlot = 0; static bool g_gasPicked = false;
static HandleMessage_t origGasMessage = nullptr;
static int __fastcall hookGasMessage(BYTE *self, DWORD edx, void *sender, int type, int size, void *data) {
    if (type == 3 && g_gasMode && g_queue && g_drawPolyline && readable(self, 0x58) >= 0x58) {
        int prog = *(int *)(self + 0x44);
        if (prog >= 0 && prog < 0x10000) {
            if (!g_gasPicked && g_display) { g_gasPicked = true; g_gasSlot = nearestSlot(0x40FF40); logf("gas: colour slot %lu\n", g_gasSlot); }
            int lo = *(int *)(self + 0x50), hi = *(int *)(self + 0x54);
            int r = (int)(((long long)(hi - lo) * prog) >> 16) + 12 + lo;
            int x = *(int *)(self + 0x34), y = *(int *)(self + 0x38);
            static int glog = 0;
            if (glog < 10) { glog++; logf("gas %p at %d,%d progress %.2f min %d max %d -> r %d\n", self, x >> 16, y >> 16, prog / 65536.0, lo, hi, r); }
            if (r > 0 && r < 400) {
                int R = r << 16;
                int32_t pts[5 * 3] = {x, y - R, 0, x + R, y, 0, x, y + R, 0, x - R, y, 0, x, y - R, 0};
                drawPolyline(g_queue, 5, pts, g_gasSlot);
            }
        }
    }
    return origGasMessage(self, edx, sender, type, size, data);
}
// ---------------------------------------------------------------- fire ([Objects] Fire=1)
// One class for every flame (vtable 0x669DD8, 3.8.1 CD; Message 0x5501A0; PX OC_Fire = 24). Found 2026-12-12:
//   +0x34 life (starts 0xFFFF, out at 0), +0x3C burn rate per frame (short flames: random ~0x10E..0x185 = 3-5 s),
//   +0x40/+0x44 position (16.16), +0x48/+0x4C speed, +0x9C spread budget (generations left),
//   +0x78..+0xA7 a copy of the fire description (PX CFireDesc): +0xA0 = "long fire": life does NOT burn per frame
//   but drops by a scheme value at each turn end (message 0x18) – the fire that survives several turns,
//   +0xA4 owner team. So: one fire type, different values.
// Burn area (0x54FAD0, damage, only while +0x6C != 0): a SQUARE, |dx| < r and |dy| < r with
//   r = life * 15 + 5.0 (16.16) → 5 px (dying) .. 20 px (fresh); after a hit +0x60 = 100..227 frames pause.
// Drawn: that square, orange = short-lived flame, red = long fire.
static int g_fireMode = 1;
// Colour = strength (heatmap by life): yellow > orange > red > dark red. Long fire (Molotov: +0xA0 set from the
// start; life drops a little per frame, then only by a scheme value at each turn end, ~20 % in aik's test) gets a
// second, inner square – shape tells the kind, colour tells the strength.
static DWORD g_heat[4]; static bool g_firePicked = false;
static HandleMessage_t origFireMessage = nullptr;
static int __fastcall hookFireMessage(BYTE *self, DWORD edx, void *sender, int type, int size, void *data) {
    if (readable(self, 0xB8) >= 0xB8 && (type == 0x18 || type == 2)) {   // research: does a flame outlive a turn end?
        static int tl = 0; static std::map<BYTE *, int> frames;
        int f = ++frames[self];
        if (tl < 600 && (type == 0x18 || f % 250 == 0)) { tl++;
            logf("fire %p %s frame %d life %04X rate %X long %d moving %d,%d +60 %d +68 %d\n", self, type == 0x18 ? "TURN-END" : "alive",
                 f, *(int *)(self + 0x34), *(int *)(self + 0x3C), *(int *)(self + 0xA0), *(int *)(self + 0x48), *(int *)(self + 0x4C),
                 *(int *)(self + 0x60), *(int *)(self + 0x68)); }
    }
    if (type == 3 && g_fireMode && g_queue && g_drawPolyline && readable(self, 0xB8) >= 0xB8) {
        static DWORD pgen = 0xFFFFFFFF;
        extern DWORD g_matchGenPublic;
        if ((!g_firePicked || pgen != g_matchGenPublic) && g_display) {
            g_firePicked = true; pgen = g_matchGenPublic;
            static const DWORD rgb[4] = {0x000080, 0x0000E0, 0x0080FF, 0x40F0FF};   // R|G<<8|B<<16: dark red, red, orange, yellow
            for (int i = 0; i < 4; i++) g_heat[i] = nearestSlot(rgb[i]);
            logf("fire: heat slots %lu %lu %lu %lu (weak → strong)\n", g_heat[0], g_heat[1], g_heat[2], g_heat[3]);
        }
        int life = *(int *)(self + 0x34);
        if (life > 0 && *(int *)(self + 0x6C)) {
            bool longFire = *(int *)(self + 0xA0) != 0;
            int r = (int)(((long long)life * 15) >> 16) + 5;
            int x = *(int *)(self + 0x40), y = *(int *)(self + 0x44), R = r << 16;
            static std::set<BYTE *> seenFire;   // research: each flame once (first frame it is drawn)
            if (seenFire.size() < 400 && seenFire.insert(self).second) { logf("fire %p at %d,%d life %04X rate %X long %d spread %d owner %d -> r %d\n", self, x >> 16, y >> 16,
                life, *(int *)(self + 0x3C), longFire, *(int *)(self + 0x9C), *(int *)(self + 0xA4), r); }
            DWORD c = g_heat[life >= 0xC000 ? 3 : life >= 0x8000 ? 2 : life >= 0x4000 ? 1 : 0];
            int32_t pts[5 * 3] = {x - R, y - R, 0, x + R, y - R, 0, x + R, y + R, 0, x - R, y + R, 0, x - R, y - R, 0};
            drawPolyline(g_queue, 5, pts, c);
            if (longFire && r > 3) {
                int Q = (r - 2) << 16;
                int32_t in[5 * 3] = {x - Q, y - Q, 0, x + Q, y - Q, 0, x + Q, y + Q, 0, x - Q, y + Q, 0, x - Q, y - Q, 0};
                drawPolyline(g_queue, 5, in, c);
            }
        }
    }
    return origFireMessage(self, edx, sender, type, size, data);
}
static void installFire() {
    DWORD *vt = (DWORD *)(g_base + (0x669DD8 - 0x400000));
    if (readable((BYTE *)vt, 12) < 12) return;
    if (MH_CreateHook((void *)vt[2], (void *)&hookFireMessage, (void **)&origFireMessage) == MH_OK && MH_EnableHook((void *)vt[2]) == MH_OK)
        logf("objects: fire HandleMessage 0x%08lX hooked\n", vt[2]);
}
static void installGas() {
    DWORD *vt = (DWORD *)(g_base + (0x669E50 - 0x400000));
    if (readable((BYTE *)vt, 12) < 12) return;
    if (MH_CreateHook((void *)vt[2], (void *)&hookGasMessage, (void **)&origGasMessage) == MH_OK && MH_EnableHook((void *)vt[2]) == MH_OK)
        logf("objects: gas HandleMessage 0x%08lX hooked\n", vt[2]);
}
static void installObjects() {
    static const struct { DWORD vt; const char *name; void *fn; void **orig; } cls[] = {
        {0x6643E8, "mine", (void *)&ObjHook<0>::fn, (void **)&ObjHook<0>::orig},
        {0x664438, "missile", (void *)&ObjHook<1>::fn, (void **)&ObjHook<1>::orig},
        {0x664198, "arrow", (void *)&ObjHook<2>::fn, (void **)&ObjHook<2>::orig},
        {0x664338, "oil drum", (void *)&ObjHook<3>::fn, (void **)&ObjHook<3>::orig},
        {0x664298, "crate", (void *)&ObjHook<4>::fn, (void **)&ObjHook<4>::orig},
    };
    DWORD done[8]; int nd = 0;
    for (auto &c : cls) {
        DWORD *vt = (DWORD *)(g_base + (c.vt - 0x400000));
        if (readable((BYTE *)vt, 12) < 12) continue;
        DWORD fn = vt[2];
        bool dup = false; for (int i = 0; i < nd; i++) if (done[i] == fn) dup = true;
        if (dup) { logf("objects: %s shares HandleMessage 0x%08lX – skipped\n", c.name, fn); continue; }
        done[nd++] = fn;
        if (MH_CreateHook((void *)fn, c.fn, c.orig) == MH_OK && MH_EnableHook((void *)fn) == MH_OK)
            logf("objects: %s HandleMessage 0x%08lX hooked\n", c.name, fn);
    }
}

static void fillFix() {
    // "push 0x7FFFFFFF; sub edx, 4; push ecx; shl edx, 16" → sub edx, 0
    static const BYTE pat[] = {0x68, 0xFF, 0xFF, 0xFF, 0x7F, 0x83, 0xEA, 0x04, 0x51, 0xC1, 0xE2, 0x10};
    BYTE *p = find("water fill", pat, "xxxxxxxxxxxx");
    if (!p) return;
    DWORD old;
    if (VirtualProtect(p + 7, 1, PAGE_EXECUTE_READWRITE, &old)) {
        p[7] = 0;
        VirtualProtect(p + 7, 1, old, &old);
        FlushInstructionCache(GetCurrentProcess(), p + 7, 1);
        logf("water fill starts at the water level\n");
    }
}


// ---------------------------------------------------------------- research: object log ([Research] Objects=1)
// Every RENDER_SCENE of a worm: climb CTask::Parent (+0x4) to the root, walk all children (CList at +0x8:
// Count +0x10, array +0x14) and log every new combination of class (+0x20), MaskIndex (+0x38) and vtable.
static HandleMessage_t origWormMessage = nullptr;
static std::map<unsigned long long, int> g_seen;
static int g_walkTick = 0;
// Mask objects cut from masks.img (3.8.1, found 2026-12-03):
//  DDGame+0x46C..0x488 (built in ConstructDDGame by 0x57DB20) and Landscape+0x8C..0xC4 (0x57BD20 via 0x57AAC0).
//  DDGame = Landscape+0x4, Landscape = DDGame+0x20 (vtable 0x66B208).
struct MaskRef { const char *name; DWORD ptr; };
static MaskRef g_masks[32]; static int g_nMasks = 0;
static bool isLandscape(BYTE *l) {
    return l && readable(l, 0xC8) >= 0xC8 && *(DWORD *)l == (DWORD)g_base + (0x66B208 - 0x400000);
}
static void findMasks(BYTE *task) {
    // try every pointer in the task's first 0x200 bytes (and one level deeper) as DDGame candidate
    for (int pass = 0; pass < 2 && !g_ddgame; pass++)
        for (int o = 0; o < 0x200 && !g_ddgame; o += 4) {
            BYTE *p = *(BYTE **)(task + o);
            if (pass == 1 && p && readable(p, 0x200) >= 0x200) {
                for (int o2 = 0; o2 < 0x200 && !g_ddgame; o2 += 4) {
                    BYTE *q = *(BYTE **)(p + o2);
                    if (q && readable(q, 0x490) >= 0x490 && isLandscape(*(BYTE **)(q + 0x20))) g_ddgame = q;
                }
            } else if (p && readable(p, 0x490) >= 0x490 && isLandscape(*(BYTE **)(p + 0x20))) g_ddgame = p;
        }
    if (!g_ddgame) return;
    static const char *dn[] = {"dd46C(7x5@45,7)", "dd470(worm9x16)", "dd474(circle19@46,36)", "dd478(24x29@0,32)",
                               "dd47C(1px@0,0)", "dd480(1px@45,7)", "dd484(bar101x18)", "dd488(shield20x27)"};
    g_nMasks = 0;   // findMasks runs again in every match (newMatch) – never append past the array
    for (int i = 0; i < 8 && g_nMasks < 32; i++) g_masks[g_nMasks++] = {dn[i], *(DWORD *)(g_ddgame + 0x46C + 4 * i)};
    BYTE *land = *(BYTE **)(g_ddgame + 0x20);
    static const struct { int off; const char *n; } ln[] = {
        {0x8C, "L8C(circle)"}, {0x90, "L90(vase@104,8)"}, {0x94, "L94(bubble?@200,3)"}, {0x98, "L98(square@136,8)"},
        {0x9C, "L9C(diamond@165,6)"}, {0xA0, "LA0(@320,0)"}, {0xA4, "LA4(@256,0)"}, {0xA8, "LA8(@288,0)"},
        {0xB0, "LB0(@320,32)"}, {0xB4, "LB4(@288,32)"}, {0xB8, "LB8(dot6)"}, {0xBC, "LBC(dot5)"}, {0xC0, "LC0(dot4)"},
        {0xC4, "LC4(dot3)"}};
    for (auto &e : ln) if (g_nMasks < 32) g_masks[g_nMasks++] = {e.n, *(DWORD *)(land + e.off)};
    if (!g_research) return;
    logf("research: DDGame %p, landscape %p, %d mask pointers\n", g_ddgame, land, g_nMasks);
    for (int i = 0; i < g_nMasks; i++) logf("  mask %-22s %08lX\n", g_masks[i].name, g_masks[i].ptr);
}
static void scanForMasks(BYTE *t, int cls, DWORD vt) {
    size_t n = readable(t, 0x800);
    for (size_t o = 0; o + 4 <= n; o += 4) {
        DWORD v = *(DWORD *)(t + o);
        for (int i = 0; i < g_nMasks; i++) {
            if (!g_masks[i].ptr || v != g_masks[i].ptr) continue;
            unsigned long long key = 0x8000000000000000ull | ((unsigned long long)(vt - (DWORD)g_base) << 24) |
                                     ((unsigned)o << 8) | (unsigned)i;
            if (g_seen.count(key)) continue;
            g_seen[key] = 1;
            logf("maskref: class %2d (vt %06lX) +0x%03X -> %s\n", cls, vt - (DWORD)g_base + 0x400000, (unsigned)o,
                 g_masks[i].name);
        }
    }
}
static void walk(BYTE *t, int depth) {
    if (!t || depth > 12 || readable(t, 0x100) < 0x100) return;
    DWORD vt = *(DWORD *)t; int cls = *(int *)(t + 0x20);
    if (g_nMasks) scanForMasks(t, cls, vt);
    if (cls == 24 && g_research) {   // research 2026-12-12: fire objects (PX OC_Fire = 24, CFire) – vtable + field dump
        static std::map<BYTE *, int> seen;
        int &n = seen[t];
        if (n < 3 && seen.size() < 60) {   // first sight, then twice more (every ~5th walk) to see what counts down
            n++;
            char hex[1100]; int k = 0;
            for (int o = 0x30; o < 0xC0 && k < 1000; o += 4) k += sprintf(hex + k, "%s%X:%lX", o == 0x30 ? "" : " ", o, *(DWORD *)(t + o));
            logf("fire %p vt 0x%08lX (3.8.1 0x%08lX) parent cls %d | %s\n", t, vt, vt - (DWORD)GetModuleHandleA(nullptr) + 0x400000,
                 *(BYTE **)(t + 4) ? *(int *)(*(BYTE **)(t + 4) + 0x20) : -1, hex);
        }
    }
    int n = *(int *)(t + 0x10); BYTE **arr = *(BYTE ***)(t + 0x14);
    if (n <= 0 || n > 4096 || !arr || readable((BYTE *)arr, 4 * n) < (size_t)(4 * n)) return;
    for (int i = 0; i < n; i++) walk(arr[i], depth + 1);
}
// Worms as hitboxes: the worm's own render runs with every sprite skipped (labels etc. stay if they are not
// sprites); the first skipped sprite tells the facing (0x40000 = faces right). Then the 9×16 mask, filled.
static DWORD g_wormSlot[8], g_whiteSlot = 0, g_aimSlot = 0; static bool g_wormSlots = false;
static int g_teamColour[16];   // per team: index into g_wormSlot, -1 = not seen yet (reset by newMatch)
// Placement preview (start placement, teleport): W:A draws a worm sprite at the mouse and the arrow cursor.
// Minimal: the worm's 9×16 mask as a white outline (exactly where it will land) and a small white stroke arrow.
static BYTE *g_lastWormMask = nullptr;   // a worm's collision mask (+0xDC), remembered from drawWorm
extern int g_cursorColour;
static void placementMarker(int kind, int x, int y) {
    if (!g_queue || !g_drawPolyline || !g_display) return;
    static DWORD white = 0; static bool picked = false; static DWORD gen = 0;
    extern DWORD g_matchGenPublic;
    if (!picked || gen != g_matchGenPublic) { picked = true; gen = g_matchGenPublic; white = nearestSlot(0xFFFFFF); }
    DWORD whiteSlot = white;
    const int u = 1 << 16;
    if (kind == SK_CURSOR) {
        int32_t pts[8 * 3]; int n = 0;
        for (auto &p : {std::pair<int,int>{0, 0}, {0, 11}, {3, 8}, {5, 12}, {7, 11}, {5, 7}, {8, 7}, {0, 0}}) {
            pts[3 * n] = x + p.first * u; pts[3 * n + 1] = y + p.second * u; pts[3 * n + 2] = 0; n++; }
        drawPolyline(g_queue, n, pts, whiteSlot);
        return;
    }
    DWORD wormSlotNow = whiteSlot;
    // the placing team's colour from the cursor sprite's name (last frame's cursor; drawn after the preview)
    static DWORD teamSlot[6]; static DWORD tgen = 0xFFFFFFFF;
    if (tgen != g_matchGenPublic) {
        tgen = g_matchGenPublic;
        static const DWORD team[6] = {0x2020FF, 0xFF4020, 0x20C020, 0x20E0FF, 0xFF40FF, 0xFFFF20};   // as drawWorm
        for (int i = 0; i < 6; i++) teamSlot[i] = nearestSlot(team[i]);
    }
    if (g_cursorColour >= 0 && g_cursorColour < 6) wormSlotNow = teamSlot[g_cursorColour];
    Shape *sh = g_lastWormMask ? shapeOf(g_lastWormMask, false) : nullptr;
    if (sh && origDrawRect) {
        int px = x >> 16, py = y >> 16;
        for (int i = 0; i < sh->n; i++) {
            const Run &r = sh->runs[i];
            int rx = px - sh->ax + r.x1, ry = py - sh->ay + r.y;
            origDrawRect(g_queue, 0, g_objLayer, rx << 16, ry << 16, (px - sh->ax + r.x2 + 1) << 16, (ry + 1) << 16, wormSlotNow);
        }
        return;
    }
    // no worm seen yet (start placement): the mask's box, 9×16 with the anchor at 4,9
    int32_t pts[5 * 3] = {x - 4 * u, y - 9 * u, 0, x + 5 * u, y - 9 * u, 0, x + 5 * u, y + 7 * u, 0, x - 4 * u, y + 7 * u, 0, x - 4 * u, y - 9 * u, 0};
    drawPolyline(g_queue, 5, pts, wormSlotNow);
}

// ---------------------------------------------------------------- render demo / render budget ([Research] RenderDemo=1)
// Side quest "render budget" (aik 2026-12-12): how much can a WormKit draw per frame before things vanish?
// Render queue (3.8.1, DrawPolyline 0x541DD0): int[0] = free bytes (counts down), int[0x4001] = number of commands,
// hard cap 0x800 commands; a polyline costs 0x1C + 12·points bytes (layer fixed 0xE0000). Full queue → silently dropped.
// The demo draws a growing rainbow rosette around the first worm each render pass and logs what the queue accepted.
static int g_renderDemo = 0, g_demoRamp = 40;
static int g_qPeakCount = 0, g_qPeakUsed = 0, g_qStartFree = 0;
static int qCount() { return g_queue ? ((int *)g_queue)[0x4001] : 0; }
static int qFree() { return g_queue ? ((int *)g_queue)[0] : 0; }
void queuePeek() {   // called from hooks spread over the frame: remember the fullest state seen this pass
    if (!g_queue || !g_renderDemo) return;
    int c = qCount(), f = qFree();
    if (f > g_qStartFree) g_qStartFree = f;   // biggest free value = empty queue size
    if (c > g_qPeakCount) g_qPeakCount = c;
    if (g_qStartFree - f > g_qPeakUsed) g_qPeakUsed = g_qStartFree - f;
}
static void renderDemo(BYTE *w, int frame) {
    if (!g_queue || !g_drawPolyline) return;
    static DWORD rainbow[24]; static DWORD gen = 0xFFFFFFFF; extern DWORD g_matchGenPublic;
    static int start = 0;
    if (gen != g_matchGenPublic && g_display) {
        gen = g_matchGenPublic; start = frame;
        for (int i = 0; i < 24; i++) {   // HSV hue wheel → nearest palette slots
            double h = i / 4.0; int k = (int)h; double f = h - k; int up = (int)(255 * f), dn = 255 - up;
            int r[6] = {255, dn, 0, 0, up, 255}, g[6] = {up, 255, 255, dn, 0, 0}, b[6] = {0, 0, up, 255, 255, dn};
            rainbow[i] = nearestSlot(r[k % 6] | g[k % 6] << 8 | b[k % 6] << 16);
        }
        logf("demo: start at frame %d, queue free %d count %d\n", frame, qFree(), qCount());
    }
    int t = frame - start; if (t < 0) t = 0;
    int cycle = t % 6000, phase = cycle < 3000 ? 0 : 1;          // 60 s short lines, 60 s long curves, repeat
    int tt = phase ? cycle - 3000 : cycle;
    int want = phase == 0 ? g_demoRamp * tt / 50 : g_demoRamp * tt / 50 / 8;
    int cx = *(int *)(w + 0x84) >> 16, cy = *(int *)(w + 0x88) >> 16;
    int c0 = qCount(), f0 = qFree(), done = 0;
    static int32_t pts[64 * 3];
    double spin = frame * 0.015;
    for (int i = 0; i < want; i++) {
        double a = i * 2.39996323 + spin;                          // golden angle → even rosette
        DWORD col = rainbow[(i + frame / 4) % 24];
        if (phase == 0) {
            double r1 = 20 + (i % 37) * 3, r2 = r1 + 30 + 20 * sin(spin * 3 + i);
            int32_t p[6] = {(int)((cx + cos(a) * r1) * 65536), (int)((cy + sin(a) * r1) * 65536), 0,
                            (int)((cx + cos(a) * r2) * 65536), (int)((cy + sin(a) * r2) * 65536), 0};
            drawPolyline(g_queue, 2, p, col);
        } else {                                                    // Lissajous loops, 64 points each
            double R = 40 + (i % 23) * 8;
            for (int k = 0; k < 64; k++) {
                double s = k * 6.2831853 / 63;
                pts[3 * k] = (int)((cx + R * sin(3 * s + a)) * 65536);
                pts[3 * k + 1] = (int)((cy + R * 0.6 * sin(2 * s + spin)) * 65536);
                pts[3 * k + 2] = 0;
            }
            drawPolyline(g_queue, 64, pts, col);
        }
        done++;
    }
    int c1 = qCount(), f1 = qFree();
    static int lastLog = -1000;
    if (frame - lastLog >= 25 || frame < lastLog) {
        lastLog = frame;
        logf("demo f %d phase %d want %d accepted %d dropped %d | queue before %d cmds %d free, after %d cmds %d free | last pass peak %d cmds %d bytes used (empty %d)\n",
             frame, phase, done, c1 - c0, done - (c1 - c0), c0, f0, c1, f1, g_qPeakCount, g_qPeakUsed, g_qStartFree);
    }
    g_qPeakCount = 0; g_qPeakUsed = 0;
}
// ---------------------------------------------------------------- extras pass (render budget, aik 2026-12-13)
// Optional lines (trails, water hatching) used to be drawn in the middle of a picture: at the first worm (trails) and
// at the water (hatching). With long trails of several turns the render queue filled up before W:A had queued
// the rest – and W:A's own worms/labels vanished (aik: fine for one busy turn, dropouts after ~3).
// Now they are drawn at the END of the picture: after the root task's render message has gone through the whole task
// tree (hook on the root's Message, type 3, after the original). Whatever does not fit then only costs extras, never
// the game's own drawing. Order = priority: trails of this turn → explosion fill → water hatching → older trails,
// newest first.
// [Display] RenderReserve keeps some bytes free for whatever is queued after the world (unknown, HUD?).
// Fallback without the root hook: the old place (first worm), with a big reserve.
static BYTE *g_root = nullptr;                 // top of the task tree (per match, found from a worm's parent chain)
static bool g_rootHooked = false;
static int g_noteHello = 1;
static int g_renderReserve = 4096, g_fallbackReserve = 30000;
static HandleMessage_t origRootMessage = nullptr;
// Crater hook (2026-12-13, aik: "Double Damage ring bigger than the hole?"): every hole the landscape cuts – its
// radius drives the explosion fill (exact, incl. Double Damage); [Research] Objects=1 logs them.
// Landscape (DDGame+0x20) vtable 0x66B208 (3.8.1), +8 = 0x57C820 __thiscall(landscape, size, x, y): size <= 100 →
// one of 16 precomputed hole stamps (Landscape+0x8 + (size·15/100)·4, width +0x14, height +0x18); size > 100 (game
// version > 5) → a circle of radius size (capped at 200) + a rim 5 px wider.
typedef void(__fastcall *Crater_t)(BYTE *, DWORD, int, int, int);
static Crater_t origCrater = nullptr;
static void __fastcall hookCrater(BYTE *land, DWORD edx, int size, int x, int y) {
    // hole radius = size (> 100: a circle, capped at 200; ≤ 100: a stamp of 2·size + 11 px incl. a 5-px rim)
    g_craters.push_back({x, y, size > 200 ? 200 : size < 0 ? 0 : size, size, GetTickCount()});
    while (g_craters.size() > 32) g_craters.pop_front();
    static int n = 0;
    if (g_research && n < 400) {
        n++;
        int stampW = -1, stampH = -1, k = std::clamp(size, 0, 100) * 15 / 100;
        BYTE *st = readable(land + 8 + 4 * k, 4) >= 4 ? *(BYTE **)(land + 8 + 4 * k) : nullptr;
        if (st && readable(st + 0x14, 8) >= 8) { stampW = *(int *)(st + 0x14); stampH = *(int *)(st + 0x18); }
        logf("crater: frame %d size %d at %d,%d (Double Damage x%d) -> %s %dx%d\n", g_lastFrame, size, x, y, dmgMult(),
             size > 100 ? "circle r=size, stamp n/a" : "stamp", stampW, stampH);
    }
    origCrater(land, edx, size, x, y);
}
static void hookCraterOnce() {
    static bool done = false;
    if (done || !g_ddgame) return;
    BYTE *land = *(BYTE **)(g_ddgame + 0x20);
    if (!land || readable(land, 4) < 4) return;
    done = true;
    void *fn = (*(void ***)land)[2];
    if (MH_CreateHook(fn, (void *)&hookCrater, (void **)&origCrater) == MH_OK && MH_EnableHook(fn) == MH_OK) {
        logf("research: crater hook at 0x%08lX\n", (DWORD)fn - (DWORD)GetModuleHandleA(nullptr) + 0x400000);
        for (int k = 0; k < 16; k++) { BYTE *st = *(BYTE **)(land + 8 + 4 * k);
            if (st && readable(st + 0x14, 8) >= 8) logf("crater stamp %d (size %d..%d): %dx%d\n", k, (k * 100 + 14) / 15, ((k + 1) * 100 + 14) / 15 - 1, *(int *)(st + 0x14), *(int *)(st + 0x18)); }
    }
}
static void extrasPass() {
    hookCraterOnce();
    if (!g_queue || !g_drawPolyline) return;
    {   static DWORD helloGen = 0xFFFFFFFF; extern DWORD g_matchGenPublic;   // once per match: the hotkeys
        if (g_noteHello && helloGen != g_matchGenPublic) { helloGen = g_matchGenPublic;
            notify("wkMinimal: %s trails, %s keep, %s rings, %s notes", g_keyWhatName[0] ? g_keyWhatName : "-", g_keyKeepName[0] ? g_keyKeepName : "-",
                   g_keyRingsName[0] ? g_keyRingsName : "-", g_keyNotesName[0] ? g_keyNotesName : "-"); } }
    {   static int lastM = 1; int m = dmgMult();
        if (m != lastM) { if (m > 1) notify("double damage: blast rings x%d", m); lastM = m; } }
    Budget b;
    b.free = qFreeOf(g_queue) - (g_rootHooked ? g_renderReserve : g_fallbackReserve);
    b.cmds = 0x800 - 16 - qCountOf(g_queue);
    int freeBefore = qFreeOf(g_queue);
    int vx0 = 0, vy0 = 0, vx1 = 0, vy1 = 0;
    bool view = viewport(vx0, vy0, vx1, vy1);
    bool okNow = trailDraw(b, view, vx0, vy0, vx1, vy1, 0, 0);
    bool okBlast = true;
    for (const BlastFill &f : g_blastFill)   // the acute explosion: concentric 1-px rings, 3 px apart (aik 2026-12-12)
        for (int step = std::max(3, f.size / 16), r = f.size - step; r > 0; r -= step) {   // big blasts: wider apart
            int n = std::clamp((int)(r * 6.2832 / 6), 12, 32) + 1;
            if (!b.take(n)) { okBlast = false; continue; }
            ringRaw(f.cx, f.cy, r, g_objColour, 0);
        }
    g_blastFill.clear();
    bool okHatch = true;
    if (g_hatch && g_hatchWater && g_pass - g_hatchPass < 10) {
        int x1 = g_hatchX1, x2 = g_hatchX2, depth = g_hatchDepth << 16;
        if (view) {   // only the visible part: from the left screen edge to the right one, down to the bottom
            x1 = vx0 << 16; x2 = vx1 << 16;
            depth = (vy1 << 16) - g_hatchWater;
        }
        if (depth > 0) { int before = b.skipped; drawHatch(g_queue, x1, x2, g_hatchWater, depth, g_hatchCol, b); okHatch = b.skipped == before; }
    }
    bool okOld = trailDraw(b, view, vx0, vy0, vx1, vy1, 1, 1 << 20);
    // what got dropped: once per match and kind on screen, always in the log (every 10 s while it happens)
    {   static DWORD gen = 0xFFFFFFFF; static bool said[4];
        extern DWORD g_matchGenPublic;
        if (gen != g_matchGenPublic) { gen = g_matchGenPublic; said[0] = said[1] = said[2] = said[3] = false; }
        const char *what[4] = {"older trails", "water hatching", "explosion fill", "trails of this turn"};
        bool lost[4] = {!okOld, !okHatch, !okBlast, !okNow};
        for (int i = 0; i < 4; i++) if (lost[i] && !said[i]) { said[i] = true; notify("render budget full: %s left out", what[i]); }
        static DWORD lastLog = 0; DWORD now = GetTickCount();
        if (b.skipped && now - lastLog > 10000) { lastLog = now;
            logf("budget: queue free %d before extras, %d after, %d bytes left out (old %d hatch %d blast %d now %d), view %d %d..%d,%d..%d\n",
                 freeBefore, qFreeOf(g_queue), b.skipped, !okOld, !okHatch, !okBlast, !okNow, view, vx0, vx1, vy0, vy1); }
        static int minFree = 1 << 30, minAfter = 1 << 30; static DWORD lastMin = 0;   // fullest picture of the last 250
        minFree = std::min(minFree, freeBefore); minAfter = std::min(minAfter, qFreeOf(g_queue));
        if (g_pass - lastMin >= 250) { lastMin = g_pass; logf("budget: fullest of the last 250 pictures: %d bytes free before extras, %d after\n", minFree, minAfter);
                                     minFree = minAfter = 1 << 30; }
        static int statN = 0;   // a few samples for the reserve question: how full is the queue at this point?
        if (statN < 12 && (g_pass % 500) == 1) { statN++; logf("budget sample: pass %lu, queue free %d before extras, %d after (%d cmds), %u trail points\n",
                                                               g_pass, freeBefore, qFreeOf(g_queue), qCountOf(g_queue), (unsigned)g_trailPoints); }
    }
}
static int __fastcall hookRootMessage(BYTE *self, DWORD edx, void *sender, int type, int size, void *data) {
    int r = origRootMessage(self, edx, sender, type, size, data);
    if (type == 3 && self == g_root) extrasPass();
    return r;
}
static void hookRoot(BYTE *root) {
    if (g_rootHooked || !root || readable(root, 0x30) < 0x30) return;
    static bool tried = false; if (tried) return; tried = true;
    DWORD *vt = *(DWORD **)root;
    if (!vt || readable(vt, 12) < 12) return;
    void *fn = (void *)vt[2];
    DWORD rva = (DWORD)fn - (DWORD)GetModuleHandleA(nullptr) + 0x400000;
    if (MH_CreateHook(fn, (void *)&hookRootMessage, (void **)&origRootMessage) == MH_OK && MH_EnableHook(fn) == MH_OK) {
        g_rootHooked = true;
        logf("extras: root task %p (class %d, vtable 0x%08lX) Message 0x%08lX hooked – extras at the end of each picture\n", root,
             *(int *)(root + 0x20), (DWORD)vt - (DWORD)GetModuleHandleA(nullptr) + 0x400000, rva);
    } else logf("extras: root Message 0x%08lX not hookable – extras stay at the first worm (fallback)\n", rva);
}
static void drawWorm(BYTE *w) {
    if (readable(w + 0xDC, 4) >= 4 && *(BYTE **)(w + 0xDC)) g_lastWormMask = *(BYTE **)(w + 0xDC);
    if (!g_wormSlots && g_display) {
        g_wormSlots = true;
        static const DWORD team[6] = {0x2020FF, 0xFF4020, 0x20C020, 0x20E0FF, 0xFF40FF, 0xFFFF20};   // R|G<<8|B<<16: red blue green yellow magenta cyan
        for (int i = 0; i < 6; i++) g_wormSlot[i] = nearestSlot(team[i]);
        g_whiteSlot = nearestSlot(0xFFFFFF);
        g_aimSlot = nearestSlot(0x0000FF);
        logf("worms: white slot %lu, team slots %lu %lu %lu %lu %lu %lu\n", g_whiteSlot, g_wormSlot[0], g_wormSlot[1], g_wormSlot[2], g_wormSlot[3], g_wormSlot[4], g_wormSlot[5]);
    }
    int team = *(int *)(w + 0xFC), ally = -1;
    BYTE *tt = *(BYTE **)(w + 4);   // parent = CTaskTeam (class 10): +0x40 alliance = the colour W:A uses
    if (tt && readable(tt, 0x44) >= 0x44 && *(int *)(tt + 0x20) == 10) ally = *(int *)(tt + 0x40);
    // The active worm's crosshair / bobbing arrow carry the team colour in their name (crshair[rbgypc].spr,
    // arrowdn?.spr) → remember it per team; before a team's first turn: team order.
    int *teamColour = g_teamColour;
    for (DWORD i = 0; i < g_nHidden && i < 32 && team >= 0 && team < 16; i++) {
        DWORD id = g_hidden[i] & 0xFFFF;
        const char *nm = id < 1024 ? g_spriteName[id] : nullptr;
        if (!nm) continue;
        char ch = !_strnicmp(nm, "crshair", 7) ? nm[7] : !_strnicmp(nm, "arrowdn", 7) ? nm[7] : 0;
        const char *pos = ch ? strchr("rbgypc", tolower(ch)) : nullptr;
        if (pos && teamColour[team] != pos - "rbgypc") {
            teamColour[team] = pos - "rbgypc";
            logf("worms: team %d colour '%c' (from %s)\n", team, ch, nm);
        }
    }
    DWORD c = g_whiteSlot;
    if (g_wormTeamColour && team >= 0 && team < 16 && teamColour[team] >= 0) c = g_wormSlot[teamColour[team]];
    else if (g_wormTeamColour && team >= 1 && team <= 6) c = g_wormSlot[team - 1];

    // Invisible worms (Invisibility utility): the game skips their sprites, so nothing was hidden above – but the
    // worm still renders and still has its position and mask. wkMinimal shows it anyway, as an OUTLINE instead of
    // filled = "invisible". Deliberate (aik 2026-12-12): this is a research/TAS-style view, the announcement is
    // what keeps it fair. (Guess, untested: an own invisible worm the owner still sees draws sprites → filled.)
    // The game's own test (CTaskWorm::Message 0x510B40, render case, 3.8.1): it skips sprite + labels when the
    // worm's team has bit 8 in its team block, GS + team*0x51C + 0x4628 (GS = worm+0x2C), unless one of three
    // exceptions holds (worm+0x140, GS+0x7E6C+team*4, GS+team*0x51C+0x4618 – one is probably "own team").
    // We read the bit itself, so own invisible worms get the indicator too. Fallback: no sprite drawn at all.
    BYTE *gs = *(BYTE **)(w + 0x2C);
    bool invisible = false;
    if (gs && team >= 0 && team < 16 && readable(gs + team * 0x51C + 0x4628, 4) >= 4)
        invisible = (gs[team * 0x51C + 0x4628] & 8) != 0;
    if (g_nHidden == 0) invisible = true;
    bool sick = readable(w + 0x144, 4) >= 4 && *(int *)(w + 0x144) != 0;   // SickFlags (PX CWorm, verified 3.8.1)
    {   static int ilog = 0, slog = 0;
        if (invisible && ilog < 10) { ilog++; logf("worm %p team %d invisible (team bit %d, sprites %lu) → outline\n", w, team,
                                                   gs ? (gs[team * 0x51C + 0x4628] & 8) != 0 : -1, g_nHidden); }
        if (sick && slog < 10) { slog++; logf("worm %p team %d sick (+0x144 = %X) → stripes\n", w, team, *(int *)(w + 0x144)); }
    }
    // invisible = outline only; sick = outline + every 2nd row filled (stripes); sick + invisible = outline +
    // every 4th row (thinner stripes – aik 2026-12-12: both looked the same before)
    g_wormTrailColour[w] = c;   // trail points come from the simulation step (hookWormMessage, type 2)
    {   // trails once per render pass. Not "once per game frame": W:A renders some game frames twice
        // (or more) – the second picture then had no trails, which blinked (aik 2026-12-12). The first
        // worm drawn marks a new pass; if it is gone for 2 frames, the next worm takes over.
        static BYTE *anchor = nullptr; static int anchorFrame = 0;
        int f = frameOf(w);
        if (!anchor || w == anchor || f - anchorFrame > 2 || f < anchorFrame) { anchor = w; anchorFrame = f; pollTrailKeys(); if (!g_rootHooked) extrasPass(); if (g_renderDemo) renderDemo(w, f); }
        queuePeek();
    }
    drawHitbox(w, c, !invisible && !sick);
    if (sick) drawHitbox(w, c, true, invisible ? 4 : 2);
    // aim: only while the crosshair is drawn (crshair*.spr among the skipped sprites). Angle +0x24C: 0x8000 =
    // horizontal, 0x10000 = straight up, 0 = straight down; facing from the body sprite (0x40000 = right).
    // Charge (+0x248, 0..0x10000) lengthens the stripe – the minimal charge bar.
    bool aiming = false, right = false;
    for (DWORD i = 0; i < g_nHidden && i < 32; i++) {
        DWORD id = g_hidden[i] & 0xFFFF;
        const char *nm = id < 1024 ? g_spriteName[id] : nullptr;
        if (nm && !_strnicmp(nm, "crshair", 7)) aiming = true;
        if (i == 0) right = (g_hidden[i] & 0x40000) != 0;
    }
    DWORD st = *(DWORD *)(w + 0x44);
    if (st == 0x67 || st == 0x68) aiming = true;   // 0x67 aiming, 0x68 charging (seen 2026-12-03)
    {   static int dlog = 0;   // live diagnosis (aim stripe was invisible in aik's game)
        if ((st == 0x67 || st == 0x68 || aiming) && dlog < 15) {
            dlog++;
            char sp[400]; int k = 0;
            for (DWORD i = 0; i < g_nHidden && i < 32 && k < 340; i++) { DWORD id = g_hidden[i] & 0xFFFF; k += sprintf(sp + k, "%s ", id < 1024 && g_spriteName[id] ? g_spriteName[id] : "?"); }
            logf("aim check: state %lX aiming %d right %d queue %p slot %lu | %s\n", st, aiming, right, g_queue, g_aimSlot, sp);
        }
    }
    if (aiming && g_queue && origDrawRect) {
        double a = ((int)(*(DWORD *)(w + 0x24C) & 0x1FFFF) - 0x8000) / (double)0x8000 * 1.5707963267948966;
        double power = (*(DWORD *)(w + 0x248) & 0x1FFFF) / (double)0x10000;
        double dx = cos(a) * (right ? 1 : -1), dy = -sin(a);
        int px = *(int *)(w + 0x84) >> 16, py = *(int *)(w + 0x88) >> 16;
        int from = 7, to = 17 + (int)(power * 40);
        static int alog = 0;
        if (g_research && alog++ < 20) logf("aim: worm at %d,%d angle %.0f deg right %d power %.2f -> %d..%d px, slot %lu, queue %p\n", px, py, a * 57.29578, right, power, from, to, g_aimSlot, g_queue);
        for (int d = from; d <= to; d++) {
            int x = px + (int)lround(dx * d), y = py + (int)lround(dy * d);
            origDrawRect(g_queue, 0, g_objLayer, x << 16, y << 16, (x + 1) << 16, (y + 1) << 16, g_aimSlot);
        }
    }
    if (g_research) {   // calibration log: aim angle / power / facing / skipped sprites, on change
        static std::map<DWORD, unsigned long long> last;
        DWORD aim = *(DWORD *)(w + 0x264), pw = *(DWORD *)(w + 0x248), fa = *(DWORD *)(w + 0x24C);
        bool right = g_nHidden && (g_hidden[0] & 0x40000);
        unsigned long long key = ((unsigned long long)aim << 32) ^ pw ^ ((unsigned long long)fa << 16) ^ right ^ (g_nHidden ? g_hidden[0] & 0xFFFF : 0) << 1;
        if (last[(DWORD)w] != key) {
            last[(DWORD)w] = key;
            char sp[300]; int k = 0;
            for (DWORD i = 0; i < g_nHidden && i < 8; i++) { DWORD id = g_hidden[i] & 0xFFFF; k += sprintf(sp + k, "%s/%lX ", id < 1024 && g_spriteName[id] ? g_spriteName[id] : "?", g_hidden[i] >> 16); }
            static int n = 0;
            if (n++ < 400) logf("worm %p team %d state %lX aim +264=%08lX +24C=%08lX power +248=%08lX right %d | %s\n", w, team, *(DWORD *)(w + 0x44), aim, fa, pw, right, sp);
        }
    }
}

// ---------------------------------------------------------------- per-match reset
// Everything above that points into a match (DDGame, landscape bitmaps, render queue, collision masks) or depends
// on its palette (slot choices) belongs to ONE match. W:A frees all of it when the match ends; the lobby after a
// game can start the next one. Before 2026-12-12 wkMinimal kept the first match's pointers: in the 2nd match of a
// session sweepLand() wrote into the freed land bitmap of the 1st (crash or silent memory damage) and the land
// colours were wrong. Found while building wkBallisticHistory (same code base).
// Trigger: a worm of another DDGame (worm +0x2C) is drawn, or the frame counter of the game starts over
// (ProcessInput, see the in-game announcement) – DDGame may sit at the same address again; until then
// sweepLand() checks that its bitmap still belongs to the current DDGame.
static DWORD g_matchGen = 0;
DWORD g_matchGenPublic = 0;   // same, for code above this point
static BYTE *g_matchDD = nullptr;
static void newMatch(BYTE *dd, const char *why) {
    g_matchGen++; g_matchGenPublic = g_matchGen;
    g_lastWormMask = nullptr;
    g_matchDD = dd;
    g_ddgame = nullptr; g_nMasks = 0;              // findMasks searches again
    g_classified = false; g_landImg = nullptr; g_landSlot = -1;
    memset(g_slotKind, 0, sizeof g_slotKind);
    g_queue = nullptr;                             // the old match's render queue; DrawRect sets the new one
    g_root = nullptr; g_hatchWater = 0;            // extras pass: root task + water of the new match
    g_blastFill.clear();
    trailClear();
    for (auto &[key, sh] : g_shapes) delete sh;    // collision masks are the match's objects
    g_shapes.clear();
    g_objPicked = false; g_wormSlots = false;      // palette slots: new palettes
    for (int &c : g_teamColour) c = -1;
    logf("match %lu: per-match state reset (%s, DDGame %p)\n", g_matchGen, why, dd);
}

static int __fastcall hookWormMessage(BYTE *self, DWORD edx, void *sender, int type, int size, void *data) {
    if (type == 3) {
        BYTE *dd = *(BYTE **)(self + 0x2C);
        if (dd && dd != g_matchDD) newMatch(dd, "new DDGame");
        wk::announceRenderTick();
    }
    if (type == 3 && g_maxDetail >= 0) {   // detail level: the water code reads [task+0x2C]+0x764C (0x505AC5)
        BYTE *dd = *(BYTE **)(self + 0x2C);
        if (dd && readable(dd + 0x764C, 4) >= 4 && *(int *)(dd + 0x764C) > g_maxDetail) {
            static int logged = 0;
            if (logged++ < 5) logf("detail level %d -> %d\n", *(int *)(dd + 0x764C), g_maxDetail);
            *(int *)(dd + 0x764C) = g_maxDetail;
        }
    }
    static int sweepTick = 0;
    if (type == 3 && ++sweepTick % 2 == 0) sweepLand();
    {   static int dumpAt = -2; if (dumpAt == -2) dumpAt = GetPrivateProfileIntA("Research", "DumpLandAtFrame", -1, g_iniPath.c_str());
        if (type == 3 && dumpAt >= 0 && g_lastFrame >= dumpAt && g_ddgame) { dumpAt = -1;
            BYTE *land = *(BYTE **)(g_ddgame + 0x20);
            for (int k = 0; k < 2; k++) { BYTE *b = *(BYTE **)(land + (k ? 0x914 : 0x910));
                int pitch = *(int *)(b + 0x10), w = *(int *)(b + 0x14), h = *(int *)(b + 0x18);
                char fn[MAX_PATH]; snprintf(fn, sizeof fn, "%s\\landdump-%s-%dx%d-p%d.raw", g_dllDir.c_str(), k ? "mask" : "image", w, h, pitch);
                if (FILE *f = fopen(fn, "wb")) { fwrite(*(BYTE **)(b + 8), 1, (size_t)pitch * h, f); fclose(f); }
                logf("research: dumped %s at frame %d\n", fn, g_lastFrame); }
            BYTE *pal = *(BYTE **)(g_display + 0x311C + 4 * 3);
            char fn[MAX_PATH]; snprintf(fn, sizeof fn, "%s\\landdump-pal.txt", g_dllDir.c_str());
            if (FILE *f = fopen(fn, "w")) { for (int i = 0; i < 256; i++) fprintf(f, "%d %06lX kind %d\n", i, *(DWORD *)(pal + 4 + 4 * i) & 0xFFFFFF, g_slotKind[i]); fclose(f); } } }
    if (type == 3 && !g_root) {   // extras pass: the root of the task tree renders everything (per match)
        BYTE *root = self;
        for (int k = 0; k < 16; k++) {
            BYTE *p = *(BYTE **)(root + 4);
            if (!p || readable(p, 0x30) < 0x30) break;
            root = p;
        }
        g_root = root;
        hookRoot(root);
    }
    if (type == 3 && (!g_ddgame || (g_research && ++g_walkTick % 5 == 0))) {
        BYTE *root = self;
        for (int k = 0; k < 16; k++) {
            BYTE *p = *(BYTE **)(root + 4);
            if (!p || readable(p, 0x30) < 0x30) break;
            root = p;
        }
        if (!g_ddgame) findMasks(root);
        if (g_research) walk(root, 0);
    }
    if (type == 0x18) trailTurnEnd(frameOf(self));
    if (type == 2 && g_trailWorms) {
        auto it = g_wormTrailColour.find(self);
        if (it != g_wormTrailColour.end()) trailPoint(self, *(int *)(self + 0x84), *(int *)(self + 0x88), it->second);
    }
    if (type == 3 && g_wormMode) {
        g_nHidden = 0; g_hideAll = 1;
        int r = origWormMessage(self, edx, sender, type, size, data);
        g_hideAll = 0;
        drawWorm(self);
        return r;
    }
    return origWormMessage(self, edx, sender, type, size, data);
}
static bool installResearch() {
    static const BYTE pat[] = "\x6A\xFF\x68\x00\x00\x00\x00\x64\xA1\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x83\xEC\x14\x8B\x44\x24\x28\x53\x55\x8B\x6C\x24\x2C\x56\x57\x6A\x03\x6A\x02\x50\x55\xE8\x00\x00\x00\x00\x8B\x54\x24\x3C\x8B\x74\x24\x44\x69\xD2\x00\x00\x00\x00";
    BYTE *ctor = find("ConstructCTaskWorm", pat, "???????xx????xxxx????xxxxxxxxxxxxxxxxxxxxxx????xxxxxxxxxx????");
    if (!ctor) return false;
    DWORD *vtable = *(DWORD **)(ctor + 0x49);
    if (MH_CreateHook((void *)vtable[2], (void *)&hookWormMessage, (void **)&origWormMessage) != MH_OK ||
        MH_EnableHook((void *)vtable[2]) != MH_OK) return false;
    logf("worm hook on (CTaskWorm::Message 0x%08lX)\n", vtable[2]);
    return true;
}

// ---------------------------------------------------------------- on-screen notes ([Notes], aik 2026-12-13)
// A small ticker top left, like the teletype of wkBallisticHistory's GUNNER look: when a setting is changed in the
// game (trail hotkeys …) the new state is typed there in the IBM EGA 8×14 font and disappears after a few seconds.
// Purely local – nothing goes to the network, the replay or the chat queue, so it also works in replays.
// How: our own 8-bit bitmaps, blitted with the display's DrawScaled (vtable +0x50, WormForge) at a screen position,
// from inside our DrawScaled hook (before W:A's HUD). The bitmap header is a copy of the first 8-bit HUD bitmap that
// passes by (layout from wkJellyWorm: +0x8 data, +0xC bit depth, +0x10 row size, +0x14/+0x18 max size, +0x24/+0x28
// current size), its pixels point to our buffer. (First try borrowed W:A's world text box, DDGame+0x544, like
// wkBallisticHistory's toast – but W:A shows that box itself, so the text appeared twice.)
typedef void(__fastcall *DrawScaled_t)(void *, int, int, int, BYTE *, int, int, int, int, DWORD);
static DrawScaled_t origDrawScaled = nullptr;
static std::vector<BYTE> g_ega;          // 256 characters × 14 rows, 1 byte per row (bit 7 = left pixel)
static int g_notesOn = 1, g_noteMs = 3500, g_noteLines = 4;
static DWORD g_noteRgb = 0xC0C0C0;       // R | G<<8 | B<<16
struct Note { std::string text; DWORD start; bool typed; DWORD ms; };
static std::deque<Note> g_notes;
static void notePush(char *b, int mode) {
    logf("note: %s\n", b);
    if (!g_notesOn || mode == 0) return;
    for (char *c = b; *c; c++) *c = (char)toupper((unsigned char)*c);
    if (mode == 1) g_notes.clear();   // brief: only the newest line
    g_notes.push_back({std::string("> ") + b, GetTickCount(), mode == 2, mode == 2 ? (DWORD)g_noteMs : 1500});
    while ((int)g_notes.size() > g_noteLines) g_notes.pop_front();
}
static void notify(const char *fmt, ...) {
    char b[160]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
    notePush(b, g_noteMode);
}
// the notes hotkey itself always shows (also "off", briefly) – otherwise switching off would be silent
static void notifyForce(const char *fmt, ...) {
    char b[160]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
    notePush(b, g_noteMode == 2 ? 2 : 1);
}
static const int NOTE_W = 8 * 100, NOTE_H = 14, NOTE_HDR = 0x40;
static BYTE g_noteTpl[NOTE_HDR]; static bool g_haveTpl = false;
static BYTE g_noteHdr[8][NOTE_HDR];      // one bitmap per line (in case DrawScaled only queues the pointer)
static BYTE g_notePix[8][NOTE_W * NOTE_H];
static BYTE *noteBitmap(int slot, const char *msg, BYTE ink, int *w, int *h) {
    if (!g_haveTpl || g_ega.empty() || slot < 0 || slot >= 8) return nullptr;
    int n = std::min((int)strlen(msg), NOTE_W / 8);
    if (n <= 0) return nullptr;
    BYTE *hd = g_noteHdr[slot], *px = g_notePix[slot];
    memcpy(hd, g_noteTpl, NOTE_HDR);
    *(BYTE **)(hd + 8) = px; *(int *)(hd + 0xC) = 8; *(int *)(hd + 0x10) = NOTE_W;
    *(int *)(hd + 0x14) = NOTE_W; *(int *)(hd + 0x18) = NOTE_H;
    memset(px, 0, sizeof g_notePix[slot]);   // 0 = transparent
    for (int y = 0; y < NOTE_H; y++)
        for (int i = 0; i < n; i++) {
            BYTE g = g_ega[(BYTE)msg[i] * 14 + y];
            for (int x = 0; x < 8; x++) if (g & (0x80 >> x)) px[y * NOTE_W + i * 8 + x] = ink;
        }
    *w = n * 8; *h = NOTE_H;
    *(int *)(hd + 0x24) = *w; *(int *)(hd + 0x28) = *h;
    return hd;
}
static void notesDraw(void *disp) {
    if (g_notes.empty() || !disp) return;
    // once per picture: the sky rect counts the pictures; without it at most every 15 ms
    static DWORD lastPass = 0xFFFFFFFF, lastTime = 0; DWORD now = GetTickCount();
    if (g_pass == lastPass && now - lastTime < 40) return;
    if (g_pass != lastPass) lastPass = g_pass; else if (now - lastTime < 15) return;
    lastTime = now;
    while (!g_notes.empty() && now - g_notes.front().start > (g_notes.front().typed ? g_notes.front().text.size() * 8 : 0) + g_notes.front().ms) g_notes.pop_front();
    BYTE *d = (BYTE *)disp;
    if (readable(d + 0x3560, 8) < 8) return;
    static DWORD ink = 0, gen = 0xFFFFFFFF; extern DWORD g_matchGenPublic;
    if (gen != g_matchGenPublic && g_display) { gen = g_matchGenPublic; ink = nearestSlot(g_noteRgb); }
    if (!ink) return;
    int camX = *(int *)(d + 0x3560), camY = *(int *)(d + 0x3564), y = 34;
    for (size_t i = 0; i < g_notes.size(); i++) {
        const Note &n = g_notes[i];
        size_t shown = n.typed ? std::min(n.text.size(), (size_t)((now - n.start) / 8 + 1)) : n.text.size();   // typed: 8 ms per character
        std::string line = n.text.substr(0, shown);
        if (i + 1 == g_notes.size() && n.typed) line += (now / 250) & 1 ? "_" : " ";             // blinking cursor
        int w = 0, h = 0;
        BYTE *bmp = noteBitmap((int)i, line.c_str(), (BYTE)ink, &w, &h);
        if (!bmp) return;
        origDrawScaled(disp, 0, (12 - camX + w / 2) << 16, (y - camY + h / 2) << 16, bmp, 0, 0, w, h, 0x100000);
        y += 16;
    }
}
static void __fastcall hookDrawScaled(void *disp, int edx, int x, int y, BYTE *bmp, int sx, int sy, int sw, int sh, DWORD flags) {
    if (!g_haveTpl && bmp && readable(bmp, NOTE_HDR) >= NOTE_HDR && *(int *)(bmp + 0xC) == 8) {
        memcpy(g_noteTpl, bmp, NOTE_HDR); g_haveTpl = true;
        logf("notes: bitmap header from a HUD blit (%dx%d)\n", *(int *)(bmp + 0x14), *(int *)(bmp + 0x18));
    }
    notesDraw(disp);   // the HUD blits come every picture (also in replays)
    origDrawScaled(disp, edx, x, y, bmp, sx, sy, sw, sh, flags);
}
static void installDrawScaled() {
    static bool done = false;
    if (done || !g_display || !g_notesOn || g_ega.empty()) return;
    done = true;
    void *fn = (*(void ***)g_display)[0x50 / 4];
    if (MH_CreateHook(fn, (void *)&hookDrawScaled, (void **)&origDrawScaled) == MH_OK && MH_EnableHook(fn) == MH_OK)
        logf("notes: display DrawScaled hooked at 0x%08lX\n", (DWORD)fn);
    else logf("notes: DrawScaled hook FAILED – no on-screen notes\n");
}
static void installNotes(const std::string &dir, const std::string &ini) {
    g_notesOn = GetPrivateProfileIntA("Notes", "Enabled", 1, ini.c_str());
    g_noteMs = GetPrivateProfileIntA("Notes", "Seconds", 4, ini.c_str()) * 1000;
    g_noteHello = GetPrivateProfileIntA("Notes", "Hotkeys", 1, ini.c_str());
    {   char k[32]; GetPrivateProfileStringA("Notes", "Mode", "on", k, sizeof k, ini.c_str());
        g_noteMode = !_stricmp(k, "off") ? 0 : !_stricmp(k, "brief") ? 1 : 2;
        GetPrivateProfileStringA("Notes", "Key", "Ctrl+I", k, sizeof k, ini.c_str()); g_keyNotes = parseKey(k); strncpy(g_keyNotesName, k, 31); }
    if (!g_notesOn) { logf("notes: off\n"); return; }
    char buf[MAX_PATH];
    GetPrivateProfileStringA("Notes", "Colour", "C0C0C0", buf, sizeof buf, ini.c_str());
    { DWORD rgb = strtoul(buf, nullptr, 16); g_noteRgb = (rgb >> 16 & 0xFF) | (rgb & 0xFF00) | (rgb & 0xFF) << 16; }
    GetPrivateProfileStringA("Notes", "Font", "wkMinimal\\ibm-ega-8x14.bin", buf, sizeof buf, ini.c_str());
    std::string fp = buf;
    if (fp.size() < 2 || (fp[1] != ':' && fp[0] != '\\' && fp[0] != '/')) fp = dir + "\\" + fp;
    if (FILE *f = fopen(fp.c_str(), "rb")) {
        g_ega.assign(256 * 14, 0);
        size_t got = fread(g_ega.data(), 1, g_ega.size(), f); fclose(f);
        if (got != g_ega.size()) g_ega.clear();
    }
    logf("notes: font %s %s\n", fp.c_str(), g_ega.empty() ? "missing – no on-screen notes" : "loaded");
}

// ---------------------------------------------------------------- fairness announcement (wkCommon)
static void onMinimalGameStart(BYTE *, BYTE *, int frame, bool subsequent, void *) {
    static DWORD genAtStart = 0;
    // Reset only if the worm hook has not done it since the last game started (DDGame at the same address).
    // And only at a real start: aik's live game 2026-12-13 got a "restart" at frame 15641 of a running match – the
    // reset classified the land a second time on the already recoloured palette and painted the crater rims (no
    // collision) as land: grey land that worms fell through. A new game starts near frame 0.
    if (subsequent && g_matchGen == genAtStart) {
        if (frame < 500) newMatch(g_matchDD, "game restarted");
        else logf("game: \"restart\" at frame %d of a running match ignored (no reset)\n", frame);
    }
    genAtStart = g_matchGen;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) {
        if (reason == DLL_PROCESS_DETACH) wk::logClose();
        return TRUE;
    }
    std::string dir = wk::dllDir(self), ini = dir + "\\wkMinimal.ini";
    g_iniPath = ini; g_dllDir = dir;
    if (!GetPrivateProfileIntA("General", "Enabled", 1, ini.c_str())) return TRUE;
    char logDir[MAX_PATH] = "";   // development: keep the log out of the game folder
    GetPrivateProfileStringA("General", "LogDir", dir.c_str(), logDir, sizeof logDir, ini.c_str());
    // development (LogDir set): one log per process – two test instances share the ini and LogDir
    bool devLog = GetPrivateProfileIntA("General", "LogPerProcess", 0, ini.c_str()) != 0;
    std::string logName = devLog ? "\\wkMinimal-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount() % 100000) + ".log" : "\\wkMinimal.log";
    wk::logOpenPath((std::string(logDir) + logName).c_str());
    char waves[16] = "", water[16] = "", buf[32] = "";
    GetPrivateProfileStringA("Water", "Waves", "all", waves, sizeof waves, ini.c_str());
    GetPrivateProfileStringA("Water", "Water", "line", water, sizeof water, ini.c_str());
    g_waterMode = !_stricmp(water, "line") ? 2 : 0;
    g_noBubbles = GetPrivateProfileIntA("Water", "Bubbles", 0, ini.c_str()) == 0;
    bool fill = GetPrivateProfileIntA("Water", "FillFix", 1, ini.c_str()) != 0 && g_waterMode == 0;
    GetPrivateProfileStringA("Water", "LineColour", "0", buf, sizeof buf, ini.c_str());
    g_lineColour = strtoul(buf, nullptr, 16);
    GetPrivateProfileStringA("Water", "LineLayer", "20000", buf, sizeof buf, ini.c_str());
    g_lineLayer = strtoul(buf, nullptr, 16);
    g_lineWidth = GetPrivateProfileIntA("Water", "LineWidth", 1, ini.c_str());
    if (g_lineWidth < 1) g_lineWidth = 1;
    g_hatch = GetPrivateProfileIntA("Water", "Hatch", 1, ini.c_str());
    g_hatchSpacing = GetPrivateProfileIntA("Water", "HatchSpacing", 10, ini.c_str());
    g_hatchDepth = GetPrivateProfileIntA("Water", "HatchDepth", 1000, ini.c_str());
    GetPrivateProfileStringA("Water", "HatchColour", "0", buf, sizeof buf, ini.c_str());
    g_hatchColour = strtoul(buf, nullptr, 16);
    char land[16] = "";
    GetPrivateProfileStringA("Land", "Land", "normal", land, sizeof land, ini.c_str());
    g_landMode = !_stricmp(land, "flat");
    GetPrivateProfileStringA("Land", "LandColour", "808080", buf, sizeof buf, ini.c_str());
    { DWORD rgb = strtoul(buf, nullptr, 16); g_landColour = (rgb >> 16 & 0xFF) | (rgb & 0xFF00) | (rgb & 0xFF) << 16; }
    logf("wkMinimal – Land=%s LandColour=%s\n", land, buf);
    GetPrivateProfileStringA("Land", "HoleColour", "282828", buf, sizeof buf, ini.c_str());
    { DWORD rgb = strtoul(buf, nullptr, 16); g_holeColour = (rgb >> 16 & 0xFF) | (rgb & 0xFF00) | (rgb & 0xFF) << 16; }
    logf("wkMinimal – Waves=%s Water=%s Bubbles=%d FillFix=%d LineColour=%lX LineLayer=%lX LineWidth=%d Hatch=%d/%d px/%d px/%lX\n",
         waves, water, !g_noBubbles, fill, g_lineColour, g_lineLayer, g_lineWidth, g_hatch, g_hatchSpacing, g_hatchDepth, g_hatchColour);
    bool waveHook = _stricmp(waves, "off") != 0;
    g_minLayer = 0;

    wk::peImageRange(g_base, g_size);
    if (MH_Initialize() != MH_OK) { logf("MinHook init failed\n"); return TRUE; }
    wk::AnnounceConfig ac{};
    ac.moduleName = "wkMinimal";
    ac.lobbySuffix = "is using wkMinimal: a research WormKit that draws hitboxes instead of graphics "
                     "and shows what waves and decoration hide. Not for fair games!";
    ac.gameText = "[wkMinimal] I'm using a research WormKit that draws hitboxes and shows what "
                  "waves and decoration hide. Not for fair games!";
    ac.onGameStart = &onMinimalGameStart;
    if (!wk::installAnnounce(ac)) {   // no announcement → no wkMinimal at all
        logf("lobby or game chat functions not found – wkMinimal stays OFF (it must be able to tell other players)\n");
        MH_DisableHook(MH_ALL_HOOKS);
        return TRUE;
    }
    {   char m[32]; GetPrivateProfileStringA("Worms", "Mode", "normal", m, sizeof m, ini.c_str());
        g_wormMode = !_stricmp(m, "hitbox");
        GetPrivateProfileStringA("Worms", "Colour", "team", buf, sizeof buf, ini.c_str());
        g_wormTeamColour = _stricmp(buf, "white") != 0;
        logf("wkMinimal – Worms=%s Colour=%s\n", m, buf); }
    {   char m[32]; GetPrivateProfileStringA("Display", "Sprites", "normal", m, sizeof m, ini.c_str());
        g_hideWorld = !_stricmp(m, "none");
        logf("wkMinimal – Sprites=%s\n", m); }
    if (!waveHook) g_waveSprite = 0xFFFFFFFF;   // stub only for hiding worm sprites
    if (waveHook || g_wormMode || g_hideWorld) install();
    if (waveHook && fill && g_minLayer == 0) fillFix();
    g_maxDetail = GetPrivateProfileIntA("Display", "MaxDetail", -1, ini.c_str());
    {   char m[32]; GetPrivateProfileStringA("Objects", "Mode", "normal", m, sizeof m, ini.c_str());
        g_objMode = !_stricmp(m, "hitbox");
        GetPrivateProfileStringA("Objects", "ObjectColour", "FF0000", buf, sizeof buf, ini.c_str());
        DWORD rgb = strtoul(buf, nullptr, 16); g_objRGB = (rgb >> 16 & 0xFF) | (rgb & 0xFF00) | (rgb & 0xFF) << 16;
        GetPrivateProfileStringA("Objects", "Layer", "20000", buf, sizeof buf, ini.c_str());
        g_objLayer = strtoul(buf, nullptr, 16);
        g_craterMode = GetPrivateProfileIntA("Objects", "Crater", 1, ini.c_str());
        g_ringsExtra = GetPrivateProfileIntA("Objects", "DamageRings", 0, ini.c_str());
        {   char rc[16]; GetPrivateProfileStringA("Objects", "RestColour", "76240A", rc, sizeof rc, ini.c_str());
            DWORD v = strtoul(rc, nullptr, 16); g_restRGB = (v >> 16 & 0xFF) | (v & 0xFF00) | (v & 0xFF) << 16; }
        {   char k[32]; GetPrivateProfileStringA("Objects", "KeyRings", "Ctrl+R", k, sizeof k, ini.c_str()); g_keyRings = parseKey(k); strncpy(g_keyRingsName, k, 31); }
        g_gasMode = GetPrivateProfileIntA("Objects", "Gas", 1, ini.c_str());
        g_fireMode = GetPrivateProfileIntA("Objects", "Fire", 1, ini.c_str());
        g_trailProj = GetPrivateProfileIntA("Trails", "Projectiles", 1, ini.c_str());
        g_trailWorms = GetPrivateProfileIntA("Trails", "Worms", 0, ini.c_str());
        g_trailLength = GetPrivateProfileIntA("Trails", "Length", 0, ini.c_str());
        {   char k[32]; GetPrivateProfileStringA("Trails", "Keep", "turn", k, sizeof k, ini.c_str());
            g_trailKeepTurns = !_stricmp(k, "all") ? 0 : !_strnicmp(k, "turns:", 6) ? atoi(k + 6) : 1;
            if (g_trailKeepTurns < 0) g_trailKeepTurns = 1;
            GetPrivateProfileStringA("Trails", "KeyWhat", "Ctrl+T", k, sizeof k, ini.c_str()); g_keyWhat = parseKey(k); strncpy(g_keyWhatName, k, 31);
            GetPrivateProfileStringA("Trails", "KeyKeep", "Ctrl+Shift+T", k, sizeof k, ini.c_str()); g_keyKeep = parseKey(k); strncpy(g_keyKeepName, k, 31);
            logf("wkMinimal – Trails: projectiles %d worms %d length %d keep %s (%d turns, 0 = all)\n", g_trailProj, g_trailWorms, g_trailLength, k, g_trailKeepTurns); }
        logf("wkMinimal – Objects=%s ObjectColour=%06lX Layer=%lX Crater=%d Gas=%d\n", m, rgb, g_objLayer, g_craterMode, g_gasMode); }
    installNotes(dir, ini);
    g_renderReserve = GetPrivateProfileIntA("Display", "RenderReserve", 4096, ini.c_str());
    g_viewMargin = GetPrivateProfileIntA("Display", "ViewMargin", 64, ini.c_str());
    g_research = GetPrivateProfileIntA("Research", "Objects", 0, ini.c_str());
    g_renderDemo = GetPrivateProfileIntA("Research", "RenderDemo", 0, ini.c_str());
    g_demoRamp = GetPrivateProfileIntA("Research", "RenderDemoRamp", 40, ini.c_str());
    if (g_renderDemo) logf("wkMinimal – render demo on, %d lines per second more\n", g_demoRamp);
    for (int &c : g_teamColour) c = -1;
    // worm hook: finds DDGame (land classes), resets per-match state (newMatch), research log
    if (!installResearch()) {   // always: the in-game announcement also runs from here – no hook, no wkMinimal
        logf("worm hook not found – wkMinimal stays OFF (it must be able to tell other players)\n");
        MH_DisableHook(MH_ALL_HOOKS);
        return TRUE;
    }
    if (g_waterMode || g_landMode || g_objMode || g_wormMode) installWaterRects();
    if (g_objMode) installObjects();
    if (g_objMode && g_gasMode) installGas();
    if (g_objMode && g_fireMode) installFire();
    if (g_wormMode || g_hideWorld) installDrawLocal();   // DrawRect also drives the land colour (once per frame)
    if (g_noBubbles || g_landMode || g_objMode || g_wormMode) installDither();   // sprite loaders give the display
    return TRUE;
}
