// wkCommon – safe memory inspection helpers
#pragma once
#include <windows.h>
#include <cstddef>

namespace wk {

// Returns the number of committed, readable bytes starting at `p` (capped at `limit`).
size_t readable(const void *p, size_t limit);

}  // namespace wk
