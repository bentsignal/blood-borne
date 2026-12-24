// What both schedulers are asked to do, compiled once for each: the same random calls of the class's public
// functions, C++'s inline ones among them.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <sstream>
#include <thread>
#include "bbport_toggles.h"
#include "video_core/renderer_vulkan/vk_common.h"
#define private public
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#undef private
#include "video_core/renderer_vulkan/vk_instance.h"
void mock_say(const char *format, ...);
void mock_note(const char *format, ...);
using namespace Vulkan;
static void commit(Scheduler &s, u32 can);

namespace {
struct Rand {
    u64 x;
    u32 operator()() { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return u32(x >> 32); }
    u32 operator()(u32 n) { return (*this)() % n; }
    float f() { static const float v[] = {0.f, 1.f, -0.f, 0.5f, 1e9f, NAN, -3.25f}; return v[(*this)(7)]; }
};
void set_state(DynamicState &d, Rand &r) {
    for (u32 k = r(6); k; --k) switch (r(22)) {
    case 0: { Viewports v; for (u32 i = r(4) ? r(4) : r(17); i; --i) { const float a = r.f(), b = r.f(), c = r.f(), e = r.f(); v.push_back({a, b, c, e, 0.f, 1.f}); } d.SetViewports(v); break; }
    case 1: { Scissors v; for (u32 i = r(4) ? r(4) : r(17); i; --i) { const u32 a = r(3), b = r(2), c = r(3), e = r(4); v.push_back({{s32(a), s32(b) - 1}, {c, e}}); } d.SetScissors(v); break; }
    case 2: d.SetDepthTestEnabled(r(2)); break;
    case 3: d.SetDepthWriteEnabled(r(2)); break;
    case 4: d.SetDepthCompareOp(vk::CompareOp(r(8))); break;
    case 5: d.SetDepthBoundsTestEnabled(r(2)); break;
    case 6: { const float a = r.f(), b = r.f(); d.SetDepthBounds(a, b); break; }
    case 7: d.SetDepthBiasEnabled(r(2)); break;
    case 8: { const float a = r.f(), b = r.f(), c = r.f(); d.SetDepthBias(a, b, c); break; }
    case 9: d.SetStencilTestEnabled(r(3)); break;
    case 10: {
        const auto one = [&] { StencilOps o; o.fail_op = vk::StencilOp(r(2)); o.pass_op = vk::StencilOp(r(2)); o.depth_fail_op = vk::StencilOp(r(2)); o.compare_op = vk::CompareOp(r(2)); return o; };
        const auto a = one(), b = r(2) ? a : one();
        d.SetStencilOps(a, b);
        break;
    }
    case 11: { const u32 a = r(3), b = r(3); d.SetStencilReferences(a, b); break; }
    case 12: { const u32 a = r(3), b = r(3); d.SetStencilWriteMasks(a, b); break; }
    case 13: { const u32 a = r(3), b = r(3); d.SetStencilCompareMasks(a, b); break; }
    case 14: d.SetPrimitiveRestartEnabled(r(2)); break;
    case 15: d.SetCullMode(vk::CullModeFlags(VkCullModeFlags(r(4)))); break;
    case 16: d.SetFrontFace(vk::FrontFace(r(2))); break;
    case 17: { std::array<float, 4> c; for (auto &x : c) x = r(3) ? 1.f : r.f(); d.SetBlendConstants(c); break; }
    case 18: d.SetRasterizerDiscardEnabled(r(2)); break;
    case 19: { ColorWriteMasks m; for (auto &x : m) x = vk::ColorComponentFlags(VkColorComponentFlags(r(2) * 15)); d.SetColorWriteMasks(m); break; }
    case 20: d.SetLineWidth(r.f()); break;
    case 21: d.SetAttachmentFeedbackLoopEnabled(r(2)); break;
    }
}
RenderState make_state(u32 which) {
    Rand r{which * 77777ull + 5};
    for (u32 i = 0; i < 9; ++i) r();
    RenderState s;
    std::memset((void *)&s, 0, sizeof(s));
    s.width = u16(r()); s.height = u16(r()); s.num_layers = u16(r(5)); s.num_color_attachments = u16(r(9));
    for (u32 i = 0; i < s.num_color_attachments; ++i) {
        auto &c = s.color_attachments[i];
        c.image_view = vk::ImageView(VkImageView(u64(r())));
        c.image_layout = vk::ImageLayout(r(5));
        for (auto &x : c.clear_value) x = r();
        c.is_clear = r(2) ? r(3) : 0;
    }
    auto &d = s.depth_stencil_attachment;
    d.image_view = vk::ImageView(VkImageView(u64(r())));
    d.image_layout = vk::ImageLayout(r(5));
    d.clear_value[0] = r(); d.clear_value[1] = r();
    d.has_depth = r(2); d.depth_clear = r(2); d.has_stencil = r(2); d.stencil_clear = r(2);
    return s;
}
u8 memory[1 << 16];
void copy_item(const BbCopy::Item &i) { std::memcpy((void *)i.destination, (const void *)i.source, i.size); }
std::atomic<s64> alive; // what recorded closures hold
struct Held {
    u32 v;
    explicit Held(u32 v) : v{v} { ++alive; }
    ~Held() { --alive; }
};
} // namespace

