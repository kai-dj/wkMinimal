// wkCommon – byte pattern scanning in the loaded WA.exe PE image
#pragma once
#include <windows.h>
#include <cstddef>

namespace wk {

// Returns the base pointer and size of the main executable image in memory.
bool peImageRange(const BYTE *&base, DWORD &size);

// Searches the main module (or starting from `from` if non-null) for `pattern`.
// `mask`: 'x' = byte must match, '?' = wildcard. Logs address or NOT FOUND.
BYTE *scanPatternPtr(const char *name, const void *pattern, const char *mask, const BYTE *from = nullptr);

// Same as scanPatternPtr starting at image base, returning DWORD (0 on failure).
DWORD scanPattern(const char *name, const void *pattern, const char *mask);

// Searches the whole main module and succeeds only if there is exactly 1 match.
// `mask` may be nullptr (all `len` bytes must match).
DWORD scanPatternUnique(const char *name, const void *pattern, size_t len, const char *mask = nullptr);

}  // namespace wk
