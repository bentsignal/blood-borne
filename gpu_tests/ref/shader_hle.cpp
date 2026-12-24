// The original's copy shader beside gpu/shader_hle.blood, for gpu_tests/pipelines.blood. The renderer around it is made
// up: every call to it is written down, and what it answers depends on the arguments alone, so both sides get the same.
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>
#include <fmt/format.h>
#include <windows.h>
#undef min
#undef max
#include "bbport_copy_shader.h"
#include "bbport_toggles.h"
#include "core/memory.h"
#include "pipelines_shared.h"
#include "record.h"
#include "shader_hle.h"
#include "shader_recompiler/info.h"
#include "video_core/host_shaders/buffer_multi_copy_comp.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_hle.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#define REF extern "C" __declspec(dllexport)
extern "C" void ref_said(u32 what, char *out, u32 room);

static std::string calls;
static bool silent; // for the times
template <typename... T>
static void Note(fmt::format_string<T...> format, T &&...values) {
    if (!silent) calls += fmt::format(format, std::forward<T>(values)...) + "\n";
}
static u64 Mix(u64 a, u64 b = 0, u64 c = 0) {
    u64 x = (a * 0x9e3779b97f4a7c15ull) ^ (b * 0xc2b2ae3d27d4eb4full) ^ (c + 0x165667b19e3779f9ull);
    x ^= x >> 29;
    x *= 0xbf58476d1ce4e5b9ull;
    return x ^ x >> 32;
}

// The made-up world of a case.
static struct {
    u64 seed;
    u64 align;
    u64 control, control_size; // mapped
    u64 far_from, far_to;      // mapped too
    bool multi, profiler, odd;
} world;

namespace FakeVideoCore {
struct Buffer {
    u64 id;
    vk::Buffer Handle() const { return vk::Buffer{reinterpret_cast<VkBuffer>(id)}; }
};
} // namespace FakeVideoCore
static FakeVideoCore::Buffer buffers[8] = {{0xb00}, {0xb01}, {0xb02}, {0xb03}, {0xb04}, {0xb05}, {0xb06}, {0xb07}};

namespace FakeCore {
struct MemoryManager {
    u64 ClampRangeSize(u64 address, u64 size) const {
        Note("clamp {:x} {:x}", address, size);
        const auto inside = [&](u64 from, u64 to) { return address >= from && address <= to ? std::min(size, to - address) : 0; };
        return std::max(inside(world.control, world.control + world.control_size), inside(world.far_from, world.far_to));
    }
};
struct Memory {
    static MemoryManager *Instance() { static MemoryManager m; return &m; }
};
} // namespace FakeCore
namespace FakeToggle {
constexpr int MultiCopyShader = 0;
static bool Disabled(int) { return !world.multi; }
} // namespace FakeToggle

namespace Vulkan {
struct FakeProfiler {
    static FakeProfiler *Get() { static FakeProfiler p; return world.profiler ? &p : nullptr; }
    template <typename F>
    void Mark(u64 key, F &&name) { Note("mark {:x} {}", key, name()); }
};
struct FakeInstance {
    vk::Device GetDevice() const { return vk::Device{reinterpret_cast<VkDevice>(SharePipelines().device)}; }
    u64 StorageMinAlignment() const { return world.align; }
};
struct FakeScheduler {
    template <typename F>
    void Record(F &&f) { real->Record(std::forward<F>(f)); }
    void EndRendering() { Note("end rendering"); }
    Scheduler *real;
};
struct FakeRuntime {
    FakeScheduler &GetScheduler() { return scheduler; }
    const FakeInstance &GetInstance() const { return instance; }
    bool IsBufferAccessed(const FakeVideoCore::Buffer *b, u64 offset, u64 size, bool reads = false) {
        Note("accessed? {:x} {:x} {:x} {}", b->id, offset, size, reads);
        return Mix(world.seed, offset, size + reads) % 3 == 0;
    }
    void FlushBarriers() { Note("flush"); }
    void AccessBuffer(const FakeVideoCore::Buffer *b, u64 offset, u64 size, vk::PipelineStageFlags2 stage, vk::AccessFlags2 access) {
        Note("access {:x} {:x} {:x} {:x} {:x}", b->id, offset, size, u64(VkPipelineStageFlags2(stage)), u64(VkAccessFlags2(access)));
    }
    void CopyBuffer(const FakeVideoCore::Buffer *from, const FakeVideoCore::Buffer *to, std::span<const vk::BufferCopy> copies) {
        Note("copy {:x} {:x} {}", from->id, to->id, copies.size());
        for (const auto &c : copies) Note("  {:x} {:x} {:x}", c.srcOffset, c.dstOffset, c.size);
    }
    FakeScheduler scheduler;
    FakeInstance instance;
};
struct FakeStream {
    u64 Copy(const void *data, u64 size, u64 align) {
        Note("table of {:x} aligned to {:x}", size, align);
        if (!silent) for (u64 i = 0; i < size / 16; ++i) { u32 w[4]; std::memcpy(w, static_cast<const u8 *>(data) + i * 16, 16); Note("  {:x} {:x} {:x} {:x}", w[0], w[1], w[2], w[3]); }
        return Mix(world.seed, size) % 0x10000 * align;
    }
    vk::Buffer Handle() const { return vk::Buffer{reinterpret_cast<VkBuffer>(u64(0x57e))}; }
};
struct FakeCache {
    FakeStream &GetStreamBuffer() { return stream; }
    std::pair<const FakeVideoCore::Buffer *, u32> ObtainBuffer(u64 address, u32 size, bool written) {
        Note("obtain {:x} {:x} {}", address, size, written);
        const u64 x = Mix(world.seed, address, size);
        return {&buffers[x % 8], u32(x >> 40) * (world.odd ? 1 : 4)};
    }
    FakeStream stream;
};
struct FakeRasterizer {
    FakeRuntime &GetRuntime() { return runtime; }
    FakeCache &GetBufferCache() { return cache; }
    s32 CsQueue() const { return s32(world.seed % 9) - 1; }
    FakeRuntime runtime;
    FakeCache cache;
};
} // namespace Vulkan