REF Scheduler *SIDE(sched_new)(const Instance *instance, u32 threaded, u64 queue) {
    // Zeros first: the bits after the dynamic state's flags are nobody's, but AnyDirty() compares them.
    return new (std::calloc(1, sizeof(Scheduler))) Scheduler(*instance, threaded, vk::Queue(VkQueue(queue)));
}
REF void SIDE(sched_delete)(Scheduler *s) {
    s->~Scheduler();
    std::free(s);
    mock_say("closures left %lld\n", (long long)alive.load());
}
// `toggles`: the other library's switched off optimizations.
REF void SIDE(sched_script)(Scheduler *sp, u64 seed, u32 steps, u64 *toggles) {
    Scheduler &s = *sp;
    Rand r{seed * 0x9e3779b97f4a7c15ull | 1};
    for (u32 i = 0; i < 10; ++i) r();
    std::memset(memory, 0, sizeof(memory));
    if (r(2)) s.SetSubmitCallback([&s, n = 0u](SubmitInfo &info) mutable {
        mock_say("on submit %u\n", n);
        s.Record([n](vk::CommandBuffer c) { c.dispatch(n, 9, 9); });
        if (++n % 3 == 0) info.AddWait(vk::Semaphore(VkSemaphore(0xe000 + n)), n);
    });
    HOOK(s)
    mock_say("front %d deferred %d\n", s.FrontUploads(), s.IsRecordingDeferred());
    u32 done = 0;
    for (u32 step = 0; step < steps; ++step) switch (r(28)) {
    case 0: case 1: case 2: case 3: {
        set_state(s.GetDynamicState(), r);
        mock_say("dirty %d %x\n", s.GetDynamicState().AnyDirty(), *(u32 *)&s.GetDynamicState());
        commit(s, r(4) ? 7 : r(8));
        mock_say("dirty %d %x\n", s.GetDynamicState().AnyDirty(), *(u32 *)&s.GetDynamicState());
        break;
    }
    case 4: case 5: case 6: {
        const RenderState state = make_state(r(5));
        mock_say("begins %d open %d\n", s.WillBeginRendering(state), s.IsRenderingWith(state));
        s.BeginRendering(state);
        break;
    }
    case 7: s.EndRendering(); break;
    case 8: case 9: { const u32 a = r(); s.Record([a](vk::CommandBuffer c) { c.dispatch(a, 1, 2); }); break; }
    case 10: { auto held = std::make_shared<Held>(r()); s.Record([held = std::move(held)](vk::CommandBuffer c) { c.dispatch(held->v, 3, 4); }); break; }
    case 11: { std::array<u32, 1500> big; for (auto &x : big) x = r(); s.Record([big](vk::CommandBuffer c) { c.updateBuffer(vk::Buffer(VkBuffer(7)), 0, sizeof(big), big.data()); }); break; }
    case 12: {
        std::vector<u8> data(1 + r(r(6) ? 3000 : 120000));
        for (auto &x : data) x = u8(r());
        const auto kept = s.RecordData(std::span<const u8>{data}); // not deferred: `data` itself
        s.Record([kept](vk::CommandBuffer c) { c.updateBuffer(vk::Buffer(VkBuffer(8)), 4, kept.size(), kept.data()); });
        break;
    }
    case 13: { const u32 a = r(); s.CommandBuffer().dispatch(a, 5, 6); if (r(2)) s.Record([a](vk::CommandBuffer c) { c.dispatch(a, 7, 8); }); break; }
    case 14: case 15: s.KickRecording(r(3) == 0); break;
    case 16: s.PopPendingOperations(); break;
    case 17: { const u32 a = r(); s.DeferOperation([a, held = std::make_shared<Held>(1u), &done] { ++done; mock_say("operation %x\n", a); }); break; }
    case 18: {
        const u32 from = r(30000), to = 32768 + r(30000), n = 1 + r(2000);
        s.WaitHostCopies(); // the source changes now
        for (u32 i = 0; i < 64; ++i) memory[from + r(n)] = u8(r());
        for (u32 k = 1 + r(5); k; --k) s.RecordHostCopy({copy_item, nullptr, u64(memory + from), u64(memory + to), n, 0});
        if (r(2)) s.Record([to](vk::CommandBuffer c) { c.dispatch(to, 0, 0); });
        if (r(2)) { s.WaitHostCopies(); mock_say("copied %d\n", std::memcmp(memory + from, memory + to, n) == 0); }
        break;
    }
    case 19: { const u32 a = r(); s.SignalAfterHostCopies([a, held = std::make_shared<Held>(1u)] { mock_note("signal %x\n", a); }); s.SyncRecording(); if (r(2)) { s.WaitDeferredSignals(); mock_say("signals waited\n"); } break; }
    case 20: s.SyncRecording(); break;
    case 21: {
        if (!s.pending_external_wait && r(2)) s.WaitExternal(vk::Semaphore(VkSemaphore(0xabc)), r());
        switch (r(6)) {
        case 0: s.Flush(); break;
        case 1: {
            SubmitInfo info{};
            for (u32 i = r(3); i; --i) info.AddWait(vk::Semaphore(VkSemaphore(0xd000 + i)), i);
            if (r(2)) info.AddSignal(vk::Semaphore(VkSemaphore(0xd100)), 5);
            if (r(2)) info.AddSignal(vk::Fence(VkFence(0xd200)));
            s.Flush(info);
            break;
        }
        case 2: s.Finish(); break;
        case 3: s.WaitSubmitted(); break;
        case 4: { const u64 now = s.CurrentTick(); s.Wait(now - r(u32(std::min<u64>(now, 4)))); break; }
        case 5: s.SetExecutionQueue(vk::Queue(VkQueue(0x4444000 + r(2) * 16))); break;
        }
        break;
    }
    case 22: { const u64 now = s.CurrentTick(); const bool is = s.IsFree(now - r(u32(std::min<u64>(now, 5)))); mock_say("free %d of %llu\n", is, (unsigned long long)now); break; }
    case 23: { const u32 a = r(); s.RecordFrontCompute([a, held = std::make_shared<Held>(1u)](vk::CommandBuffer c) { c.dispatch(a, 11, 11); }); if (r(2)) s.RecordFrontStaging([a](vk::CommandBuffer c) { c.dispatch(a, 12, 12); }); break; }
    case 24: {
        std::vector<vk::ImageMemoryBarrier2> b(r(4));
        for (auto &x : b) { x.image = vk::Image(VkImage(u64(1 + r(99)))); x.newLayout = vk::ImageLayout(r(6)); }
        const u32 a = r();
        s.RecordFrontCopy(b, [a](vk::CommandBuffer c) { c.dispatch(a, 13, 13); });
        break;
    }
    case 25: if (r(4) == 0) {
        const u64 t = r(3) ? 0 : r(2) ? BbToggle::ThreadedRecording : BbToggle::PendingPollLimit | BbToggle::RecordPrefetch;
        s.SyncRecording();
        *toggles = runtime_disabled_optimizations = t;
        break;
    } break;
    case 26: s.ReserveRecordData(r(100000)); break;
    case 27: mock_say("tick %llu rendering %d\n", (unsigned long long)s.CurrentTick(), s.is_rendering); break;
    }
    s.Finish();
    s.WaitDeferredSignals();
    *toggles = runtime_disabled_optimizations = 0;
    s.PopPendingOperations();
    mock_say("operations %u tick %llu\n", done, (unsigned long long)s.CurrentTick());
    s.pending_ops = {}; // they are about this function's variables
    s.num_pending_ops = 0;
}

