// wkCommon – mandatory lobby & in-game chat announcement for fairness-relevant WormKits
#pragma once
#include <windows.h>
#include <cstddef>

namespace wk {

// Configuration for lobby + in-game chat announcement.
// Modules that reveal hidden information or alter visuals should refuse to run if installAnnounce()
// returns false (meaning the lobby/chat functions could not be hooked).
struct AnnounceConfig {
    const char *moduleName = "WormKit";

    // Lobby greentext: if `formatLobby` is set, it fills `buf` (including nick);
    // otherwise "<nick> <lobbySuffix>" is sent.
    const char *lobbySuffix = nullptr;
    bool (*formatLobby)(char *buf, size_t cap, const char *nick, void *user) = nullptr;

    // In-game chat: if `formatGame` is set, it fills `buf`; otherwise `gameText` is sent.
    const char *gameText = nullptr;
    bool (*formatGame)(char *buf, size_t cap, void *user) = nullptr;

    // Optional lifecycle callbacks (all may be nullptr).
    void (*onLobbyEntered)(DWORD screen, void *user) = nullptr;
    void (*onLobbyDisplay)(DWORD screen, void *user) = nullptr;
    void (*onGameTick)(BYTE *runtime, BYTE *world, int frame, void *user) = nullptr;
    void (*onGameStart)(BYTE *runtime, BYTE *world, int frame, bool subsequent, void *user) = nullptr;
    void (*onBeforeGameAnnounce)(BYTE *runtime, BYTE *world, int frame, void *user) = nullptr;

    void *user = nullptr;
};

// Installs both the lobby announcement hooks and the in-game announcement hooks
// (ProcessInput + OnChatInput + offline ChatDrain + GameSession fallback).
// Returns false if any required game function could not be found or hooked.
bool installAnnounce(const AnnounceConfig &cfg);

// Fallback trigger for clients not on turn (ProcessInput only runs on the machine on turn):
// call once per worm render frame from the module's worm render hook.
void announceRenderTick();

// Returns the current lobby screen address (0 if none entered yet) and prints a local SYS line
// into the lobby chat window via the hooked LobbyDisplayMessage.
DWORD announceLobbyScreen();
void announceLobbyPrint(const char *moduleName, const char *msg);
const char *announceNick();

}  // namespace wk
