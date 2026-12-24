// The rest of the rasterizer for gpu_tests/rasterizer_rest.blood: the same random calls through the original's functions
// and through Blood's, on a Vulkan::Rasterizer of zeros that has a scheduler, an instance and registers. What each side
// answers and records is written down (mock_say).
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include "bbport_toggles.h"
#define private public
#define protected public
#include "video_core/amdgpu/liverpool.h"
#include "video_core/renderer_vulkan/vk_draw_pipe.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_indirect_guard.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"
#undef private
#undef protected
#define REF extern "C" __declspec(dllexport)
void mock_say(const char *format, ...);
void mock_note(const char *format, ...);
using namespace Vulkan;
using VideoCore::ImageId;
struct Seen;
extern "C" DrawPipe *ref_pipe_new(Seen *s, u32 blood); // draw_pipe.cpp

namespace {
struct Rand {
    u64 x;
    explicit Rand(u64 seed) : x{seed * 0x9e3779b97f4a7c15ull | 1} { for (u32 i = 0; i < 10; ++i) (*this)(); }
    u32 operator()() { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return u32(x >> 32); }
    u32 operator()(u32 n) { return (*this)() % n; }
    bool once(u32 in) { return (*this)(in) == 0; }
};
#define DOORS(X) X(gpu_rast_ask) X(gpu_rast_drain) X(gpu_rast_guard) X(gpu_rast_guard_prepare) X(gpu_rast_in_order) X(gpu_rast_is_mapped) X(gpu_rast_map) X(gpu_rast_mark_pass) X(gpu_rast_marker) X(gpu_rast_note_write) X(gpu_rast_packet) X(gpu_rast_pass) X(gpu_rast_tick) X(gpu_rast_update_state) X(gpu_rast_write_overlaps) X(gpu_sched_begin_rendering) X(gpu_sched_sync) X(gpu_textures_meta) X(profiler) X(profiler_names)
#define DOOR(name) void *door_##name;
DOORS(DOOR)
template <class R = u32, class... A> R Blood(void *door, A... a) { return reinterpret_cast<R (*)(A...)>(door)(a...); }
u64 Hash(const void *at, size_t bytes) {
    u64 h = 5381;
    for (size_t i = 0; i < bytes; ++i) h = h * 33 + static_cast<const u8 *>(at)[i];
    return h;
}
using ull = unsigned long long;

struct Side {
    bool blood;
    Rasterizer &r;
    AmdGpu::Liverpool &cp;
    // Which of the numbered questions of gpu/rast_doors.blood each is.
    bool Ask(u32 what, u32 tid = 0) {
        if (blood) return Blood(door_gpu_rast_ask, &r, what, tid) != 0;
        switch (what) {
        case 0: return Rasterizer::DrawPipeWanted();
        case 1: return r.UseDrawPipe();
        case 2: return r.OnStageA();
        case 3: return r.IsGpuSideThread();
        case 4: return r.IsGpuSideThreadId(tid);
        default: return r.FilterDrawPasses();
        }
    }
    u64 Tick(u32 what) {
        const auto where = std::source_location::current();
        if (blood) return Blood<u64>(door_gpu_rast_tick, &r, what, (const void *)&where);
        switch (what) {
        case 2: r.MaybeSubmitEarly(); break;
        case 3: return r.Flush();
        case 4: r.Finish(); break;
        case 7: r.NoteFrameStart(); break;
        }
        return 0;
    }
    bool Pass(u32 what, const GraphicsPipeline *p) {
        if (blood) return Blood(door_gpu_rast_pass, &r, what, p) != 0;
        switch (what) {
        case 3: return r.IsComputeMetaClear(p);
        case 4: return r.IsComputeImageCopy(p);
        case 5: return r.IsComputeImageClear(p);
        default: return r.SkipOutputlessDraw(p);
        }
    }
    void State(const GraphicsPipeline *p, bool indexed) {
        if (blood) Blood<void>(door_gpu_rast_update_state, &r, p, u32(indexed));
        else r.UpdateDynamicState(p, indexed);
    }
    void Note(u64 at, u64 size) { blood ? Blood<void>(door_gpu_rast_note_write, &r, at, size) : r.NotePendingGpuWrite(at, size); }
    bool Overlaps(u64 at, u64 size) { return blood ? Blood(door_gpu_rast_write_overlaps, &r, at, size) != 0 : r.PendingWriteOverlaps(at, size); }
    void Drain(u32 reason, u32 line) { blood ? Blood<void>(door_gpu_rast_drain, &r, reason, line, "test") : r.DrainDrawPipe(reason, line, "test"); }
    bool InOrder(Rasterizer::OrderedTask task, const void *data, u32 size, u64 toggle) {
        return blood ? Blood(door_gpu_rast_in_order, &r, task, data, size, toggle) != 0 : r.RunInOrder(task, data, size, toggle);
    }
    bool IsMapped(u64 at, u64 size) { return blood ? Blood(door_gpu_rast_is_mapped, at, size) != 0 : r.IsMapped(at, size); }
    void Map(u64 at, u64 size) { blood ? Blood<void>(door_gpu_rast_map, at, size) : r.MapMemory(at, size); }
    void Marker(u32 what, const char *label, u32 color, bool game) {
        if (blood) return Blood<void>(door_gpu_rast_marker, &r, what, label, color, u32(game));
        switch (what) {
        case 0: r.ScopeMarkerBegin(label, game); break;
        case 1: r.ScopeMarkerEnd(game); break;
        case 2: r.ScopedMarkerInsert(label, game); break;
        default: r.ScopedMarkerInsertColor(label, color, game);
        }
    }
};
// Zeros with just what is read here.
GraphicsPipeline *NewPipeline() {
    auto *p = static_cast<GraphicsPipeline *>(std::calloc(1, sizeof(GraphicsPipeline)));
    for (auto &s : p->stages) s = nullptr;
    return p;
}

// ---- registers ----

float SomeFloat(Rand &r) {
    static const float some[] = {0.f, 1.f, -1.f, 0.5f, -0.f, 960.f, 540.f, -540.f, 1920.f, 1080.f, 0.25f, 2.f, 1e9f, INFINITY, NAN, -3.25f};
    if (r.once(12)) return std::bit_cast<float>(r());
    return some[r(r.once(6) ? 16 : 12)];
}
AmdGpu::ViewportScissor SomeScissor(Rand &r) {
    AmdGpu::ViewportScissor s;
    const u32 a[] = {r.once(3) ? r(1920) : 0, r.once(3) ? r(1080) : 0, r.once(3) ? r(1920) : 1920, r.once(3) ? r(1080) : 1080};
    u32 w[2] = {a[0] | a[1] << 16, a[2] | a[3] << 16};
    if (r.once(6)) w[0] = r(), w[1] = r();
    if (r.once(2)) w[0] |= 1u << 31;
    std::memcpy(&s, w, sizeof(s));
    return s;
}
u32 SomePrimitive(Rand &r) {
    using P = AmdGpu::PrimitiveType;
    static const P types[] = {P::PointList, P::LineList, P::LineStrip, P::TriangleList, P::TriangleFan, P::TriangleStrip, P::PatchPrimitive, P::AdjLineList, P::AdjLineStrip,
                              P::AdjTriangleList, P::AdjTriangleStrip, P::RectList, P::QuadList, P::QuadStrip, P::Polygon};
    return u32(types[r(std::size(types))]);
}
void SetRegs(AmdGpu::Regs &g, Rand &r) {
    const auto word = [&](auto &field) { static_assert(sizeof(field) == 4); const u32 v = r.once(4) ? 0 : r.once(3) ? r() & r() & r() : r(); std::memcpy(&field, &v, 4); };
    const auto change = [&] { return r.once(2); }; // the rest stays as it was, for what is only recorded when it changes
    if (change()) {
        for (auto *s : {&g.window_scissor, &g.generic_scissor}) *s = SomeScissor(r);
        const auto s = SomeScissor(r);
        std::memcpy(&g.screen_scissor, &s, 8);
        std::memset(&g.window_offset, 0, 4);
        if (r.once(3)) word(g.window_offset);
    }
    if (change()) {
        const u32 n = r.once(4) ? 16 : r(3);
        for (u32 i = 0; i < 16; ++i) {
            auto &v = g.viewports[i];
            v = {};
            if (i < n && !r.once(5)) v = {SomeFloat(r), SomeFloat(r), SomeFloat(r), SomeFloat(r), SomeFloat(r), SomeFloat(r)};
            g.viewport_scissors[i] = SomeScissor(r);
        }
    }
    if (change()) word(g.viewport_control);
    if (change()) word(g.clipper_control);
    if (change()) word(g.mode_control);
    if (change()) word(g.polygon_control);
    if (change()) word(g.depth_control);
    if (change()) word(g.depth_render_control);
    if (change()) {
        word(g.depth_render_override);
        if (r.once(2)) *reinterpret_cast<u32 *>(&g.depth_render_override) |= (r.once(2) ? 5u << 27 : 0) | (r.once(2) ? 5u << 28 : 0);
        for (u32 i = 0; i < 7; ++i) word(reinterpret_cast<u32 *>(&g.depth_buffer)[i]);
        if (r.once(3)) g.depth_buffer.z_write_base = g.depth_buffer.z_read_base;
        if (r.once(3)) g.depth_buffer.stencil_write_base = g.depth_buffer.stencil_read_base;
    }
    if (change()) word(g.stencil_control);
    if (change()) word(g.stencil_ref_front);
    if (change()) word(g.stencil_ref_back);
    if (change()) g.depth_bounds_min = SomeFloat(r), g.depth_bounds_max = SomeFloat(r);
    if (change()) for (u32 i = 0; i < 6; ++i) reinterpret_cast<float *>(&g.poly_offset)[i] = SomeFloat(r);
    if (change()) for (u32 i = 0; i < 4; ++i) reinterpret_cast<float *>(&g.blend_constants)[i] = SomeFloat(r);
    if (change()) g.line_control.width_fixed_point = r.once(4) ? r() : r(64);
    if (change()) *reinterpret_cast<u32 *>(&g.primitive_type) = SomePrimitive(r);
    if (change()) g.enable_primitive_restart = r(2);
    if (change()) g.primitive_restart_index = r(2) ? 0xffff : 0xffffffff;
    if (change()) word(g.color_control);
    if (change()) for (u32 i = 0; i < 15; ++i) word(reinterpret_cast<u32 *>(&g.color_buffers[0])[i]);
    if (change()) word(g.color_target_mask);
    if (change()) g.num_indices = r(5000);
}
// The device can do more or less.
void SetDevice(Instance &i, Rand &r) {
    i.features.depthBounds = r(2);
    i.dynamic_state_3 = r(2);
    i.dynamic_state_3_features.extendedDynamicState3ColorWriteMask = r(2);
    i.attachment_feedback_loop = r(2);
    i.depth_range_unrestricted = r(2);
    i.list_restart = r(3) != 0;
    i.list_restart_features.primitiveTopologyListRestart = r(2);
    i.list_restart_features.primitiveTopologyPatchListRestart = r(2);
    i.properties.limits.maxViewportDimensions[0] = r(2) ? 32768 : 8192;
    i.properties.limits.maxViewportDimensions[1] = r(2) ? 16384 : 8192;
}

void RunState(Side &s, Rand &r, u32 steps) {
    auto *pipeline = NewPipeline();
    auto &d = s.r.scheduler.GetDynamicState();
    for (u32 i = 0; i < steps; ++i) {
        if (i % 50 == 0) SetDevice(const_cast<Instance &>(s.r.instance), r);
        SetRegs(s.cp.regs, r);
        for (auto &m : pipeline->key.write_masks) m = vk::ColorComponentFlags(r.once(3) ? r(16) : 15);
        static const float scales[] = {1.f, 1.f, 1.5f, 2.f, 1.7f};
        s.r.target_scale = {scales[r(5)], scales[r(5)]};
        s.r.attachment_feedback_loop = r.once(5);
        s.State(pipeline, r(2));
        mock_say("state %u: %llx\n", i, (ull)Hash(&d, sizeof(d)));
    }
    std::free(pipeline);
}
void RunFilter(Side &s, Rand &r, u32 steps) {
    u32 yes = 0;
    for (u32 i = 0; i < steps; ++i) {
        SetRegs(s.cp.regs, r);
        if (r.once(2)) s.cp.regs.color_control.mode = AmdGpu::ColorControl::OperationMode::Disable;
        if (r.once(20)) *reinterpret_cast<u32 *>(&s.cp.regs.primitive_type) = 0;
        yes += s.Ask(5);
        mock_say("a draw %d\n", s.Ask(5));
    }
    mock_say("draws %u\n", yes);
    *reinterpret_cast<u32 *>(&s.cp.regs.primitive_type) = 4;
}

// ---- the recording thread and what it still writes ----

void RunPending(Side &s, Rand &r, u32 steps) {
    // A pipe that never runs: only its two positions are looked at.
    auto *pipe = static_cast<DrawPipe *>(std::calloc(1, sizeof(DrawPipe)));
    s.Note(0x1000, 16);
    mock_say("no pipe %zu %d\n", s.r.pending_writes.size(), s.Overlaps(0x1000, 1));
    std::memcpy(&s.r.draw_pipe, &pipe, 8);
    for (u32 i = 0; i < steps; ++i) {
        const u64 at = 0x10000 + u64(r(400)) * 64, size = r.once(20) ? 0 : 1 + r(600);
        if (r.once(3)) { pipe->head += 64; s.Note(at, size); }
        else mock_say("%d\n", s.Overlaps(at, size));
        if (r.once(5)) pipe->consumed.store(r.once(4) ? pipe->head : (pipe->consumed.load() + pipe->head) / 2);
        if (i % 16 == 0) {
            mock_say("%llx-%llx %u:", (ull)s.r.pending_min, (ull)s.r.pending_max, s.r.pending_checks);
            for (const auto &w : s.r.pending_writes) mock_say(" %llx-%llx@%llu", (ull)w.begin, (ull)w.end, (ull)w.position);
            mock_say("\n");
        }
    }
    void *none = nullptr;
    std::memcpy(&s.r.draw_pipe, &none, 8);
    std::free(pipe);
}
std::string ran;
std::atomic<u32> gate;
void TaskOne(Rasterizer &, const u8 *data) {
    u32 n;
    std::memcpy(&n, data, 4);
    ran += fmt::format("{} {:x}\n", n, Hash(data, n));
}
void TaskGate(Rasterizer &, const u8 *) { while (gate.load()) __builtin_ia32_pause(); }
void RunTasks(Side &s, Rand &r, u32 steps) {
    std::vector<u8> data(20000);
    const auto say = [&] { mock_say("%s", ran.c_str()); ran.clear(); };
    const auto who = [&](const char *when) { mock_say("%s: used %d A %d side %d\n", when, s.Ask(1), s.Ask(2), s.Ask(3)); };
    const u32 me = u32(gettid());
    s.cp.gpu_tid = me;
    who("before");
    mock_say("side %d %d\n", s.Ask(4, me), s.Ask(4, me + 1));
    std::unique_ptr<DrawPipe> pipe{ref_pipe_new(nullptr, s.blood)};
    pipe->handler = s.blood ? reinterpret_cast<DrawPipe::Handler>(door_gpu_rast_packet) : &Rasterizer::RunDrawPacket;
    pipe->context = &s.r;
    auto *p = pipe.get();
    s.r.draw_pipe = std::move(pipe);
    while (!p->StageBThreadId()) std::this_thread::yield();
    who("with a pipe");
    mock_say("side %d %d\n", s.Ask(4, me), s.Ask(4, p->StageBThreadId()));
    for (u32 i = 0; i < steps; ++i) {
        const u32 n = 4 + r(r.once(9) ? 19000 : 120);
        for (u32 k = 4; k < n; ++k) data[k] = u8(r());
        std::memcpy(data.data(), &n, 4);
        const u64 toggle = 1ull << r(60);
        const bool handed = s.InOrder(TaskOne, data.data(), n, toggle);
        mock_say("handed %d\n", handed);
        if (r.once(9)) { s.Drain(r(300), i); mock_say("idle %d\n", p->Idle()); say(); }
    }
    s.Drain(DrawPipe::ReasonRasterizer, 1);
    say();
    // Another thread does not wait; stage B is one of the GPU's.
    s.cp.gpu_tid = me + 1;
    who("not A");
    gate = 1;
    s.InOrder(TaskGate, data.data(), 0, 0);
    s.Drain(DrawPipe::ReasonRasterizer, 2);
    mock_say("idle %d\n", p->Idle());
    gate = 0;
    s.cp.gpu_tid = me;
    s.Drain(DrawPipe::ReasonRasterizer, 3);
    mock_say("idle %d, %llu packets\n", p->Idle(), (ull)p->packets);
    s.r.draw_pipe.reset();
}

// ---- pipelines ----

struct Shaders {
    std::vector<std::unique_ptr<Shader::Info>> all;
    std::vector<std::array<u32, 64>> user;
    std::array<float, 4> color{1, 2, 3, 4};
    Shader::Info *New(Rand &r, u32 many, bool plain) {
        auto &i = *all.emplace_back(std::make_unique<Shader::Info>());
        i.pgm_hash = u64(r()) << 32 | r(6);
        i.uses_dma = !plain && r.once(9);
        i.has_bitwise_xor = r.once(3);
        i.flattened_ud_buf.resize(64);
        for (auto &w : i.flattened_ud_buf) w = r();
        for (u32 k = r(many + 1); k; --k) {
            Shader::BufferResource b{};
            const u32 at = u32(i.buffers.size()) * 4;
            b.buffer_type = r.once(6) ? Shader::BufferType::Flatbuf : Shader::BufferType::Guest;
            b.is_written = r.once(plain ? 9 : 2);
            b.is_formatted = r.once(2);
            if (b.IsSpecial()) b.is_written = b.is_formatted = false;
            else { b.sharp_fetch.load_mask = 15; for (u32 w = 0; w < 4; ++w) b.sharp_fetch.offsets[w] = at + w; }
            i.buffers.push_back(b);
            AmdGpu::Buffer sharp{};
            sharp.base_address = 0x100000 + r(12) * 0x1000;
            sharp.stride = r.once(2) ? 0 : 4 << r(3);
            sharp.num_records = r.once(2) ? 16 : 256 * (1 + r(8));
            sharp.data_format = u32(r.once(2) ? AmdGpu::DataFormat::Format8_8_8_8 : AmdGpu::DataFormat::Format32_32);
            if (i.buffers.size() == 1 && r.once(2)) sharp.base_address = u64(color.data()), sharp.stride = 0, sharp.num_records = 16;
            std::memcpy(&i.flattened_ud_buf[at], &sharp, 16);
        }
        for (u32 k = r.once(plain ? 1 : 3) ? r(3) : 0; k; --k) {
            Shader::ImageResource m{};
            m.is_written = r.once(plain ? 9 : 3);
            m.is_atomic = r.once(9);
            i.images.push_back(m);
        }
        return &i;
    }
};
void RunDispatches(Side &s, Rand &r, u32 steps) {
    auto *p = NewPipeline();
    auto &metas = s.r.texture_cache.surface_metas;
    s.cp.curr_qid = 3;
    u32 yes[3]{};
    for (u32 i = 0; i < steps; ++i) {
        Shaders shaders;
        p->is_compute = !r.once(20);
        const auto *info = shaders.New(r, 4, false);
        p->stages[u32(Shader::SwStage::Compute)] = info;
        if (r.once(4)) {
            if (s.blood) Blood<u64>(door_gpu_textures_meta, 1u, u64{0});
            for (auto &[at, m] : metas) const_cast<VideoCore::TextureCache::MetaDataInfo &>(m).clear_mask = 0;
        }
        auto &cs = s.cp.mapped_queues[3].cs_state;
        cs.num_thread_x.full = r.once(5) ? 32 : 64;
        cs.dim_x = 1 + r(8);
        if (info->buffers.size() > 1 && !r.once(3)) {
            const auto b = info->buffers[1].GetSharp(*info);
            cs.dim_x = r.once(2) ? b.GetSize() / 256 : b.GetSize() / 512;
        }
        for (u32 what = 3; what < 6; ++what) { const bool is = s.Pass(what, p); yes[what - 3] += is; mock_say("%d", is); }
        mock_say(" metas");
        for (u64 k = 0; k < 12; ++k) {
            const u64 at = 0x100000 + k * 0x1000;
            if (s.blood) { if (const u64 is = Blood<u64>(door_gpu_textures_meta, 4u, at)) mock_say(" %x", u32(is)); }
            else if (const auto it = metas.find(at); it != metas.end()) mock_say(" %x", it->second.clear_mask);
        }
        mock_say("\n");
    }
    mock_say("clears %u, copies %u, image clears %u\n", yes[0], yes[1], yes[2]);
    std::free(p);
}
void RunSkips(Side &s, Rand &r, u32 steps) {
    auto *p = NewPipeline();
    u32 yes = 0;
    for (u32 i = 0; i < steps; ++i) {
        Shaders shaders;
        SetRegs(s.cp.regs, r);
        for (u32 k = 0; k < Shader::MaxStageTypes - 1; ++k) p->stages[k] = k == u32(Shader::SwStage::Vertex) || r.once(3) ? shaders.New(r, 2, true) : nullptr;
        p->key.mrt_mask = r.once(2) ? 0 : r(256);
        for (auto &c : s.r.cb_descs) c.first = r.once(6) ? ImageId{5} : ImageId{};
        s.r.db_desc.first = r.once(4) ? ImageId{5} : ImageId{};
        const bool is = s.Pass(6, p);
        yes += is;
        mock_say("skip %d\n", is);
    }
    mock_say("skipped %u\n", yes);
    std::free(p);
}

// ---- names, submissions ----

VKAPI_ATTR void VKAPI_CALL OnBegin(VkCommandBuffer, const VkDebugUtilsLabelEXT *l) { mock_note("begin %d %d %s %g %g %g %g\n", l->sType, l->pNext != nullptr, l->pLabelName, l->color[0], l->color[1], l->color[2], l->color[3]); }
VKAPI_ATTR void VKAPI_CALL OnInsert(VkCommandBuffer, const VkDebugUtilsLabelEXT *l) { mock_note("insert %d %d %s %g %g %g %g\n", l->sType, l->pNext != nullptr, l->pLabelName, l->color[0], l->color[1], l->color[2], l->color[3]); }
VKAPI_ATTR void VKAPI_CALL OnEnd(VkCommandBuffer) { mock_note("end\n"); }

void RunMarkers(Side &s, Rand &r, u32 steps) {
    auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
    d.vkCmdBeginDebugUtilsLabelEXT = OnBegin; d.vkCmdInsertDebugUtilsLabelEXT = OnInsert; d.vkCmdEndDebugUtilsLabelEXT = OnEnd;
    // C++ asks the settings, which BB_VK_MARKERS=1 has turned on; Blood the rasterizer.
    const_cast<bool &>(s.r.host_markers_enabled) = const_cast<bool &>(s.r.guest_markers_enabled) = true;
    for (u32 i = 0; i < steps; ++i) {
        s.Marker(r(4), r(2) ? "a name" : "another", r.once(2) ? 0 : r(), r(2));
        if (r.once(3)) mock_say("tick %llu\n", (ull)s.Tick(3));
    }
    const_cast<bool &>(s.r.host_markers_enabled) = const_cast<bool &>(s.r.guest_markers_enabled) = false;
    s.Tick(4);
}
void RunSubmits(Side &s, Rand &r, u32 steps) {
    s.r.last_submit = {};
    for (u32 i = 0; i < steps; ++i) {
        // Recorded for a millisecond or for much less than that.
        const auto now = std::chrono::steady_clock::now();
        s.r.last_submit = r.once(30) ? now - std::chrono::seconds(1) : now + std::chrono::seconds(100);
        s.Tick(2);
        mock_say("draws %u later %d\n", s.r.draws_since_submit, s.r.last_submit > now + std::chrono::seconds(50));
        if (r.once(90)) mock_say("flush %llu, draws %u\n", (ull)s.Tick(3), s.r.draws_since_submit);
        if (r.once(200)) s.Tick(4);
        if (r.once(3)) s.Tick(7);
    }
    s.Tick(4);
}
void RunPasses(Side &s, Rand &r, u32 steps) {
    auto *p = NewPipeline();
    Shaders shaders;
    std::vector<Shader::Info *> some;
    for (u32 i = 0; i < 6; ++i) some.push_back(shaders.New(r, 0, true));
    for (auto &c : s.r.cb_descs) c.first = ImageId{};
    s.r.db_desc.first = ImageId{};
    for (u32 i = 0; i < steps; ++i) {
        p->stages[u32(Shader::SwStage::Vertex)] = some[r(6)];
        p->stages[u32(Shader::SwStage::Fragment)] = r.once(3) ? nullptr : some[r(6)];
        RenderState state;
        std::memset((void *)&state, 0, sizeof(state));
        state.width = 100 + r(2); state.height = 50; state.num_layers = 1; state.num_color_attachments = r(9);
        if (s.blood) Blood<void>(door_gpu_rast_mark_pass, &s.r, p, &state);
        else s.r.MarkPass(p, state);
        if (r.once(2)) s.blood ? Blood<void>(door_gpu_sched_begin_rendering, &s.r.scheduler, &state) : s.r.scheduler.BeginRendering(state);
        if (r.once(20)) s.Tick(7);
    }
    s.Tick(4);
    std::map<u64, std::string> names;
    if (s.blood) {
        struct Name { u64 key; const char *text; }; // PROF_NAMES in gpu/gpu_profiler.blood
        const auto *all = reinterpret_cast<const Name *>(*static_cast<const u64 *>(door_profiler) + reinterpret_cast<u64>(door_profiler_names));
        for (u32 i = 0; i < 0x4000; ++i) if (all[i].text) names.emplace(all[i].key, all[i].text);
    } else if (auto *profiler = GpuProfiler::Get()) names.insert(profiler->described.begin(), profiler->described.end());
    for (const auto &[key, name] : names) mock_say("%llx %s\n", (ull)key, name.c_str());
    std::free(p);
}
} // namespace

