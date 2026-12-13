// wkCommon – mandatory lobby & in-game chat announcement for fairness-relevant WormKits
//
// FAIRNESS NOTE (please keep this note in forks and copies):
// Modules that reveal hidden information or replace/hide W:A's normal graphics use this helper
// to announce themselves openly in the game lobby ("greentext") and once in the in-game chat
// (which also records the line in replays). Please do not weaken, hide or bypass this behaviour.
//
// Pattern attribution:
//   - Lobby functions, OnChatInput: wkTerrainSync / wkRealTime (rm-rf-worms, WTFPL)
//   - ProcessInput, GameSession:    WormForge (re/Signatures.toml + offsets.rs, MIT)
#include "wk/announce.h"
#include "wk/hook.h"
#include "wk/log.h"
#include "wk/mem.h"
#include "wk/scan.h"

#include <cstdio>
#include <cstring>

namespace wk {

namespace {

typedef void(__fastcall *SendGreentext_t)(const char *msg, void *edx, void *screen, int a3, int a4);
typedef int(__stdcall *Ctor2_t)(int a1, int a2);
typedef int(__stdcall *Ctor4_t)(DWORD a1, unsigned a2, char a3, int a4);
typedef int(__stdcall *Ctor1_t)(DWORD a1);
typedef int(__stdcall *Display_t)(int chat, const char *msg);
typedef int(__fastcall *HostPacket_t)(DWORD self, DWORD edx, int slot, unsigned char *packet, size_t size);
typedef int(__stdcall *ChatDrain_t)(BYTE *runtime, int machine, void *queue);

AnnounceConfig g_cfg;

SendGreentext_t g_sendGreentext = nullptr;
const char *g_nick = nullptr;
Ctor2_t origHostScreen = nullptr, origClientScreen = nullptr;
Ctor4_t origHostEndScreen = nullptr;
Ctor1_t origClientEndScreen = nullptr;
Display_t origDisplay = nullptr;
HostPacket_t origHostPacket = nullptr;

DWORD g_lobby = 0;
bool g_announce = false;
DWORD g_seenSlots = 0;

BYTE *g_onChatInput = nullptr;
BYTE *g_chatDrain = nullptr;
BYTE **g_gameSession = nullptr;

void lobbyEntered(DWORD screen) {
    g_lobby = screen;
    g_announce = true;
    g_seenSlots = 0;
    if (g_cfg.onLobbyEntered) g_cfg.onLobbyEntered(screen, g_cfg.user);
}

int __stdcall hookHostScreen(int a1, int a2) {
    int r = origHostScreen(a1, a2);
    lobbyEntered(static_cast<DWORD>(a1));
    return r;
}

int __stdcall hookClientScreen(int a1, int a2) {
    int r = origClientScreen(a1, a2);
    lobbyEntered(static_cast<DWORD>(a1));
    return r;
}

int __stdcall hookHostEndScreen(DWORD a1, unsigned a2, char a3, int a4) {
    int r = origHostEndScreen(a1, a2, a3, a4);
    lobbyEntered(a1);
    return r;
}

int __stdcall hookClientEndScreen(DWORD a1) {
    int r = origClientEndScreen(a1);
    lobbyEntered(a1);
    return r;
}

int __fastcall hookHostPacket(DWORD self, DWORD edx, int slot, unsigned char *packet, size_t size) {
    if (slot >= 0 && slot < 32 && !(g_seenSlots & (1u << slot))) {
        g_seenSlots |= (1u << slot);
        g_announce = true;
    }
    return origHostPacket(self, edx, slot, packet, size);
}

int __stdcall hookDisplay(int chat, const char *msg) {
    int r = origDisplay(chat, msg);
    if (g_lobby && static_cast<DWORD>(chat) == g_lobby + 0x10318) {
        if (g_announce) {
            g_announce = false;
            char line[256] = "";
            const char *nick = (g_nick && readable(g_nick, 1) == 1 && *g_nick) ? g_nick : "Someone";
            bool ok = false;
            if (g_cfg.formatLobby)
                ok = g_cfg.formatLobby(line, sizeof line, nick, g_cfg.user);
            else if (g_cfg.lobbySuffix) {
                snprintf(line, sizeof line, "%s %s", nick, g_cfg.lobbySuffix);
                ok = true;
            }
            if (ok && line[0]) {
                logf("lobby: announced in room 0x%08lX\n", g_lobby);
                g_sendGreentext(line, nullptr, reinterpret_cast<void *>(g_lobby), 0, 0);
            }
        }
        if (g_cfg.onLobbyDisplay) g_cfg.onLobbyDisplay(g_lobby, g_cfg.user);
    }
    return r;
}

void announceTick(BYTE *runtime, const char *via, int minFrame) {
    if (!runtime || readable(runtime + 0x488, 4) < 4 || readable(runtime + 0x28, 4) < 4) return;
    void *queue = *reinterpret_cast<void **>(runtime + 0x28);
    BYTE *world = *reinterpret_cast<BYTE **>(runtime + 0x488);
    if (!world || readable(world, 0x7EF4) < 0x7EF4 || !queue) return;

    int frame = *reinterpret_cast<int *>(world + 0x5CC);
    if (g_cfg.onGameTick) g_cfg.onGameTick(runtime, world, frame, g_cfg.user);

    static BYTE *world0 = nullptr;
    static int lastFrame = 0;
    static bool done = false;
    if (world != world0 || frame < lastFrame) {
        bool subsequent = (world0 != nullptr);
        if (g_cfg.onGameStart) g_cfg.onGameStart(runtime, world, frame, subsequent, g_cfg.user);
        BYTE *before = world0;
        world0 = world;
        done = false;
        logf("game: started (frame %d, recorded frame %d; %s: world %p -> %p, last frame %d, via %s)\n", frame,
             *reinterpret_cast<int *>(world + 0x7EF0), subsequent ? "again" : "first", before, world, lastFrame, via);
    }
    lastFrame = frame;

    if (done || frame < minFrame) return;
    done = true;

    if (g_cfg.onBeforeGameAnnounce) g_cfg.onBeforeGameAnnounce(runtime, world, frame, g_cfg.user);

    if (*reinterpret_cast<int *>(world + 0x7EF0) < 0) {
        logf("game: replay playback – no announcement\n");
        return;
    }

    char text[284] = "";
    bool ok = false;
    if (g_cfg.formatGame)
        ok = g_cfg.formatGame(text, sizeof text, g_cfg.user);
    else if (g_cfg.gameText) {
        snprintf(text, sizeof text, "%s", g_cfg.gameText);
        ok = true;
    }
    if (!ok || !text[0]) return;

    // OnChatInput (3.8.1 0x52B730): EAX = text, ECX = runtime, stack = chat queue, ret 4.
    void *ring = queue;
    BYTE *rt = runtime;
    char *t = text;
    asm volatile("push %2\n\tcall *%3"
                 : "+a"(t), "+c"(rt)
                 : "r"(ring), "r"(g_onChatInput)
                 : "edx", "memory", "cc");

    // Offline with closed chat box (runtime+0x410 == 0): drain the chat queue ourselves like 0x52CAF0.
    bool offline = *reinterpret_cast<void **>(world + 0x1C) == nullptr;
    bool chatOpen = *reinterpret_cast<int *>(runtime + 0x410) != 0;
    int pending = readable(static_cast<BYTE *>(queue) + 0x18, 4) >= 4
                      ? *reinterpret_cast<int *>(static_cast<BYTE *>(queue) + 0x18)
                      : 0;
    if (offline && !chatOpen && pending && g_chatDrain) {
        BYTE *info = *reinterpret_cast<BYTE **>(world + 0x24);
        int me = (info && readable(info + 0xD9DC, 1)) ? *reinterpret_cast<signed char *>(info + 0xD9DC) : 0;
        reinterpret_cast<ChatDrain_t>(g_chatDrain)(runtime, me, queue);
        logf("game: chat box closed, offline – drained the chat queue (%d line(s)) like the game does\n", pending);
    }
    logf("game: announced in game chat (frame %d, trigger %s, via OnChatInput)\n", frame, via);
}

bool installLobbyAnnounce() {
    struct Pat {
        const char *name;
        const char *pat;
        const char *mask;
        BYTE *at;
    };
    Pat p[] = {
        {"LobbySendGreentext",
         "\x6A\xFF\x68\x00\x00\x00\x00\x64\xA1\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x51\x56\x57\x8B\xF1\x68\x00\x00\x00\x00\x8D\x4C\x24\x0C\xE8\x00\x00\x00\x00\x80\x7C\x24\x00\x00",
         "???????xx????xxxx????xxxxxx????xxxxx????xxx??", nullptr},
        {"LobbyDisplayMessage",
         "\x55\x8B\xEC\x83\xE4\xF8\x64\xA1\x00\x00\x00\x00\x6A\xFF\x68\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x83\xEC\x30\x53\x56\x57\xE8\x00\x00\x00\x00\x33\xC9\x85\xC0\x0F\x95\xC1\x85\xC9\x75\x0A\x68\x00\x00\x00\x00\xE8\x00\x00\x00\x00",
         "??????xx????xxx????xxxx????xxxxxxx????xxxxxxxxxxxx????x????", nullptr},
        {"LobbyHostScreen",
         "\x6A\xFF\x68\x00\x00\x00\x00\x64\xA1\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x83\xEC\x5C\x53\x8B\x5C\x24\x74\x55\x8B\x6C\x24\x74\x57\x8D\xBD\x00\x00\x00\x00\x57\x53\x68\x00\x00\x00\x00",
         "???????xx????xxxx????xxxxxxxxxxxxxxxx????xxx????", nullptr},
        {"LobbyHostEndScreen",
         "\x64\xA1\x00\x00\x00\x00\x6A\xFF\x68\x00\x00\x00\x00\x50\x8B\x44\x24\x14\x64\x89\x25\x00\x00\x00\x00\x53\x8B\x5C\x24\x1C\x56\x57\x8B\x7C\x24\x1C\x53\x50\x57\xE8\x00\x00\x00\x00\x6A\x01\x8D\x8F\x00\x00\x00\x00\xC7\x44\x24\x00\x00\x00\x00\x00\x51",
         "??????xxx????xxxxxxxx????xxxxxxxxxxxxxxx????xxxx????xxx?????x", nullptr},
        {"LobbyClientScreen",
         "\x6A\xFF\x68\x00\x00\x00\x00\x64\xA1\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x83\xEC\x5C\x53\x8B\x5C\x24\x74\x55\x8B\x6C\x24\x74\x56\x57\x53\x55\xB9\x00\x00\x00\x00",
         "???????xx????xxxx????xxxxxxxxxxxxxxxxxx????", nullptr},
        {"LobbyClientEndScreen",
         "\x64\xA1\x00\x00\x00\x00\x6A\xFF\x68\x00\x00\x00\x00\x50\x64\x89\x25\x00\x00\x00\x00\x53\x56\x57\x8B\x7C\x24\x1C\x6A\x01\x57\xB9\x00\x00\x00\x00\xE8\x00\x00\x00\x00\x8D\x87\x00\x00\x00\x00\x50\x33\xDB\x68\x00\x00\x00\x00\x53",
         "??????xxx????xxxx????xxxxxxxxxxx????x????xx????xxxx????x", nullptr},
        {"HostLobbyPacket",
         "\x83\xEC\x10\x8B\x44\x24\x1C\x83\xF8\x02\x53\x8B\xD9\x89\x5C\x24\x04\x0F\x82\x00\x00\x00\x00\x55\x8B\x6C\x24\x20\x0F\xB7\x4D\x00\x85\xC9\x56\x57\x0F\x84\x00\x00\x00\x00\x83\xF9\x10\x0F\x84\x00\x00\x00\x00\x83\xF9\x1A\x74\x18",
         "???????xxxxxxxxxxxx????xxxxxxxxxxxxxxx????xxxxx????xxxxx", nullptr},
    };
    for (auto &x : p)
        if (!(x.at = scanPatternPtr(x.name, x.pat, x.mask))) return false;

    g_sendGreentext = reinterpret_cast<SendGreentext_t>(p[0].at);
    g_nick = (readable(p[0].at + 0x4D, 4) == 4) ? *reinterpret_cast<const char *const *>(p[0].at + 0x4D) : nullptr;

    if (!createEnableHook("LobbyDisplayMessage", p[1].at, reinterpret_cast<void *>(&hookDisplay),
                          reinterpret_cast<void **>(&origDisplay))) return false;
    if (!createEnableHook("LobbyHostScreen", p[2].at, reinterpret_cast<void *>(&hookHostScreen),
                          reinterpret_cast<void **>(&origHostScreen))) return false;
    if (!createEnableHook("LobbyHostEndScreen", p[3].at, reinterpret_cast<void *>(&hookHostEndScreen),
                          reinterpret_cast<void **>(&origHostEndScreen))) return false;
    if (!createEnableHook("LobbyClientScreen", p[4].at, reinterpret_cast<void *>(&hookClientScreen),
                          reinterpret_cast<void **>(&origClientScreen))) return false;
    if (!createEnableHook("LobbyClientEndScreen", p[5].at, reinterpret_cast<void *>(&hookClientEndScreen),
                          reinterpret_cast<void **>(&origClientEndScreen))) return false;
    if (!createEnableHook("HostLobbyPacket", p[6].at, reinterpret_cast<void *>(&hookHostPacket),
                          reinterpret_cast<void **>(&origHostPacket))) return false;
    logf("lobby announcement active\n");
    return true;
}

}  // namespace

extern "C" void __cdecl wkCommon_onProcessInput(BYTE *runtime) {
    announceTick(runtime, "ProcessInput", 50);
}

extern "C" void wkCommon_hookProcessInput();
extern "C" void *wkCommon_origProcessInput;
void *wkCommon_origProcessInput = nullptr;
asm(R"(
.intel_syntax noprefix
.globl _wkCommon_hookProcessInput
_wkCommon_hookProcessInput:
    pushfd
    pushad
    push eax
    call _wkCommon_onProcessInput
    add  esp, 4
    popad
    popfd
    jmp  dword ptr [_wkCommon_origProcessInput]
.att_syntax
)");

static bool installGameAnnounce() {
    BYTE *input = scanPatternPtr(
        "ProcessInput",
        "\x00\x00\x00\x00\x00\x00\x53\x56\x8B\xF0\x33\xDB\x39\x9E\x70\x02\x00\x00\x74\x00\x38\x9E\x90\x04\x00\x00\x75\x00\x8B\x86\x64\x02",
        "??????xxxxxxxxxxxxx?xxxxxxx?xxxx");
    BYTE *gs = scanPatternPtr(
        "GameSession",
        "\x75\x49\x80\x3D\x00\x00\x00\x00\x00\x74\x29\xA1\x00\x00\x00\x00\x85\xC0\x74\x0A\x83\x78\x2C\x00\x75\x04\x33\xC0\xEB\x05\xB8\x01\x00\x00\x00\x33\xC9\x85\xC0\x0F",
        "xxxx????xxxx????xxxxxxxxxxxxxxxxxxxxxxxx");
    g_onChatInput = scanPatternPtr(
        "OnChatInput",
        "\x81\xEC\x00\x00\x00\x00\x55\x56\x57\x8B\xF8\x8A\x07\x84\xC0\x8B\xF1\x0F\x84\x00\x00\x00\x00\x3C\x2F\x0F\x85\x00\x00\x00\x00\x8D\x44\x24\x40",
        "??????xxxxxxxxxxxxx????xxxx????xxxx");
    g_chatDrain = scanPatternPtr(
        "ChatDrain",
        "\x81\xEC\x10\x04\x00\x00\x53\x8B\x9C\x24\x20\x04\x00\x00\x55\x33\xED\x39\x6B\x18\x56\x57\x75\x12",
        "xxxxxxxxxxxxxxxxxxxxxxxx");
    if (!input || !g_onChatInput || !gs || !g_chatDrain) return false;

    g_gameSession = *reinterpret_cast<BYTE ***>(gs + 12);
    logf("game session pointer at 0x%08lX\n", reinterpret_cast<DWORD>(g_gameSession));
    if (!createEnableHook("ProcessInput", input, reinterpret_cast<void *>(&wkCommon_hookProcessInput),
                          &wkCommon_origProcessInput))
        return false;
    logf("in-game announcement active (ProcessInput 0x%08lX + worm render, OnChatInput 0x%08lX)\n",
         reinterpret_cast<DWORD>(input), reinterpret_cast<DWORD>(g_onChatInput));
    return true;
}

bool installAnnounce(const AnnounceConfig &cfg) {
    g_cfg = cfg;
    return installLobbyAnnounce() && installGameAnnounce();
}

void announceRenderTick() {
    if (!g_gameSession || readable(g_gameSession, 4) < 4) return;
    BYTE *session = *g_gameSession;
    if (!session || readable(session + 0xA0, 4) < 4) return;
    announceTick(*reinterpret_cast<BYTE **>(session + 0xA0), "worm render", 150);
}

DWORD announceLobbyScreen() { return g_lobby; }

void announceLobbyPrint(const char *moduleName, const char *msg) {
    logf("lobby: %s\n", msg);
    if (!origDisplay || !g_lobby) return;
    char line[300];
    snprintf(line, sizeof line, "SYS:%s:ALL:%s: %s", moduleName, moduleName, msg);
    origDisplay(static_cast<int>(g_lobby + 0x10318), line);
}

const char *announceNick() {
    return (g_nick && readable(g_nick, 1) == 1 && *g_nick) ? g_nick : nullptr;
}

}  // namespace wk
