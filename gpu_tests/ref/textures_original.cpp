// The original's texture cache for gpu_tests/textures.blood.
#define SIDE(name) tex_original_##name
#include "textures.h"
#include "video_core/texture_cache/texture_cache.cpp"
#define METAS(cache) (cache).surface_metas.size()
#include "textures_steps.h"

// The images on a page and those by use, in their order: up to `most` numbers. Returns how many.
REF u32 tex_original_page(u64 page, u32 *out, u32 most) {
    const auto *ids = cache->page_table.find(page);
    if (!ids) return 0;
    for (u32 i = 0; i < std::min<u32>(most, u32(ids->size())); ++i) out[i] = (*ids)[i].index;
    return u32(ids->size());
}
REF u32 tex_original_by_use(u32 *out, u32 most) {
    u32 n = 0;
    cache->lru_cache.ForEachItemBelow(~0ull >> 1, [&](ImageId id) { if (n < most) out[n] = id.index; ++n; });
    return n;
}
// The lists by themselves: 0 empties, 1 inserts `a`, 2 touches item `a`, 3 frees it, 4 gives the order up to tick.
REF u32 tex_original_lru(u32 what, u64 a, u64 tick, u64 *out) {
    static std::unique_ptr<Common::LeastRecentlyUsedCache<u64, u64>> lru;
    u32 n = 0;
    switch (what) {
    case 0: lru = std::make_unique<Common::LeastRecentlyUsedCache<u64, u64>>(); break;
    case 1: return u32(lru->Insert(a, tick));
    case 2: lru->Touch(a, tick); break;
    case 3: lru->Free(a); break;
    case 4: lru->ForEachItemBelow(tick, [&](u64 object) { out[n++] = object; }); break;
    }
    return n;
}