// Wake-ups: work after pauses of every length, each time waited for. Returns what is missing.
REF u64 SIDE(sched_stress)(Scheduler *sp, u64 seed, u32 rounds) {
    Scheduler &s = *sp;
    Rand r{seed | 1};
    std::atomic<u64> made{0}, urgent{0}, signals{0};
    u64 want = 0, want_urgent = 0, want_signals = 0, missing = 0;
    const auto pause = [&] {
        const u32 us = r(4) ? 0 : r(3) ? r(30) : r(600);
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(us);
        while (std::chrono::steady_clock::now() < until) __builtin_ia32_pause();
    };
    for (u32 i = 0; i < rounds; ++i) {
        for (u32 k = 1 + r(4); k; --k) { s.Record([&](vk::CommandBuffer) { made.fetch_add(1, std::memory_order_relaxed); }); ++want; }
        pause();
        s.KickRecording(true);
        pause();
        if (r(3) == 0) { s.SyncRecording(); missing += want - made; }
        if (r(8) == 0) { s.SignalAfterHostCopies([&] { ++signals; }); ++want_signals; if (r(2)) { s.WaitDeferredSignals(); missing += want_signals - signals; } }
        if (r(16) == 0) { s.DeferPriorityOperation([&] { ++urgent; }); ++want_urgent; s.Flush(); }
    }
    s.Finish();
    s.WaitDeferredSignals();
    missing += want - made + want_signals - signals;
    for (u32 i = 0; i < 5000 && urgent != want_urgent; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return missing + want_urgent - urgent;
}

// Picoseconds a round takes on the calling thread.
REF u64 SIDE(sched_time)(Scheduler *sp, u32 what, u32 rounds) {
    Scheduler &s = *sp;
    auto &d = s.GetDynamicState();
    RenderState a = make_state(1), b = make_state(3);
    a.num_color_attachments = b.num_color_attachments = 3;
    a.depth_stencil_attachment.has_depth = b.depth_stencil_attachment.has_depth = true;
    Viewports v;
    v.push_back({0, 0, 1920, 1080, 0, 1});
    d.SetViewports(v);
    s.BeginRendering(a);
    commit(s, 7);
    s.SyncRecording();
    s.KickRecording();
    static u8 copied[2][256];
    const auto start = std::chrono::steady_clock::now();
    for (u32 i = 0; i < rounds; ++i) switch (what) {
    case 0: commit(s, 7); break; // nothing has changed
    case 1: // a usual draw's
        d.SetDepthBoundsTestEnabled(true); d.SetDepthBounds(float(i), 1.f);
        if (i % 2) { Scissors c; c.push_back({{0, 0}, {i, 5}}); d.SetScissors(c); }
        commit(s, 7);
        s.KickRecording();
        break;
    case 2: d.Invalidate(); commit(s, 7); s.KickRecording(); break; // everything
    case 3: s.BeginRendering(a); break; // the same pass
    case 4: s.BeginRendering(i % 2 ? a : b); s.KickRecording(); break;
    case 5: s.PopPendingOperations(); s.KickRecording(); break;
    case 6: s.Record([i](vk::CommandBuffer c) { c.dispatch(i, 1, 1); }); s.KickRecording(); break;
    case 7: s.RecordHostCopy({copy_item, nullptr, u64(copied[0]), u64(copied[1]), 256, 0}); s.KickRecording(); break;
    case 8: s.RecordHostCopy({copy_item, nullptr, u64(copied[0]), u64(copied[1]), 256, 0}); s.WaitHostCopies(); break;
    case 9: s.Record([i](vk::CommandBuffer c) { c.dispatch(i, 1, 1); }); s.SyncRecording(); break;
    case 10: s.Flush(); break;
    }
    const auto took = std::chrono::steady_clock::now() - start;
    s.Finish();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(took).count() * 1000 / rounds;
}

// The profiler: frames with random marks, then the table.
REF void SIDE(sched_profile)(const Instance *instance, Scheduler *s, u64 seed) {
    Rand r{seed | 1};
    GpuProfiler::Init(*instance, *s);
    auto *p = GpuProfiler::Get();
    if (!p) { mock_say("no profiler\n"); return; }
    for (u32 frame = 0; frame < 12; ++frame) {
        for (u32 i = frame == 3 ? 5000 : r(40); i; --i) {
            const u64 key = r(frame % 5 ? 6 : 45);
            p->Mark(key, [&] { return "label " + std::to_string(key); });
            if (r(3) == 0) { const u64 old = p->Current(); p->Mark(99, [] { return std::string{"nested"}; }); p->Resume(old); }
            if (r(4) == 0) s->BeginRendering(make_state(r(4)));
        }
        if (r(2)) s->Flush();
        if (frame % 4 == 3) p->window -= std::chrono::seconds(6);
        p->BeginFrame();
        std::fflush(stdout);
    }
    s->Finish();
}
// Calls for the list of BB_RECORDER_TRACE.
REF void SIDE(sched_trace)(u64 seed) {
    Rand r{seed | 1};
    for (u32 i = 0; i < 6100; ++i) { const u32 a = r(40); Scheduler::TraceDirectRecording((void *)(0x7ff600000000ull + a * a % 23 * 0x1111)); }
    std::fflush(stdout);
}
REF void SIDE(sched_flush)(Scheduler *s) { s->Flush(); }
// With the real driver: command buffers with state, submitted, waited for. Returns the operations done and the tick.
REF u64 SIDE(sched_real)(Scheduler *sp, u32 rounds) {
    Scheduler &s = *sp;
    u32 done = 0;
    for (u32 i = 0; i < rounds; ++i) {
        auto &d = s.GetDynamicState();
        d.Invalidate();
        Viewports v; v.push_back({0, 0, 1920, 1080, 0, 1}); d.SetViewports(v);
        Scissors c; c.push_back({{0, 0}, {100 + i, 5}}); d.SetScissors(c);
        d.SetDepthBias(1.f, 0.f, 2.f);
        commit(s, 0);
        s.DeferOperation([&done] { ++done; });
        if (i % 7 == 0) s.CommandBuffer();
        if (i % 5 == 0) s.Finish(); else s.Flush();
        if (i % 11 == 0) s.WaitSubmitted();
    }
    s.Finish();
    s.PopPendingOperations();
    return u64(done) << 32 | s.CurrentTick();
}