REF void ref_rest_give(const char *name, void *at) {
#define GIVE(door) if (!std::strcmp(name, #door)) door_##door = at;
    DOORS(GIVE)
}
// `r` and `cp`: zeros with the references in `r` set.
REF Side *ref_rest_new(u32 blood, Rasterizer *r, AmdGpu::Liverpool *cp) {
    new (&r->mapped_ranges) decltype(r->mapped_ranges);
    auto &c = r->texture_cache;
    new (&c.surface_metas) decltype(c.surface_metas);
    new (&c.page_table) decltype(c.page_table);
    if (blood) Blood<u64>(door_gpu_textures_meta, 2u, u64{0});
    for (u64 k = 0; k < 12; k += 2) {
        c.surface_metas.emplace(0x100000 + k * 0x1000, VideoCore::TextureCache::MetaDataInfo{});
        if (blood) Blood<u64>(door_gpu_textures_meta, 0u, 0x100000 + k * 0x1000);
    }
    r->pending_min = ~0ull;
    r->target_scale = {1.f, 1.f};
    r->liverpool = cp;
    r->pipe_regs.primitive_restart_index = 0;
    cp->regs.primitive_restart_index = 0xffff;
    *reinterpret_cast<u32 *>(&cp->regs.primitive_type) = 4;
    cp->gpu_tid = u32(gettid());
    return new Side{blood != 0, *r, *cp};
}
REF void ref_rest_run(Side *s, u32 what, u64 seed, u32 steps) {
    Rand r{seed};
    switch (what) {
    case 0: RunState(*s, r, steps); break;
    case 1: RunFilter(*s, r, steps); break;
    case 2: RunPending(*s, r, steps); break;
    case 3: RunTasks(*s, r, steps); break;
    case 5: RunDispatches(*s, r, steps); break;
    case 6: RunSkips(*s, r, steps); break;
    case 7: RunMarkers(*s, r, steps); break;
    case 8: RunSubmits(*s, r, steps); break;
    case 9: RunPasses(*s, r, steps); break;
    case 10: mock_say("wanted %d\n", s->Ask(0)); break;
    }
    s->blood ? Blood<void>(door_gpu_sched_sync, &s->r.scheduler) : s->r.scheduler.SyncRecording();
}
// The game's memory: 0 known?, 1 is known, 2 the end of UnmapMemory.
REF u32 ref_rest_mapped(Side *s, u32 what, u64 at, u64 n) {
    if (what == 0) return s->r.IsMapped(at, n);
    if (what == 1) s->r.MapMemory(at, n);
    else s->r.mapped_ranges -= decltype(s->r.mapped_ranges)::interval_type::right_open(at, at + n);
    return 0;
}
// Random depth and colour buffers in the registers, and their descriptions as Resolve and DepthStencilCopy make them:
// where depth is read, where it is written, two render targets. Returns the hint of the depth buffer.
REF u32 ref_rest_describe(Side *s, u64 seed, VideoCore::TextureCache::ImageDesc *out) {
    using Desc = VideoCore::TextureCache::ImageDesc;
    Rand r{seed};
    auto &g = s->cp.regs;
    auto &z = g.depth_buffer;
    z = {};
    z.z_info.format = r(2) ? AmdGpu::DepthBuffer::ZFormat::Z32Float : AmdGpu::DepthBuffer::ZFormat::Z16;
    z.stencil_info.format = AmdGpu::DepthBuffer::StencilFormat(r(2));
    z.z_info.num_samples = r(3);
    z.z_info.tile_mode_index = r(3);
    z.z_info.tile_surface_enable = r(2);
    z.z_read_base = r() >> 4; z.stencil_read_base = r() >> 4; z.z_write_base = r() >> 4; z.stencil_write_base = r() >> 4;
    z.depth_size = {.pitch_tile_max = r(300), .height_tile_max = r(200)};
    z.depth_slice.tile_max = (z.depth_size.pitch_tile_max + 1) * (z.depth_size.height_tile_max + 1) - 1;
    g.depth_view = {.slice_start = r(3), .slice_max = r(6)};
    g.depth_control = {.depth_write_enable = r(2)};
    const u32 htile = r();
    std::memcpy(&g.depth_htile_data_base, &htile, 4);
    s->cp.last_db_extent = {.raw = r.once(3) ? 0 : (1 + r(2000)) | (1 + r(1500)) << 16};
    std::memset((void *)out, 0, 4 * sizeof(Desc));
    for (u32 k = 0; k < 2; ++k)
        new (out + k) Desc(g.depth_buffer, g.depth_view, g.depth_control, g.depth_htile_data_base.GetAddress(), s->cp.last_db_extent, k == 1);
    for (u32 k = 0; k < 2; ++k) {
        auto &c = g.color_buffers[k];
        c = {};
        c.base_address = r() >> 4;
        c.pitch.tile_max = r(200);
        c.slice.tile_max = (c.pitch.tile_max + 1) * (1 + r(100)) - 1;
        c.view = {.slice_start = r(3), .slice_max = 3 + r(3)};
        const bool wide = r(2);
        c.info.format = u32(wide ? AmdGpu::DataFormat::Format16_16_16_16 : AmdGpu::DataFormat::Format8_8_8_8);
        c.info.number_type = u32(wide && r(2) ? AmdGpu::NumberFormat::Float : AmdGpu::NumberFormat::Unorm);
        c.attrib.tile_mode_index = r(2) ? AmdGpu::TileMode::DisplayLinearAligned : AmdGpu::TileMode(14);
        c.cmask_base_address = r(3) ? r() : 0; c.fmask_base_address = r(3) ? r() : 0;
        s->cp.last_cb_extent[k] = {.raw = r.once(3) ? 0 : (1 + r(1500)) | (1 + r(700)) << 16};
        new (out + 2 + k) Desc(c, s->cp.last_cb_extent[k]);
    }
    return s->cp.last_db_extent.raw;
}
REF void *ref_rest_label(u32 which) { return which == 0 ? (void *)OnBegin : which == 1 ? (void *)OnInsert : (void *)OnEnd; }