#define Rasterizer FakeRasterizer
#define GpuProfiler FakeProfiler
#define VideoCore FakeVideoCore
#define Core FakeCore
#define BbToggle FakeToggle
#define IsShaderHLE OriginalIsShaderHLE
#define ExecuteShaderHLE OriginalExecuteShaderHLE
#include "video_core/renderer_vulkan/vk_shader_hle.cpp"
#undef Rasterizer
#undef GpuProfiler
#undef VideoCore
#undef Core
#undef BbToggle
#undef IsShaderHLE
#undef ExecuteShaderHLE
using namespace Vulkan;

static struct {
    u32 (*execute)(const CopyJob *);
    void (*dispatch)(void *, VkCommandBuffer);
} blood;

static FakeRasterizer rasterizer;
static FakeRasterizer &R(void *r) { return *static_cast<FakeRasterizer *>(r); }
static const FakeVideoCore::Buffer *B(u64 b) { return reinterpret_cast<const FakeVideoCore::Buffer *>(b); }
// Blood with these for the pieces around it.
static bool Ported(const Shader::Info &info, const AmdGpu::ComputeProgram &program) {
    static const CopyDoors doors{
        .mapped = [](u64 address, u64 size) { return FakeCore::Memory::Instance()->ClampRangeSize(address, size); },
        .obtain =
            [](void *r, u64 address, u32 size, u32 written, u64 *offset) {
                const auto [buffer, at] = R(r).GetBufferCache().ObtainBuffer(address, size, written != 0);
                *offset = at;
                return u64(buffer);
            },
        .copy = [](void *r, u64 src, u64 dst, const void *copies, u64 count) { R(r).GetRuntime().CopyBuffer(B(src), B(dst), {static_cast<const vk::BufferCopy *>(copies), count}); },
        .enabled = [] { return u32(world.multi); },
        .align = [](void *) { return world.align; },
        .table =
            [](void *r, const void *data, u64 size, u64 align, u64 *handle) {
                auto &stream = R(r).GetBufferCache().GetStreamBuffer();
                *handle = u64(static_cast<VkBuffer>(stream.Handle()));
                return stream.Copy(data, size, align);
            },
        .mark =
            [](void *) {
                if (auto *profiler = FakeProfiler::Get()) profiler->Mark(0xC0B1ull, [] { return std::string{"copy shader HLE: barrier + dispatch"}; });
            },
        .end_rendering = [](void *r) { R(r).GetRuntime().GetScheduler().EndRendering(); },
        .accessed = [](void *r, u64 buffer, u64 offset, u64 size, u32 reads) { return u32(R(r).GetRuntime().IsBufferAccessed(B(buffer), offset, size, reads != 0)); },
        .flush = [](void *r) { R(r).GetRuntime().FlushBarriers(); },
        .access = [](void *r, u64 buffer, u64 offset, u64 size, u64 stage,
                     u64 access) { R(r).GetRuntime().AccessBuffer(B(buffer), offset, size, vk::PipelineStageFlags2(stage), vk::AccessFlags2(access)); },
        .handle = [](u64 buffer) { return B(buffer)->id; },
        .queue = [](void *r) { return R(r).CsQueue(); },
        .device = SharePipelines().device,
        .scheduler = &SharePipelines().scheduler,
        .record = {RecordRoom, RecordRun, blood.dispatch},
    };
    const CopyJob job = MakeCopyJob(info, program, &rasterizer, &doors);
    return blood.execute(&job) != 0;
}

