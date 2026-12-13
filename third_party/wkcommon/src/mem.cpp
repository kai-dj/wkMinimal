// wkCommon – safe memory inspection helpers
#include "wk/mem.h"

namespace wk {

size_t readable(const void *p, size_t limit) {
    if (!p || !limit) return 0;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return 0;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return 0;
    size_t left = static_cast<const BYTE *>(mbi.BaseAddress) + mbi.RegionSize - static_cast<const BYTE *>(p);
    return left < limit ? left : limit;
}

}  // namespace wk