// ns of `n` calls.
REF u64 ref_rest_time(Side *s, u32 what, u32 n) {
    Rand r{3};
    auto *p = NewPipeline();
    AmdGpu::Regs *some = new AmdGpu::Regs[4];
    SetDevice(const_cast<Instance &>(s->r.instance), r);
    for (u32 i = 0; i < 4; ++i) {
        some[i] = s->cp.regs;
        for (auto &v : some[i].viewports) v = {};
        some[i].viewports[0] = {960, 960, -540, 540, 1, 0};
        *reinterpret_cast<u32 *>(&some[i].stencil_control) = 0x101010 * (i / 2); // no operation that is warned about
        *reinterpret_cast<u32 *>(&some[i].primitive_type) = 4;
        some[i].depth_control = {.stencil_enable = i & 1, .depth_enable = 1, .depth_write_enable = i & 1};
        *reinterpret_cast<u32 *>(&some[i].polygon_control) = i & 1;
    }
    auto *pipe = static_cast<DrawPipe *>(std::calloc(1, sizeof(DrawPipe)));
    std::memcpy(&s->r.draw_pipe, &pipe, 8);
    s->cp.gpu_tid = u32(gettid());
    if (what == 3 || what == 4) { s->r.pending_writes.clear(); for (u32 i = 0; i < 12; ++i) { pipe->head += 64; s->Note(0x10000 * (i + 1), 0x400); } }
    s->cp.regs = some[0];
    if (what == 6) for (u64 i = 0; i < 100; ++i) s->Map(i << 15, 1 << 14);
    u64 sum = 0;
    const auto start = std::chrono::steady_clock::now();
    for (u32 i = 0; i < n; ++i) switch (what) {
    case 0: s->State(p, true); break;
    case 1: s->cp.regs.viewports[0].xoffset = float(i & 1); s->cp.regs.depth_control.depth_write_enable = i & 1; s->State(p, true); break;
    case 2: s->Drain(261, 77); break;
    case 3: s->Note(0x10000 * (i % 12 + 1), 0x400); break;
    case 4: sum += s->Overlaps(0x10000 * (i % 13 + 1) + 0x500, 256); break;
    case 5: sum += s->Ask(5); break;
    case 6: sum += s->IsMapped(u64(i % 200) << 14, 256); break;
    case 7: sum += s->Ask(2); break;
    }
    const u64 took = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
    void *none = nullptr;
    std::memcpy(&s->r.draw_pipe, &none, 8);
    std::free(pipe); std::free(p); delete[] some;
    return took + (sum == 0x7fffffff);
}

