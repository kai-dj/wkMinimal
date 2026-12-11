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
#include <map>
#include <ctype.h>
#include <math.h>
#include <string>

// ---------------------------------------------------------------- settings & log
static FILE *g_log = nullptr;
static void logf(const char *fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fflush(g_log);
}

extern "C" {
DWORD g_waveSprite = 0x26C;      // sprite id (low 16 bits) of the water waves
DWORD g_minLayer = 0;            // hide wave rows with layer ≥ this (0 = all rows)
DWORD g_active = 1;              // 0 = draw everything (module idle)
DWORD g_hideAll = 0;             // worms as hitboxes: set while a worm renders → every sprite is skipped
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
static int g_maxDetail = -1;         // [Display] MaxDetail: clamp the detail level (DDGame+0x764C, 0..5); -1 = off
static int g_landSlot = -1;          // a pure land slot (LandColour) for pixels that became land (girders, arrows)
static BYTE *g_landImg = nullptr;    // Landscape+0x910
static int g_research = 0;          // [Research] Objects=1
static const char *g_spriteName[1024];   // sprite id → file name (from the loader)
static int g_wormMode = 0;          // [Worms] Mode=hitbox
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
6:  cmp  dword ptr [_g_active], 0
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
    jmp  dword ptr [_g_origDrawLocal]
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
static BYTE *g_base = nullptr;
static DWORD g_size = 0;

static BYTE *find(const char *name, const BYTE *pat, const char *mask, BYTE *from = nullptr) {
    size_t n = strlen(mask);
    BYTE *p = from ? from : g_base;
    for (; p + n < g_base + g_size; p++) {
        size_t k = 0;
        while (k < n && (mask[k] == '?' || p[k] == pat[k])) k++;
        if (k == n) {
            logf("pattern %-16s at 0x%08lX\n", name, (DWORD)p);
            return p;
        }
    }
    logf("pattern %-16s NOT FOUND\n", name);
    return nullptr;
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

static size_t readable(const BYTE *p, size_t n) {
    MEMORY_BASIC_INFORMATION m;
    if (!VirtualQuery(p, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return 0;
    size_t left = (const BYTE *)m.BaseAddress + m.RegionSize - p;
    return left < n ? left : n;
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
static void drawHatch(void *scene, int x1, int x2, int water, DWORD colour) {
    if (!g_drawPolyline || g_hatchSpacing < 2) return;
    const int s = g_hatchSpacing << 16, d = g_hatchDepth << 16;
    static int32_t pts[128 * 3];
    int n = 0, x = x1 - (x1 % s), top = 1;   // grid fixed in world coordinates: no crawling
    auto put = [&](int px, int py) {
        if (n == 128) { drawPolyline(scene, n, pts, colour); pts[0] = pts[3 * 127]; pts[1] = pts[3 * 127 + 1]; n = 1; }
        pts[3 * n] = px; pts[3 * n + 1] = py; pts[3 * n + 2] = 0; n++;
    };
    put(x, water);
    while (x < x2 + d) {                    // "/" lines: from the water line down to the left
        if (top) { put(x - d, water + d); put(x - d + s, water + d); }
        else     { put(x + s, water); put(x + 2 * s, water); x += 2 * s; }
        top = !top;
    }
    if (n > 1) drawPolyline(scene, n, pts, colour);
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
    int n = 0, x1 = w, y1 = h, x2 = -1, y2 = -1;
    for (int y = 0; y < h; y++) {
        BYTE *row = data + y * pitch;
        for (int x = 0; x < w; x++) {
            BYTE v = row[x];
            if (!v || g_slotKind[v]) continue;
            row[x] = (BYTE)g_landSlot; n++;
            x1 = x < x1 ? x : x1; x2 = x > x2 ? x : x2; y1 = y < y1 ? y : y1; y2 = y > y2 ? y : y2;
        }
    }
    static int logged = 0;
    if (n && logged++ < 40) logf("land: %d new land pixels (sprite colours) at %d,%d..%d,%d -> slot %d\n", n, x1, y1, x2, y2, g_landSlot);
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
static void __fastcall hookDrawRect(void *q, int edx, DWORD layer, int x1, int y1, int x2, int y2, DWORD colour) {
    static int logged = 0;
    g_queue = q;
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
        if (g_hatch) drawHatch(q, x1, x2, water, g_hatchColour ? g_hatchColour : c);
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
    if (g_hatch) g_drawPolyline = find("DrawPolyline", polyPat, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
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
static void drawCircle(int cx, int cy, int r, DWORD colour) {
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        const int pts[8][2] = {{x, y}, {y, x}, {-y, x}, {-x, y}, {-x, -y}, {-y, -x}, {y, -x}, {x, -y}};
        for (auto &p : pts) { int px = cx + p[0], py = cy + p[1]; origDrawRect(g_queue, 0, g_objLayer, px << 16, py << 16, (px + 1) << 16, (py + 1) << 16, colour); }
        y++;
        if (err < 0) err += 2 * y + 1; else { x--; err += 2 * (y - x) + 1; }
    }
}
static bool drawHitbox(BYTE *obj, DWORD colour = 0xFFFFFFFF, bool fill = false) {
    if (colour == 0xFFFFFFFF) colour = g_objColour;
    if (!g_queue || !origDrawRect || readable(obj, 0xE0) < 0xE0) return false;
    Shape *sh = shapeOf(*(BYTE **)(obj + 0xDC), fill);
    if (!sh) return false;
    int px = *(int *)(obj + 0x84) >> 16, py = *(int *)(obj + 0x88) >> 16;
    for (int i = 0; i < sh->n; i++) {
        const Run &r = sh->runs[i];
        int x = px - sh->ax + r.x1, y = py - sh->ay + r.y;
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
        if (type == 3 && g_objMode) {
            if (!g_objPicked && g_display) { g_objPicked = true; pickObjColour(); }
            if (g_objColour && drawHitbox(self)) {
                if (N == 1 && g_craterMode && readable(self, 0x180) >= 0x180) {   // missile: launchdata +0x15C, explosion +0x0C
                    int *ex = (int *)(self + 0x15C + 0x0C);
                    static int elog = 0;
                    if (elog < 20) { elog++; logf("missile %p launch: size %d speed %d | explosion flags %X bias %d push %d damage %d var %d\n", self,
                        *(int *)(self + 0x15C), *(int *)(self + 0x160), ex[0], ex[1], ex[2], ex[3], ex[4]); }
                    int r = ex[3];
                    if (r > 0 && r < 200) drawCircle(*(int *)(self + 0x84) >> 16, *(int *)(self + 0x88) >> 16, r, g_objColour);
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
    int n = *(int *)(t + 0x10); BYTE **arr = *(BYTE ***)(t + 0x14);
    if (n <= 0 || n > 4096 || !arr || readable((BYTE *)arr, 4 * n) < (size_t)(4 * n)) return;
    for (int i = 0; i < n; i++) walk(arr[i], depth + 1);
}
// Worms as hitboxes: the worm's own render runs with every sprite skipped (labels etc. stay if they are not
// sprites); the first skipped sprite tells the facing (0x40000 = faces right). Then the 9×16 mask, filled.
static DWORD g_wormSlot[8], g_whiteSlot = 0, g_aimSlot = 0; static bool g_wormSlots = false;
static int g_teamColour[16];   // per team: index into g_wormSlot, -1 = not seen yet (reset by newMatch)
static void drawWorm(BYTE *w) {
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

    drawHitbox(w, c, true);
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
            if (n++ < 400) logf("worm %p team %d state %X aim +264=%08lX +24C=%08lX power +248=%08lX right %d | %s\n", w, team, *(DWORD *)(w + 0x44), aim, fa, pw, right, sp);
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
static BYTE *g_matchDD = nullptr;
static void newMatch(BYTE *dd, const char *why) {
    g_matchGen++;
    g_matchDD = dd;
    g_ddgame = nullptr; g_nMasks = 0;              // findMasks searches again
    g_classified = false; g_landImg = nullptr; g_landSlot = -1;
    memset(g_slotKind, 0, sizeof g_slotKind);
    g_queue = nullptr;                             // the old match's render queue; DrawRect sets the new one
    for (auto &[key, sh] : g_shapes) delete sh;    // collision masks are the match's objects
    g_shapes.clear();
    g_objPicked = false; g_wormSlots = false;      // palette slots: new palettes
    for (int &c : g_teamColour) c = -1;
    logf("match %lu: per-match state reset (%s, DDGame %p)\n", g_matchGen, why, dd);
}

static void announceFromRender();   // in-game announcement, see below
static int __fastcall hookWormMessage(BYTE *self, DWORD edx, void *sender, int type, int size, void *data) {
    if (type == 3) {
        BYTE *dd = *(BYTE **)(self + 0x2C);
        if (dd && dd != g_matchDD) newMatch(dd, "new DDGame");
        announceFromRender();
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

// ---------------------------------------------------------------- lobby announcement (always on)
// wkMinimal shows things the normal graphics hide – in an online game
// that is an unfair advantage. So it tells the game room, every time: when you enter a game lobby (host or
// client, also the lobby after a game) and, as host, when a new player joins. Only the game room hears it
// ("greentext", like wkTerrainSync's "is using" line) – never the WormNET channels.
// If the lobby functions are not found, the whole module stays off (see DllMain).
// This is a deliberate design decision, not an optional feature: please do not remove, weaken or hide the
// announcement (the author's explicit wish; see the fairness note at the top of this file and the README).
// Function patterns from wkTerrainSync / wkRealTime (WTFPL, see THIRD_PARTY.md); the leading bytes are
// wildcards because other WormKits may have hooked the same functions (a jmp in the first bytes).
typedef void(__fastcall *SendGreentext_t)(const char *msg, void *edx, void *screen, int a3, int a4);
typedef int(__stdcall *Ctor2_t)(int a1, int a2);
typedef int(__stdcall *Ctor4_t)(DWORD a1, unsigned a2, char a3, int a4);
typedef int(__stdcall *Ctor1_t)(DWORD a1);
typedef int(__stdcall *Display_t)(int chat, char *msg);
typedef int(__fastcall *HostPacket_t)(DWORD self, DWORD edx, int slot, unsigned char *packet, size_t size);
static SendGreentext_t g_sendGreentext = nullptr;
static const char *g_nick = nullptr;        // own nickname (address read from the greentext function)
static Ctor2_t origHostScreen = nullptr, origClientScreen = nullptr;
static Ctor4_t origHostEndScreen = nullptr;
static Ctor1_t origClientEndScreen = nullptr;
static Display_t origDisplay = nullptr;
static HostPacket_t origHostPacket = nullptr;
static DWORD g_lobby = 0;                   // current game-lobby screen (host or client)
static bool g_announce = false;             // say it at the next chat line of that screen
static DWORD g_seenSlots = 0;               // host: player slots that already got the announcement

static void lobbyEntered(DWORD screen) { g_lobby = screen; g_announce = true; g_seenSlots = 0; }
static int __stdcall hookHostScreen(int a1, int a2) { int r = origHostScreen(a1, a2); lobbyEntered(a1); return r; }
static int __stdcall hookClientScreen(int a1, int a2) { int r = origClientScreen(a1, a2); lobbyEntered(a1); return r; }
static int __stdcall hookHostEndScreen(DWORD a1, unsigned a2, char a3, int a4) {
    int r = origHostEndScreen(a1, a2, a3, a4); lobbyEntered(a1); return r; }
static int __stdcall hookClientEndScreen(DWORD a1) { int r = origClientEndScreen(a1); lobbyEntered(a1); return r; }

// Host: the first packet from a player slot = somebody new in the room → announce again.
static int __fastcall hookHostPacket(DWORD self, DWORD edx, int slot, unsigned char *packet, size_t size) {
    if (slot >= 0 && slot < 32 && !(g_seenSlots & 1u << slot)) { g_seenSlots |= 1u << slot; g_announce = true; }
    return origHostPacket(self, edx, slot, packet, size);
}

// Every chat line of a lobby passes here (chat = screen + 0x10318). The first line after entering the room
// (or after a join) means the room is live → send the greentext. Sending shows a line too → flag first.
static int __stdcall hookDisplay(int chat, char *msg) {
    int r = origDisplay(chat, msg);
    if (g_announce && g_lobby && (DWORD)chat == g_lobby + 0x10318) {
        g_announce = false;
        char line[200];
        snprintf(line, sizeof line, "%s is using wkMinimal: a research WormKit that draws hitboxes instead of graphics "
                 "and shows what waves and decoration hide. Not for fair games!", g_nick ? g_nick : "Someone");
        logf("lobby: announced in room 0x%08lX\n", g_lobby);
        g_sendGreentext(line, nullptr, (void *)g_lobby, 0, 0);
    }
    return r;
}

static bool installAnnounce() {
    struct P { const char *name; const char *pat; const char *mask; BYTE *at; };
    P p[] = {
        {"LobbySendGreentext", "\x6A\xFF\x68\x00\x00\x00\x00\x64\xA1\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x51\x56\x57\x8B\xF1\x68\x00\x00\x00\x00\x8D\x4C\x24\x0C\xE8\x00\x00\x00\x00\x80\x7C\x24\x00\x00", "???????xx????xxxx????xxxxxx????xxxxx????xxx??"},
        {"LobbyDisplayMessage", "\x55\x8B\xEC\x83\xE4\xF8\x64\xA1\x00\x00\x00\x00\x6A\xFF\x68\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x83\xEC\x30\x53\x56\x57\xE8\x00\x00\x00\x00\x33\xC9\x85\xC0\x0F\x95\xC1\x85\xC9\x75\x0A\x68\x00\x00\x00\x00\xE8\x00\x00\x00\x00", "??????xx????xxx????xxxx????xxxxxxx????xxxxxxxxxxxx????x????"},
        {"LobbyHostScreen", "\x6A\xFF\x68\x00\x00\x00\x00\x64\xA1\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x83\xEC\x5C\x53\x8B\x5C\x24\x74\x55\x8B\x6C\x24\x74\x57\x8D\xBD\x00\x00\x00\x00\x57\x53\x68\x00\x00\x00\x00", "???????xx????xxxx????xxxxxxxxxxxxxxxx????xxx????"},
        {"LobbyHostEndScreen", "\x64\xA1\x00\x00\x00\x00\x6A\xFF\x68\x00\x00\x00\x00\x50\x8B\x44\x24\x14\x64\x89\x25\x00\x00\x00\x00\x53\x8B\x5C\x24\x1C\x56\x57\x8B\x7C\x24\x1C\x53\x50\x57\xE8\x00\x00\x00\x00\x6A\x01\x8D\x8F\x00\x00\x00\x00\xC7\x44\x24\x00\x00\x00\x00\x00\x51", "??????xxx????xxxxxxxx????xxxxxxxxxxxxxxx????xxxx????xxx?????x"},
        {"LobbyClientScreen", "\x6A\xFF\x68\x00\x00\x00\x00\x64\xA1\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x83\xEC\x5C\x53\x8B\x5C\x24\x74\x55\x8B\x6C\x24\x74\x56\x57\x53\x55\xB9\x00\x00\x00\x00", "???????xx????xxxx????xxxxxxxxxxxxxxxxxx????"},
        {"LobbyClientEndScreen", "\x64\xA1\x00\x00\x00\x00\x6A\xFF\x68\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x53\x56\x57\x8B\x7C\x24\x1C\x6A\x01\x57\xB9\x00\x00\x00\x00\xE8\x00\x00\x00\x00\x8D\x87\x00\x00\x00\x00\x50\x33\xDB\x68\x00\x00\x00\x00\x53", "??????xxx????xxxx????xxxxxxxxxxx????x????xx????xxxx????x"},
        {"HostLobbyPacket", "\x83\xEC\x10\x8B\x44\x24\x1C\x83\xF8\x02\x53\x8B\xD9\x89\x5C\x24\x04\x0F\x82\x00\x00\x00\x00\x55\x8B\x6C\x24\x20\x0F\xB7\x4D\x00\x85\xC9\x56\x57\x0F\x84\x00\x00\x00\x00\x83\xF9\x10\x0F\x84\x00\x00\x00\x00\x83\xF9\x1A\x74\x18", "???????xxxxxxxxxxxx????xxxxxxxxxxxxxxx????xxxxx????xxxxx"},
    };
    for (auto &x : p)
        if (!(x.at = find(x.name, (const BYTE *)x.pat, x.mask))) return false;
    g_sendGreentext = (SendGreentext_t)p[0].at;
    g_nick = *(const char **)(p[0].at + 0x4D);
    void *hooks[][2] = {{p[1].at, (void *)&hookDisplay}, {p[2].at, (void *)&hookHostScreen},
                        {p[3].at, (void *)&hookHostEndScreen}, {p[4].at, (void *)&hookClientScreen},
                        {p[5].at, (void *)&hookClientEndScreen}, {p[6].at, (void *)&hookHostPacket}};
    void **origs[] = {(void **)&origDisplay, (void **)&origHostScreen, (void **)&origHostEndScreen,
                      (void **)&origClientScreen, (void **)&origClientEndScreen, (void **)&origHostPacket};
    for (int i = 0; i < 6; i++)
        if (MH_CreateHook(hooks[i][0], hooks[i][1], origs[i]) != MH_OK || MH_EnableHook(hooks[i][0]) != MH_OK) return false;
    logf("lobby announcement active\n");
    return true;
}

// ---------------------------------------------------------------- in-game announcement (always on)
// The lobby line can scroll by unseen in a busy room. So wkMinimal also says it once in the game itself, as a
// normal chat line from this player – the same message the game builds when you type something and press Enter
// (OnChatInput 0x52B730, 3.8.1). It goes through the game's own message queue, so every player sees it and it is
// part of the replay.
//   ProcessInput (0x5305E0, 3.8.1; EAX = game runtime, no stack arguments – WormForge PROCESS_INPUT) runs every
//   frame of a match, right before W:A collects the local input. The chat queue is runtime+0x28 (wkRealTime calls
//   it chatFifo; checked: 0x52CB17 mov eax,[esi+0x28]); world = [runtime+0x488] (WormForge: GameRuntime.world).
//   Until 2026-12-12 wkMinimal hooked process_chat (0x52C140) instead – that one runs only while the chat is used:
//   in one game the announcement came at frame 10189, in short games never (found with wkBallisticHistory).
//   The line itself is built and sent by the game's OnChatInput (see announceTick) – no hand-made message.
//   world+0x5CC = frame counter; world+0x7EF0 = recorded frame, -1 while a replay plays back (WormForge) – the
//   replay already holds the line, so nothing is sent then.
static BYTE *g_onChatInput = nullptr;

static void announceTick(BYTE *runtime) {
    if (!runtime || readable(runtime + 0x488, 4) < 4 || readable(runtime + 0x28, 4) < 4) return;
    void *queue = *(void **)(runtime + 0x28);
    static BYTE *world0 = nullptr;
    static int lastFrame = 0;
    static bool done = false;
    BYTE *world = *(BYTE **)(runtime + 0x488);
    if (!world || readable(world, 0x7EF4) < 0x7EF4 || !queue) return;
    int frame = *(int *)(world + 0x5CC);
    static DWORD genAtStart = 0;
    if (world != world0 || frame < lastFrame) {   // a new game (or a new replay)
        // Reset only if the worm hook has not done it since the last game started (DDGame at the same address).
        if (world0 && g_matchGen == genAtStart) newMatch(g_matchDD, "game restarted");
        genAtStart = g_matchGen;
        world0 = world; done = false;
        logf("game: started (frame %d, recorded frame %d)\n", frame, *(int *)(world + 0x7EF0));
    }
    lastFrame = frame;
    // Send after a second of the match (frame 50, like WormForge), once every machine is in it.
    if (done || frame < 50) return;
    done = true;
    if (*(int *)(world + 0x7EF0) < 0) { logf("game: replay playback – no announcement\n"); return; }
    // Let the game build and send the line itself, exactly as if the player had typed it and pressed Enter
    // (OnChatInput 0x52B730, 3.8.1: EAX = text, ECX = runtime, stack: chat queue; ret 4 – as WormForge's post_chat).
    // Live test 2026-12-12: our own PlayerChat message in the queue arrived only from the machine whose turn it
    // was – a client that wasn't on turn was never heard. Typed chat works at any time.
    char text[] = "[wkMinimal] I'm using a research WormKit that draws hitboxes and shows what "
                         "waves and decoration hide. Not for fair games!";
    void *ring = queue;
    BYTE *rt = runtime;
    char *t = text;
    asm volatile("push %2\n\tcall *%3" : "+a"(t), "+c"(rt) : "r"(ring), "r"(g_onChatInput) : "edx", "memory", "cc");
    logf("game: announced in game chat (frame %d, via OnChatInput)\n", frame);
}
extern "C" void __cdecl onProcessInput(BYTE *runtime) { announceTick(runtime); }
// Second trigger, from the worm render hook (every frame on EVERY machine). Live test 2026-12-12: ProcessInput
// apparently runs only on the machine whose turn it is – the client announced in round 1 never, in round 2 after
// 6.4 s (its first turn). Here the runtime comes from the global game session: [G_GAME_SESSION] + 0xA0
// (WormForge, re/Signatures.toml + offsets.rs, MIT; 0x7A0884 in 3.8.1). Whichever trigger comes first sends.
static BYTE **g_gameSession = nullptr;
static void announceFromRender() {
    if (!g_gameSession || readable((BYTE *)g_gameSession, 4) < 4) return;
    BYTE *session = *g_gameSession;
    if (!session || readable(session + 0xA0, 4) < 4) return;
    announceTick(*(BYTE **)(session + 0xA0));
}
// ProcessInput keeps EAX (runtime) for itself: save every register, call the C function, go on in the original.
extern "C" void hookProcessInput();
extern "C" void *g_origProcessInput;
void *g_origProcessInput = nullptr;
asm(R"(
.intel_syntax noprefix
.globl _hookProcessInput
_hookProcessInput:
    pushfd
    pushad
    push eax
    call _onProcessInput
    add  esp, 4
    popad
    popfd
    jmp  dword ptr [_g_origProcessInput]
.att_syntax
)");

static bool installGameAnnounce() {
    BYTE *input = find("ProcessInput", (const BYTE *)"\x00\x00\x00\x00\x00\x00\x53\x56\x8B\xF0\x33\xDB\x39\x9E\x70\x02\x00\x00\x74\x00\x38\x9E\x90\x04\x00\x00\x75\x00\x8B\x86\x64\x02",
                       "??????xxxxxxxxxxxxx?xxxxxxx?xxxx");
    BYTE *gs = find("GameSession", (const BYTE *)"\x75\x49\x80\x3D\x00\x00\x00\x00\x00\x74\x29\xA1\x00\x00\x00\x00\x85\xC0\x74\x0A\x83\x78\x2C\x00\x75\x04\x33\xC0\xEB\x05\xB8\x01\x00\x00\x00\x33\xC9\x85\xC0\x0F",
                    "xxxx????xxxx????" "xxxxxxxxxxxxxxxxxxxxxxxx");   // 40 bytes
    // OnChatInput (pattern from wkRealTime, WTFPL; leading bytes wildcards: wkHatFun hooks it too)
    g_onChatInput = find("OnChatInput", (const BYTE *)"\x81\xEC\x00\x00\x00\x00\x55\x56\x57\x8B\xF8\x8A\x07\x84\xC0\x8B\xF1\x0F\x84\x00\x00\x00\x00\x3C\x2F\x0F\x85\x00\x00\x00\x00\x8D\x44\x24\x40",
                         "??????xxxxxxxxxxxxx????xxxx????xxxx");
    if (!input || !g_onChatInput || !gs) return false;
    g_gameSession = *(BYTE ***)(gs + 12);           // "mov eax, [G_GAME_SESSION]" – the operand is its address
    logf("game session pointer at 0x%08lX\n", (DWORD)g_gameSession);
    if (MH_CreateHook(input, (void *)&hookProcessInput, &g_origProcessInput) != MH_OK || MH_EnableHook(input) != MH_OK)
        return false;
    logf("in-game announcement active (ProcessInput 0x%08lX + worm render, OnChatInput 0x%08lX)\n", (DWORD)input, (DWORD)g_onChatInput);
    return true;
}

static std::string dllDir(HINSTANCE self) {
    char path[MAX_PATH] = "";
    GetModuleFileNameA(self, path, sizeof path);
    std::string p(path);
    size_t slash = p.find_last_of("\\/");
    return slash == std::string::npos ? "." : p.substr(0, slash);
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) {
        if (reason == DLL_PROCESS_DETACH && g_log) fclose(g_log);
        return TRUE;
    }
    std::string dir = dllDir(self), ini = dir + "\\wkMinimal.ini";
    if (!GetPrivateProfileIntA("General", "Enabled", 1, ini.c_str())) return TRUE;
    char logDir[MAX_PATH] = "";   // development: keep the log out of the game folder
    GetPrivateProfileStringA("General", "LogDir", dir.c_str(), logDir, sizeof logDir, ini.c_str());
    // development (LogDir set): one log per process – two test instances share the ini and LogDir
    bool devLog = GetPrivateProfileIntA("General", "LogPerProcess", 0, ini.c_str()) != 0;
    std::string logName = devLog ? "\\wkMinimal-" + std::to_string(GetCurrentProcessId()) + ".log" : "\\wkMinimal.log";
    g_log = fopen((std::string(logDir) + logName).c_str(), "w");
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

    HMODULE exe = GetModuleHandleA(nullptr);
    auto nt = (PIMAGE_NT_HEADERS)((BYTE *)exe + ((PIMAGE_DOS_HEADER)exe)->e_lfanew);
    g_base = (BYTE *)exe;
    g_size = nt->OptionalHeader.SizeOfImage;
    if (MH_Initialize() != MH_OK) { logf("MinHook init failed\n"); return TRUE; }
    if (!installAnnounce() || !installGameAnnounce()) {   // no announcement → no wkMinimal at all
        logf("lobby or game chat functions not found – wkMinimal stays OFF (it must be able to tell other players)\n");
        MH_DisableHook(MH_ALL_HOOKS);
        return TRUE;
    }
    {   char m[32]; GetPrivateProfileStringA("Worms", "Mode", "normal", m, sizeof m, ini.c_str());
        g_wormMode = !_stricmp(m, "hitbox");
        GetPrivateProfileStringA("Worms", "Colour", "team", buf, sizeof buf, ini.c_str());
        g_wormTeamColour = _stricmp(buf, "white") != 0;
        logf("wkMinimal – Worms=%s Colour=%s\n", m, buf); }
    if (!waveHook) g_waveSprite = 0xFFFFFFFF;   // stub only for hiding worm sprites
    if (waveHook || g_wormMode) install();
    if (waveHook && fill && g_minLayer == 0) fillFix();
    g_maxDetail = GetPrivateProfileIntA("Display", "MaxDetail", -1, ini.c_str());
    {   char m[32]; GetPrivateProfileStringA("Objects", "Mode", "normal", m, sizeof m, ini.c_str());
        g_objMode = !_stricmp(m, "hitbox");
        GetPrivateProfileStringA("Objects", "ObjectColour", "FF0000", buf, sizeof buf, ini.c_str());
        DWORD rgb = strtoul(buf, nullptr, 16); g_objRGB = (rgb >> 16 & 0xFF) | (rgb & 0xFF00) | (rgb & 0xFF) << 16;
        GetPrivateProfileStringA("Objects", "Layer", "20000", buf, sizeof buf, ini.c_str());
        g_objLayer = strtoul(buf, nullptr, 16);
        g_craterMode = GetPrivateProfileIntA("Objects", "Crater", 1, ini.c_str());
        logf("wkMinimal – Objects=%s ObjectColour=%06lX Layer=%lX Crater=%d\n", m, rgb, g_objLayer, g_craterMode); }
    g_research = GetPrivateProfileIntA("Research", "Objects", 0, ini.c_str());
    for (int &c : g_teamColour) c = -1;
    // worm hook: finds DDGame (land classes), resets per-match state (newMatch), research log
    if (!installResearch()) {   // always: the in-game announcement also runs from here – no hook, no wkMinimal
        logf("worm hook not found – wkMinimal stays OFF (it must be able to tell other players)\n");
        MH_DisableHook(MH_ALL_HOOKS);
        return TRUE;
    }
    if (g_waterMode || g_landMode || g_objMode || g_wormMode) installWaterRects();
    if (g_objMode) installObjects();
    if (g_wormMode) installDrawLocal();   // DrawRect also drives the land colour (once per frame)
    if (g_noBubbles || g_landMode || g_objMode || g_wormMode) installDither();   // sprite loaders give the display
    return TRUE;
}