struct HleRandom {
    u64 x;
    u32 operator()() { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return u32(x >> 32); }
    u32 operator()(u32 n) { return (*this)() % n; }
};

static constexpr u64 Far = 0x30'0000'0000ull, FarSize = 0x400'0000;
static constexpr u32 MostRecords = 0x5555;
// Memory below the 40 bits of a descriptor, outside the game's range, which the test has taken.
static u32 *Control() {
    static u32 *at;
    for (u64 from = 0xf0'0000'0000ull; !at; from -= 0x1'0000'0000ull) at = static_cast<u32 *>(VirtualAlloc(reinterpret_cast<void *>(from), 0x50000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    return at;
}

struct HleCase {
    Shader::Info info{};
    AmdGpu::ComputeProgram program{};
    std::vector<u32> user;
    HleCase() { info.pgm_hash = 0xfefebf9f; }
};
using Sharps = std::array<std::array<u32, 4>, 3>;
// The game's own descriptors, on this memory.
static Sharps GameSharps(u32 records, u64 control, u64 src, u64 dst) {
    return {{{u32(control), 0x000cb000 | u32(control >> 32), records, 0x0006c1ac}, {u32(src), 0x0004b000 | u32(src >> 32), 0x00010000, 0x00024004}, {u32(dst), 0x0004b000 | u32(dst >> 32), 0x00010000, 0x00024004}}};
}
static void SetSharps(HleRandom &r, HleCase &c, const Sharps &sharps) {
    c.user.resize(16);
    for (auto &w : c.user) w = r();
    c.info.user_data = c.user;
    c.info.flattened_ud_buf.assign(32, 0);
    for (auto &w : c.info.flattened_ud_buf) w = r();
    c.info.buffers.clear();
    for (u32 i = 0; i < 3; ++i) {
        Shader::BufferResource b{};
        b.sharp_fetch.load_mask = u8(r(3) ? 0xf : r(16));
        for (u32 k = 0; k < 4; ++k) {
            b.sharp_fetch.offsets[k] = Shader::SharpLocation(i * 8 + k);
            const bool load = b.sharp_fetch.load_mask >> k & 1;
            b.sharp_fetch.immediates[k] = load ? r() : sharps[i][k];
            if (load) c.info.flattened_ud_buf[i * 8 + k] = sharps[i][k];
        }
        c.info.buffers.push_back(b);
    }
    c.program.address = r();
    c.program.num_thread_x.full = 64;
    c.program.dim_y = c.program.dim_z = 1;
}

static void RandomHle(HleRandom &r, HleCase &c) {
    world = {.seed = r(), .align = u64(1) << (2 + r(7)), .control = u64(Control()), .control_size = 0x50000, .far_from = Far, .far_to = Far + FarSize, .multi = r(8) != 0, .profiler = r(4) == 0, .odd = r(20) == 0};
    const u32 kind = r(12);
    const u32 records = kind == 0 ? r(10) : r(16) ? 1 + r(300) : 1 + r(MostRecords);
    // How the game's look: close together, small, in order; or anywhere.
    u32 *const control = Control();
    const u32 step = 1 + r(r(3) ? 12 : 3000), most = r(5) ? 1 + r(16) : 64;
    u32 from = r(20000), to = r(20000);
    for (u32 i = 0; i < records; ++i) {
        control[i * 3] = to; control[i * 3 + 1] = from; control[i * 3 + 2] = r(most);
        from = r(4) ? from + r(step) : r(5) ? from : r(0x10000 - 64);
        to = r(4) ? to + r(step) : r(5) ? to : r(0x10000 - 64);
        if (kind != 1) from %= 0x10000 - 64, to %= 0x10000 - 64;
        if (kind == 2 && r(10) == 0) control[i * 3 + r(3)] = r(3) ? r(0x20000) : r();
    }
    u64 src = Far + r(0x1000) * 16, dst = Far + 0x100000 + r(0x1000) * 16;
    Sharps s = GameSharps(records, u64(control), src, dst);
    c.program.dim_x = r(6) ? records : r(2) ? r(records + 1) : records + r(100);
    if (kind == 3) s[r(3)][r(4)] ^= 1u << r(32); // stale registers
    if (kind == 4) for (auto &w : s[r(3)]) w = r();
    if (kind == 5) world.control_size = r(records * 12 + 24);
    if (kind == 6) world.far_to = Far + r(0x140000);
    if (kind == 7) { const u32 stride = r(2) ? 1 + r(20) : r(0x4000); for (u32 i : {1, 2}) s[i][1] = (s[i][1] & 0xffff) | stride << 16; }
    if (kind == 8) s[1 + r(2)][2] = r(0x10000);
    // Any control buffer that passes for the shader's must be memory of ours, or both sides crash.
    const auto base = u64(s[0][0]) | u64(s[0][1] & 0xff) << 32;
    if (base != u64(control)) world.control_size = 0;
    if (kind == 9) { std::memmove(reinterpret_cast<u8 *>(control) + 1 + r(3), control, records * 12); s[0][0] += 1 + r(3); }
    SetSharps(r, c, s);
    if (kind == 10) {
        auto &b = c.info.buffers[r(3)];
        if (r(3) == 0) b.sharp_fetch.offsets[r(4)] = Shader::UNKNOWN_LOCATION;
        else if (r(2)) { b.post_op = Shader::SharpFetchPostOp::BitwiseOrDw1WithImm; b.post_op_dw1_mask = r(2) ? r() : r(2) << 16; if (&b == &c.info.buffers[0] && b.post_op_dw1_mask & 0xff) world.control_size = 0; }
        else {
            b.post_op = Shader::SharpFetchPostOp::OffsetByProgramBase;
            c.info.pgm_base = r(2) ? u64(r()) << 8 : 0;
            if (&b == &c.info.buffers[0] && c.info.pgm_base) world.control_size = 0;
        }
    }
    if (kind == 11 && r(4) == 0) c.info.pgm_hash = r();
    // Mapped, but not there to read.
    if (const u64 at = c.info.buffers[0].GetSharp(c.info).base_address; at >= Far && at <= Far + FarSize) c.info.buffers[0].sharp_fetch.offsets[0] = Shader::UNKNOWN_LOCATION;
}

static std::string Run(HleCase &c, bool ours) {
    const auto shared = SharePipelines();
    rasterizer.runtime.scheduler.real = &shared.scheduler;
    shared.seen.clear();
    calls.clear();
    shared.next_handle = 0x7000;
    const bool done = ours ? Ported(c.info, c.program) : OriginalExecuteShaderHLE(c.info, *static_cast<const AmdGpu::Regs *>(nullptr), c.program, rasterizer);
    Note("done {}", done);
    shared.scheduler.KickRecording(true);
    shared.scheduler.SyncRecording();
    std::string all = calls + shared.seen + shared.said();
    shared.seen.clear();
    return all;
}

// Compares `n` random dispatches; returns how many differ, the number of comparisons at `out`, then how many reached the
// shader of our own, copied without it, and were dropped.
REF u64 ref_hle_run(void *const *functions, u64 n, u64 *out) {
    std::memcpy(&blood, functions, sizeof blood);
    const auto shared = SharePipelines();
    shared.checks = shared.bad = 0;
    ref_said(1, nullptr, 0);
    HleRandom r{0x5eed};
    for (u64 i = 1; i < 4; ++i) out[i] = 0;
    for (u64 i = 0; i < n; ++i) {
        HleCase c;
        RandomHle(r, c);
        const std::string theirs = Run(c, false), ours = Run(c, true);
        out[1] += theirs.find("vkCmdDispatch") != theirs.npos;
        out[2] += theirs.find("\ncopy ") != theirs.npos;
        out[3] += theirs.find("Copy shader:") != theirs.npos;
        shared.same(fmt::format("copy shader {}", i), ours, theirs);
    }
    ref_said(0, nullptr, 0);
    out[0] = shared.checks;
    return shared.bad;
}

// Nanoseconds for `n` dispatches of 1024 records, as the game's; `side` 1 is Blood.
REF u64 ref_hle_time(u32 side, u64 n) {
    const auto shared = SharePipelines();
    HleRandom r{77};
    world = {.seed = 5, .align = 16, .control = u64(Control()), .control_size = 0x50000, .far_from = Far, .far_to = Far + FarSize, .multi = true};
    u32 *const control = Control();
    for (u32 i = 0; i < 1024; ++i) { control[i * 3] = i * 7; control[i * 3 + 1] = i * 9; control[i * 3 + 2] = r(16); }
    HleCase c;
    SetSharps(r, c, GameSharps(1024, u64(control), Far, Far + 0x100000));
    c.program.dim_x = 1024;
    rasterizer.runtime.scheduler.real = &shared.scheduler;
    silent = shared.quiet = true;
    const auto begin = std::chrono::steady_clock::now();
    for (u64 i = 0; i < n; ++i) {
        side ? Ported(c.info, c.program) : OriginalExecuteShaderHLE(c.info, *static_cast<const AmdGpu::Regs *>(nullptr), c.program, rasterizer);
        if (i % 64 == 63) shared.scheduler.KickRecording(true);
    }
    shared.scheduler.SyncRecording();
    const auto end = std::chrono::steady_clock::now();
    silent = shared.quiet = false;
    shared.seen.clear();
    return u64((end - begin).count());
}