// ---- the check of indirect dispatches ----

// A checker with each side's functions: made, some dispatches, reports in the ring as the shader writes them.
REF void ref_guard_run(u32 blood, const Instance *instance, u64 seed, u32 steps) {
    using IndirectGuard::Checker;
    Rand r{seed};
    Checker *g;
    if (blood) {
        g = static_cast<Checker *>(std::calloc(1, sizeof(Checker)));
        g->storage_alignment = 16;
        Blood<void>(door_gpu_rast_guard, g, 0u, instance);
    } else g = new Checker{*instance};
    mock_say("on %d limits %u %u %u %u align %llu objects %d %d %d ring %d\n", g->Enabled(), g->limits[0], g->limits[1], g->limits[2], g->limits[3], (ull)g->storage_alignment,
             !!g->objects.set_layout, !!g->objects.layout, !!g->objects.pipeline, g->reports != nullptr);
    if (g->Enabled()) {
        auto *ring = const_cast<u32 *>(g->reports);
        if (r.once(2)) g->next_ticket = 0xfffffff0;
        for (u32 i = 0; i < steps; ++i) {
            std::array<vk::DescriptorBufferInfo, 3> buffers{};
            IndirectGuard::Push push{};
            const u64 offset = u64(r(1 << 20)) * 4, hash = u64(r()) << 32 | r(), address = 0x100000000ull + r();
            u64 slot;
            bool own;
            if (blood) { slot = Blood<u64>(door_gpu_rast_guard_prepare, g, (u64)0x7777, offset, hash, address, buffers.data(), &push); own = true; }
            else { const auto c = g->Prepare(vk::Buffer{VkBuffer(0x7777)}, offset, hash, address, buffers, push); slot = c.offset; own = VkBuffer(c.buffer) == g->slot_buffer; }
            own = own && VkBuffer(buffers[1].buffer) == g->slot_buffer && VkBuffer(buffers[2].buffer) == g->report_buffer;
            mock_say("slot %llu own %d source %llx %llu %llu slots %llu %llu ring %llu %llu push %llx %u %u %u %u\n", (ull)slot, own, (ull)VkBuffer(buffers[0].buffer), (ull)buffers[0].offset,
                     (ull)buffers[0].range, (ull)buffers[1].offset, (ull)buffers[1].range, (ull)buffers[2].offset, (ull)buffers[2].range, (ull)Hash(push.limits, 16), push.source, push.slot, push.ticket, push.capacity);
            if (r.once(3)) for (u32 k = r.once(9) ? 300 : 1 + r(3); k; --k) {
                u32 *e = ring + 4 + ring[0]++ % 256 * 4;
                e[0] = r.once(9) ? push.ticket + 5000 : push.ticket; e[1] = r(); e[2] = r(100); e[3] = 1;
                if (!e[0]) e[0] = 1;
            }
            if (r.once(4)) blood ? Blood<void>(door_gpu_rast_guard, g, 2u, instance) : g->Poll();
            mock_say("logged %u skipped %llu\n", g->logged, (ull)g->skipped);
        }
    }
    if (blood) { Blood<void>(door_gpu_rast_guard, g, 1u, nullptr); std::free(g); } else delete g;
}
