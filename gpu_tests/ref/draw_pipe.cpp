// The draw pipe's, the bind helper's and the constants' ring's doors for gpu_tests/draw_pipe.blood. `blood`: whether
// their thread runs Blood's loop.
#include "../glue/draw_threads.h"
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#define private public
#include "video_core/renderer_vulkan/vk_constant_ring.h"
#undef private
#define REF extern "C" __declspec(dllexport)
using namespace Vulkan;

struct Seen { std::atomic<u64> sum, packets; u32 slow; };
static u64 mix(u64 h, u64 v) { return (h ^ v) * 0x100000001b3ull + 7; }
static void see(void *context, const u8 *packet, u32 size) {
    auto &s = *static_cast<Seen *>(context);
    u64 h = mix(s.sum.load(std::memory_order_relaxed), size);
    for (u32 i = 0; i + 8 <= size; i += 8) h = mix(h, *reinterpret_cast<const u64 *>(packet + i));
    if (!DrawPipe::OnStageB()) h = 0;
    s.sum.store(h, std::memory_order_relaxed);
    const u64 n = s.packets.fetch_add(1, std::memory_order_relaxed);
    if (s.slow) for (u64 i = n * 2654435761u % s.slow; i; --i) __builtin_ia32_pause();
}
REF Seen *ref_seen(u32 slow) { return new Seen{0, 0, slow}; }
REF u64 ref_seen_sum(Seen *s) { return s->sum + s->packets; }
REF DrawPipe *ref_pipe_new(Seen *s, u32 blood) { return blood ? NewDrawPipe(see, s).release() : new DrawPipe(see, s); }
REF void ref_pipe_delete(DrawPipe *p) { delete p; }
static void pause_us(u32 us) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(us);
    while (std::chrono::steady_clock::now() < until) __builtin_ia32_pause();
}
REF void ref_pause(u32 us) { pause_us(us); }
struct PipeRand { u64 x; u32 operator()() { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return u32(x >> 32); } };
// Stage A: `n` random packets, with pauses and drains. gpu_tests/draw_pipe.blood has the same. Returns ns.
REF u64 ref_pipe_feed(DrawPipe *p, u64 seed, u32 n, u32 most, u32 pauses) {
    PipeRand r{seed | 1};
    const auto start = std::chrono::steady_clock::now();
    for (u32 i = 0; i < n; ++i) {
        const u32 words = r() % most, spare = r() % 5;
        u64 *at = reinterpret_cast<u64 *>(p->Begin((words + spare) * 8));
        for (u32 k = 0; k < words; ++k) at[k] = k * seed + i;
        p->Commit(words * 8);
        const u32 what = r() % 64;
        if (what < pauses) pause_us(r() % 40);
        if (what == 63) p->Drain(r() % 300);
    }
    p->Drain();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
}
// Packets and drains agree with the lists by reason.
REF u64 ref_pipe_counts(const DrawPipe *p) {
    u64 n = p->packets * 1000003;
    for (auto x : p->drains_by_reason) n += x;
    return n - p->drains + (p->Idle() ? 0 : 1);
}

static void helper_task(void *context) { *static_cast<u64 *>(context) += BindHelper::OnHelper() ? 1 : 1000; }
REF void *ref_helper_task() { return (void *)helper_task; }
REF BindHelper *ref_helper_new(u32 blood) {
    if (!blood) return new BindHelper(true);
    auto *h = new BindHelper(false);
    StartBindHelper(*h);
    return h;
}
REF void ref_helper_delete(BindHelper *h) { delete h; }
// Each round one task, waited for. Returns the rounds that went wrong.
REF u64 ref_helper_run(BindHelper *h, u64 seed, u32 n, u32 pauses) {
    PipeRand r{seed | 1};
    u64 count = 0, bad = 0;
    for (u32 i = 0; i < n; ++i) {
        h->Fork(helper_task, &count);
        if (r() % 64 < pauses) pause_us(r() % 160);
        h->Join();
        if (count != i + 1) ++bad;
        if (r() % 64 < pauses) pause_us(r() % 160);
    }
    return bad;
}

// A ring without its Vulkan buffer.
REF ConstantRing *ref_ring_new(Scheduler *s) {
    auto *r = static_cast<ConstantRing *>(_aligned_malloc(sizeof(ConstantRing), 64));
    std::memset((void *)r, 0, sizeof(*r));
    *reinterpret_cast<Scheduler **>(r) = s;
    return r;
}
REF u64 ref_ring_allocate(ConstantRing *r, u64 size, u64 align) { const auto at = r->Allocate(size, align); return at ? *at : ~0ull; }
REF void ref_ring_stamp(ConstantRing *r, u64 end) { r->Stamp(end); }
REF u64 ref_ring_position(ConstantRing *r) { return r->Position(); }
