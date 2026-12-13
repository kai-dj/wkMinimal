// wkCommon – MinHook convenience wrapper
#pragma once
#include <windows.h>

namespace wk {

// Creates and enables a MinHook detour at `target`, logging success or failure.
bool createEnableHook(const char *name, void *target, void *detour, void **original);
bool createEnableHook(const char *name, DWORD target, void *detour, void **original);

}  // namespace wk
