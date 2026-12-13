// wkCommon – byte pattern scanning in the loaded WA.exe PE image
#include "wk/scan.h"
#include "wk/log.h"

#include <cstring>

namespace wk {

bool peImageRange(const BYTE *&base, DWORD &size) {
    HMODULE mod = GetModuleHandleA(nullptr);
    if (!mod) return false;
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(mod);
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(reinterpret_cast<const BYTE *>(mod) + dos->e_lfanew);
    base = reinterpret_cast<const BYTE *>(mod);
    size = nt->OptionalHeader.SizeOfImage;
    return true;
}

BYTE *scanPatternPtr(const char *name, const void *pattern, const char *mask, const BYTE *from) {
    const BYTE *base = nullptr;
    DWORD size = 0;
    if (!peImageRange(base, size) || !pattern || !mask) return nullptr;

    const auto *pat = static_cast<const BYTE *>(pattern);
    size_t n = strlen(mask);
    const BYTE *start = from ? from : base;
    if (start < base || start >= base + size) return nullptr;

    for (const BYTE *p = start; p + n < base + size; p++) {
        size_t k = 0;
        while (k < n && (mask[k] == '?' || p[k] == pat[k])) k++;
        if (k == n) {
            logf("pattern %-22s found at 0x%08lX\n", name, reinterpret_cast<DWORD>(p));
            return const_cast<BYTE *>(p);
        }
    }
    logf("pattern %-22s NOT FOUND\n", name);
    return nullptr;
}

DWORD scanPattern(const char *name, const void *pattern, const char *mask) {
    return reinterpret_cast<DWORD>(scanPatternPtr(name, pattern, mask, nullptr));
}

DWORD scanPatternUnique(const char *name, const void *pattern, size_t len, const char *mask) {
    const BYTE *base = nullptr;
    DWORD size = 0;
    if (!peImageRange(base, size) || !pattern || len == 0) return 0;

    const auto *pat = static_cast<const BYTE *>(pattern);
    DWORD found = 0;
    int hits = 0;
    for (DWORD i = 0; i + len < size; i++) {
        size_t k = 0;
        while (k < len && ((mask && mask[k] == '?') || base[i + k] == pat[k])) k++;
        if (k == len && !hits++) found = reinterpret_cast<DWORD>(base + i);
    }
    if (hits != 1) {
        logf("%s pattern: %d matches – unknown game version\n", name, hits);
        return 0;
    }
    return found;
}

}  // namespace wk
