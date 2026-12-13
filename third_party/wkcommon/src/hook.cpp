// wkCommon – MinHook convenience wrapper
#include "wk/hook.h"
#include "wk/log.h"
#include "MinHook.h"

namespace wk {

bool createEnableHook(const char *name, void *target, void *detour, void **original) {
    if (!target) return false;
    if (MH_CreateHook(target, detour, original) == MH_OK && MH_EnableHook(target) == MH_OK) {
        logf("hook %-26s active (0x%08lX)\n", name, reinterpret_cast<DWORD>(target));
        return true;
    }
    logf("hook %-26s FAILED (0x%08lX)\n", name, reinterpret_cast<DWORD>(target));
    return false;
}

bool createEnableHook(const char *name, DWORD target, void *detour, void **original) {
    return createEnableHook(name, reinterpret_cast<void *>(target), detour, original);
}

}  // namespace wk
