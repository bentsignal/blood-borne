// The original's changed pages (memory_tracker.h, region_manager.h) and sets of ranges, for gpu_tests/dirty.blood. The
// classes have names of their own here, so that the library's stay apart.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>
#include "core/emulator_settings.h"
#include "bbport_toggles.h"
#include "video_core/renderer_vulkan/vk_common.h"
#define PageManager DirtyPageManager
#define RegionManager DirtyRegionManager
#define MemoryTracker DirtyMemoryTracker
#define EmulatorSettings dirty_settings
#define private public // the tests compare what is inside
static struct { u32 mode = 1; u32 GetReadbacksMode() { return mode; } } dirty_settings;
#include "video_core/page_manager.h"
#include "video_core/buffer_cache/memory_tracker.h"
#include "video_core/buffer_cache/range_set.h"
#include "common/interval_set.h"
#undef private
#define REF extern "C" __declspec(dllexport)
using namespace VideoCore;

// What the watchers were told, as one number for each side.
struct DirtyLog { u64 calls, sum; };
REF void ref_dirty_watch(DirtyLog *log, u64 base, const u64 *mask, u32 track, u32 read) {
    u64 sum = log->sum ^ base ^ track ^ (read << 1);
    for (int i = 0; i < 16; ++i) sum = (sum ^ mask[i]) * 0x9E3779B97F4A7C15ull, sum ^= sum >> 31;
    log->sum = sum; ++log->calls;
}
template <bool track, bool is_read>
void DirtyPageManager::UpdatePageWatchersForRegion(VAddr base, RegionBits &mask) const {
    ref_dirty_watch(reinterpret_cast<DirtyLog *>(const_cast<DirtyPageManager *>(this)), base, reinterpret_cast<u64 *>(&mask), track, is_read);
}
REF DirtyMemoryTracker *ref_dirty_new(DirtyLog *log) { return new DirtyMemoryTracker(*reinterpret_cast<DirtyPageManager *>(log)); }
REF u64 *ref_dirty_toggles() { return &runtime_disabled_optimizations; }
REF void ref_dirty_readbacks(u32 mode) { dirty_settings.mode = mode; }
REF void ref_dirty_counters(u64 *out) { out[0] = BbStats::tracker_faults; out[1] = BbStats::hot_pages; }
REF const u64 *ref_dirty_state(DirtyMemoryTracker *t, u64 i) { return t->top_tier[i] ? reinterpret_cast<u64 *>(&t->top_tier[i]->cpu) : nullptr; }

REF u64 ref_dirty_op(DirtyMemoryTracker *t, u64 what, u64 at, u64 size, u64 *out) {
    u64 n = 0;
    const auto add = [&](u64 address, u64 bytes) { out[n++] = address; out[n++] = bytes; };
    // As a readback does.
    const auto flush = [&] { ++n; t->UnmarkRegionAsGpuModified(at & ~0xffffull, 0x20000); t->MarkRegionAsCpuModified(at, size); };
    switch (what) {
    case 0: return t->IsRegionCpuModified(at, size);
    case 1: return t->IsRegionGpuModified(at, size);
    case 2: t->MarkRegionAsCpuModified(at, size); break;
    case 3: t->UnmarkRegionAsGpuModified(at, size); break;
    case 4: t->InvalidateRegion(at, size, flush); break;
    case 5: t->InvalidateWriteFault(at, size, 256 * 1024, flush); break;
    case 6: t->ExtendWriteFault(at, size); break;
    case 7: t->ForEachUploadRange(at, size, false, add, [] {}); break;
    case 8: t->ForEachUploadRange(at, size, true, add, [] {}); break;
    case 9: t->ForEachDownloadRange<false>(at, size, add); break;
    }
    return n;
}
// `n` times over 1024 addresses and sizes.
REF u64 ref_dirty_run(DirtyMemoryTracker *t, u64 what, const u64 *ranges, u64 n) {
    u64 sum = 0;
    for (u64 i = 0; i < n; ++i) {
        const u64 at = ranges[(i & 1023) * 2], size = ranges[(i & 1023) * 2 + 1];
        switch (what) {
        case 1: sum += t->IsRegionGpuModified(at, size); break;
        case 5: t->InvalidateWriteFault(at, 8, 256 * 1024, [] {}); break;
        case 7: t->ForEachUploadRange(at, size, false, [&](u64, u64 bytes) { sum += bytes; }, [] {}); break;
        case 8: t->ForEachUploadRange(at, size, true, [&](u64, u64 bytes) { sum += bytes; }, [] {}); break;
        }
    }
    return sum;
}

struct RangesBacking : Interval {
    u64 memory, offset;
    constexpr bool CanMergeWith(const RangesBacking &other) const noexcept { return memory == other.memory && offset + (end - start) == other.offset; }
    constexpr RangesBacking SubRange(u64 a, u64 b) const noexcept { return {{a, b}, memory, offset + (a - start)}; }
};
struct Ranges3 { RangeSet set; RangeMap<u64> map; IntervalList<RangesBacking> list; };
REF Ranges3 *ref_ranges_new() { return new Ranges3; }
static u64 RangesOp(Ranges3 &r, u64 what, u64 start, u64 end, u64 value, u64 offset) {
    switch (what) {
    case 0: r.set.Add(start, end - start); break;
    case 1: r.set.Subtract(start, end - start); break;
    case 2: return r.set.Intersects(start, end - start);
    case 3: r.map.Subtract(start, end - start); r.map.Add(start, end - start, value); break;
    case 4: r.map.Subtract(start, end - start); break;
    case 5: r.list.Add({{start, end}, value, offset}); break;
    case 6: r.list.Subtract(start, end); break;
    }
    return 0;
}
REF u64 ref_ranges_op(Ranges3 *r, const u64 *op) { return RangesOp(*r, op[0], op[1], op[2], op[3], op[4]); }
REF u64 ref_ranges_run(Ranges3 *r, const u64 *ops, u64 n) { u64 sum = 0; for (u64 i = 0; i < n; ++i, ops += 5) sum += RangesOp(*r, ops[0], ops[1], ops[2], ops[3], ops[4]); return sum; }
REF u64 ref_ranges_dump(Ranges3 *r, u64 which, u64 *out) {
    u64 n = 0;
    const auto put = [&](u64 a, u64 b, u64 c, u64 d) { out[n * 4] = a; out[n * 4 + 1] = b; out[n * 4 + 2] = c; out[n * 4 + 3] = d; ++n; };
    if (which == 0) r->set.ForEach([&](u64 a, u64 b) { put(a, b, 0, a); });
    if (which == 1) r->map.ForEach([&](u64 a, u64 b, u64 v) { put(a, b, v, a); });
    if (which == 2) for (const auto &e : r->list) put(e.start, e.end, e.memory, e.offset);
    return n;
}
REF void ref_dirty_env(const char *name, const char *value) { _putenv_s(name, value); }
