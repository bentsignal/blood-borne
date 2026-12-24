// The original's command queues and draw preparation with a rasterizer that notes what it is asked for;
// commands_glue.cpp is the same with the glue, behind which is Blood. Each side has classes of its own names.
#ifndef SIDE
#define SIDE(name) name##RefSide
#define DOOR(name) ref_commands_##name
#endif
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>
#include <xxhash.h>
#include "common/thread.h"
#include "common/unique_function.h"
#include "core/emulator_settings.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/videoout/driver.h"
#include "core/memory.h"
#include "core/platform.h"
#define Liverpool SIDE(Liverpool)
#define DrawPreparation SIDE(DrawPreparation)
#define Rasterizer SIDE(NotingRasterizer)
#include <coroutine>
#include <queue>
#include <semaphore>
#include "bbport_command_buffers.h"
#include "common/slot_vector.h"
#include "video_core/amdgpu/regs.h"
#define private public
#include "video_core/amdgpu/liverpool.h"
#undef private
#include "video_core/amdgpu/pm4_cmds.h"
#undef Rasterizer
#define Rasterizer SIDE(RealRasterizer)
#define PipelineCache SIDE(RealPipelineCache)
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#undef PipelineCache
#define PipelineCache SIDE(NotingPipelineCache)
namespace Vulkan {
struct PipelineCache {
    std::mutex mutex;
    bool PrepareGraphicsPipeline(PipelineSelection &sel);
};
} // namespace Vulkan
#include "video_core/renderer_vulkan/vk_draw_prep.h"
#include "video_core/renderer_vulkan/vk_draw_pipe.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#undef Rasterizer
#define Rasterizer SIDE(NotingRasterizer)
#define DrawPipe SIDE(NotingDrawPipe)
#define IrqC SIDE(NotingIrqC)
#define Core SIDE(NotingCore)
#define DOORS extern "C" __declspec(dllexport)

namespace {
std::vector<u64> notes;
std::mutex notes_mutex;
bool noting = true;
bool polite; // calls from other threads only see to it that nothing stands still (see StandingStill)
u64 clocks, clocks_end; // fences there have a time as their value
template <typename... Args>
void Note(u64 what, Args... args) {
    if (!noting) return;
    std::scoped_lock lk{notes_mutex};
    notes.push_back(0xabcd0000 + what);
    (notes.push_back(static_cast<u64>(args)), ...);
}
u64 NoteText(std::string_view text) { return XXH3_64bits(text.data(), text.size()); }
/// The same for a text with the address of a packet, of which each side has its own copy: what is there instead.
u64 NotePacketText(std::string text) {
    const size_t at = text.find("0x");
    if (at == text.npos) return NoteText(text);
    char *end;
    const u64 address = std::strtoull(text.c_str() + at, &end, 16);
    return NoteText(text.substr(0, at) + std::to_string(*reinterpret_cast<const u32 *>(address)) + end);
}
} // namespace

namespace Platform {
struct IrqC {
    std::atomic<u64> idle{0};
    static IrqC *Instance() { static IrqC one; return &one; }
    void Signal(InterruptId id) {
        Note(1, static_cast<u64>(id));
        if (id == InterruptId::GpuIdle) {
            ++idle;
            // What `wait` sends to get on may come late.
            if (polite) noting = false;
        }
    }
};
} // namespace Platform
namespace Core {
struct Memory {
    static Memory *Instance() { static Memory one; return &one; }
    bool TryWriteBacking(void *address, const void *data, u32 bytes) {
        const u64 at = reinterpret_cast<u64>(address);
        u64 value = 0;
        std::memcpy(&value, data, bytes);
        if (at >= clocks && at < clocks_end) {
            Note(2, at, bytes, value != 0);
            return true;
        }
        Note(2, at, bytes, value);
        if (!(at & 8)) return false; // the caller writes
        std::memcpy(address, data, bytes);
        return true;
    }
};
} // namespace Core

namespace Vulkan {
struct DrawPipe {
    enum Reason : u32 { ReasonConstRam = 256, ReasonCommands, ReasonCompute, ReasonSubmissionEnd, ReasonDraw, ReasonRasterizer };
    static inline thread_local bool recording = false;
    static bool OnStageB() noexcept { return recording; }
};

struct Rasterizer {
    using OrderedTask = void (*)(Rasterizer &, const u8 *);
    struct Later {
        OrderedTask task;
        std::vector<u8> data;
    };
    PipelineCache cache;
    std::unique_ptr<DrawPreparation> prep;
    AmdGpu::Liverpool *cp{};
    u64 mode{};       // 0: tasks run at once; 1: later, at places that depend on the calls alone; 2: on a thread
    bool with_state{}; // draws note the registers
    std::deque<Later> later;
    std::vector<std::function<void()>> signals;
    std::mutex signals_mutex, pipe_mutex;
    std::condition_variable pipe_cv;
    std::atomic<u64> head{0}, reached{0};
    std::atomic<bool> stop{false};
    std::thread recorder;
    u64 calls = 0, draws = 0, ready = 0, stale = 0;
    static inline std::vector<u64> known; // the prepared draws of the last run that waited for each
    u64 wait_ready{}; // 1: every draw waits for its preparation and notes it, 2: only waits
    bool compare_known{};

    void RunOne() {
        Later l = std::move(later.front());
        later.pop_front();
        DrawPipe::recording = true;
        l.task(*this, l.data.data());
        DrawPipe::recording = false;
        ++reached;
    }
    void Progress() {
        if (mode == 1 && !later.empty() && ((++calls * 0x9E3779B97F4A7C15ull) >> 62) == 0) RunOne();
    }
    void RecorderLoop() {
        DrawPipe::recording = true;
        while (true) {
            Later l;
            {
                std::unique_lock lk{pipe_mutex};
                pipe_cv.wait(lk, [&] { return stop || !later.empty(); });
                if (later.empty()) return;
                l = std::move(later.front());
                later.pop_front();
            }
            l.task(*this, l.data.data());
            {
                std::scoped_lock lk{pipe_mutex};
                ++reached;
            }
            pipe_cv.notify_all();
            RunSignals();
        }
    }
    /// Mode 1: whether every queue waits, so that tasks have to run. Asked by the command thread now and then, and true
    /// at a place that does not depend on time: after the last queue, when nothing happened in three rounds.
    bool StandingStill() {
        const bool last = cp->curr_qid + 1 == int(cp->num_mapped_queues);
        const bool alone = cp->num_mapped_queues == 1; // no rounds to tell by: long enough for a few packets that do nothing
        if (!last || !round && !alone) {
            round |= !last;
            return false;
        }
        round = false;
        const u64 now = XXH3_64bits_withSeed(reinterpret_cast<const void *>(clocks - 0xb000), 0xa000, notes.size() * 1000 + cp->num_submits + cp->gfx_reg_checksum);
        still = now == before ? still + 1 : 0;
        before = now;
        if (still < (alone ? 64 : 3)) return false;
        still = 0;
        return true;
    }
    u64 before{}, still{};
    bool round{};
    void DrainDrawPipe(u32 reason = DrawPipe::ReasonRasterizer, u32 line = __builtin_LINE(), const char *function = __builtin_FUNCTION()) {
        if (polite && reason == DrawPipe::ReasonCommands && mode == 1) {
            if (!StandingStill()) return;
            while (!later.empty()) RunOne();
            RunSignals();
            return;
        }
        Note(3, reason, line, NoteText(function));
        if (mode == 1) while (!later.empty()) RunOne();
        if (mode == 2) {
            std::unique_lock lk{pipe_mutex};
            pipe_cv.wait(lk, [&] { return reached == head; });
        }
    }
    bool RunInOrder(OrderedTask task, const void *data, u32 size, u64 toggle = BbToggle::PipelinedTasks) {
        Note(4, size, toggle);
        if (mode == 0) {
            task(*this, static_cast<const u8 *>(data));
            return false;
        }
        Later l{task, {static_cast<const u8 *>(data), static_cast<const u8 *>(data) + size}};
        if (mode == 2) {
            { std::scoped_lock lk{pipe_mutex}; later.push_back(std::move(l)); ++head; }
            pipe_cv.notify_all();
            return true;
        }
        later.push_back(std::move(l));
        ++head;
        Progress();
        return true;
    }
    u64 DrawPipeHead() const { return head; }
    // A queue that waits asks again and again; the tasks get on meanwhile, as they would on their thread.
    bool DrawPipeReached(u64 position) { Note(29, position); Progress(); return reached >= position; }
    bool DrawPipeIdle() const { return reached == head; }
    void RetireSubmission() { Note(5); }
    void NotePendingGpuWrite(VAddr address, u64 size) { Note(6, address, size); }
    void WaitHostCopies() { Note(7); }
    void WaitDeferredSignals() {
        Note(8);
        RunSignals();
    }
    /// The Vulkan recording thread's work.
    void RunSignals() {
        std::scoped_lock lk{signals_mutex};
        for (auto &s : signals) s();
        signals.clear();
    }
    void SignalAfterHostCopies(std::function<void()> signal) {
        Note(9);
        std::scoped_lock lk{signals_mutex};
        signals.push_back(std::move(signal));
    }
    void ProcessDownloadImages() { Note(10); }
    void Finish() { Note(11); }
    u64 Flush() { Note(12); return 0; }
    void OnSubmit() { Note(13); }
    void FillBuffer(VAddr address, u32 num_bytes, u32 value, bool is_gds) { Note(14, address, num_bytes, value, is_gds); }
    void CopyBuffer(VAddr dst, VAddr src, u32 num_bytes, bool dst_gds, bool src_gds) { Note(15, dst, src, num_bytes, dst_gds, src_gds); }
    u32 ReadDataFromGds(u32 offset) { Note(16, offset); return offset * 77 + 5; }
    void ScopeMarker(fmt::string_view text, fmt::format_args args, auto &&func) {
        if (noting) Note(17, NotePacketText(fmt::vformat(text, args)));
        func();
    }
    void ScopeMarkerBegin(const std::string_view &text, bool guest = false) { Note(18, NoteText(text), guest); }
    void ScopeMarkerEnd(bool guest = false) { Note(19, guest); }
    void ScopedMarkerInsertColor(const std::string_view &text, const u32 color, bool guest = false) { Note(20, NoteText(text), color, guest); }
    void State() {
        if (!with_state) return;
        Note(21, cp->gfx_reg_checksum, XXH3_64bits(&cp->pipe_dirty.blocks, sizeof(cp->pipe_dirty.blocks)), cp->pipe_dirty.reset, XXH3_64bits(&cp->regs, sizeof(cp->regs)));
        cp->pipe_dirty.Clear();
    }
    void Draw(bool indexed, u32 first = 0, const PreparedDraw *prepared = nullptr);
    void DrawIndirect(bool indexed, VAddr args, u32 offset, u32 size, u32 most, VAddr count, u16 vertex, u16 instance) {
        Note(22, indexed, args, offset, size, most, count, vertex, instance);
        State();
    }
    void Program() {
        const auto &p = cp->GetCsRegs();
        Note(23, cp->CurrentQueue(), XXH3_64bits(&p, sizeof(p)));
    }
    void DispatchDirect() { Note(24); Program(); Progress(); }
    void DispatchIndirect(VAddr address, u32 offset, u32 size) { Note(25, address, offset, size); Program(); }
    DrawPreparation &GetDrawPreparation() { return *prep; }
};

// ---- draws as a pipeline cache would choose them, from nothing but the registers ----

constexpr u64 Programs = 24;
static u32 *tables; // at the same address for both sides, since descriptors may be read from pointers
constexpr u32 TableWords = 4096;
static Shader::Info templates[Programs];
static u64 attribute_sets[Programs];
struct Rolls {
    u64 x;
    u32 operator()(u32 n) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        return static_cast<u32>(x >> 33) % n;
    }
};
static void MakeTemplates() {
    static bool made = false;
    if (made) return;
    made = true;
    Rolls roll{0x1234567};
    void *const at = reinterpret_cast<void *>(0x480000000);
    VirtualAlloc(at, TableWords * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); // the second side finds the first's
    tables = static_cast<u32 *>(at);
    for (u32 i = 0; i < TableWords; ++i) tables[i] = roll(0x7fffffff);
    // Descriptors of vertex buffers near each other, so that ranges meet.
    for (u32 i = 0; i < 4096; i += 4) {
        tables[i] = 0x10000000 + roll(64) * 0x400;
        tables[i + 1] = 0x20 + (roll(5) * 4 << 16);
        tables[i + 2] = roll(8) * 64;
        const u32 formats[] = {1, 2, 3, 5, 10, 11, 12, 13, 14, 4, 0};
        tables[i + 3] = 0xfac | (roll(8) == 0 ? roll(8) : 7) << 12 | formats[roll(11)] << 15;
    }
    const auto fetch = [&](auto &f, u32 flat) {
        for (auto &v : f.immediates) v = roll(0x7fffffff) * 2 + roll(2);
        for (auto &o : f.offsets) o = roll(40) == 0 ? 0xffff : static_cast<u16>(roll(flat));
        f.load_mask = static_cast<u8>(roll(4) ? 0xff : roll(256));
    };
    for (u64 p = 0; p < Programs; ++p) {
        auto &info = templates[p];
        info.pgm_base = 0x1000000 * (p + 1);
        const u32 flat = 40 + roll(200);
        info.flattened_ud_buf.resize(flat);
        for (u32 i = 0, n = roll(p == 0 ? 41 : 9); i < n; ++i) {
            auto &r = info.buffers.emplace_back();
            fetch(r.sharp_fetch, flat);
            r.buffer_type = static_cast<Shader::BufferType>(roll(5) == 0 ? 1 + roll(3) : 0);
            r.post_op = static_cast<Shader::SharpFetchPostOp>(roll(3));
            r.post_op_dw1_mask = roll(0x10000) << 14;
        }
        for (u32 i = 0, n = roll(p == 1 ? 65 : 13); i < n; ++i) {
            auto &r = info.images.emplace_back();
            fetch(r.sharp_fetch, flat);
            r.is_depth = roll(3) == 0;
            r.is_array = roll(2);
            r.is_written = roll(2);
            r.is_r128 = roll(4) == 0;
            r.post_op = roll(3) ? Shader::SharpFetchPostOp::None : Shader::SharpFetchPostOp::ConvertCubeTo2DArray;
            if (roll(4)) r.sharp_fetch.immediates[3] |= 0x80000000, r.sharp_fetch.load_mask &= ~8;
            if (r.is_depth && roll(2)) r.sharp_fetch.immediates[1] = (r.sharp_fetch.immediates[1] & ~0x03f00000) | (roll(2) ? 2 : 4) << 20, r.sharp_fetch.load_mask &= ~2;
        }
        for (u32 i = 0, n = roll(p == 2 ? 17 : 7); i < n; ++i) {
            auto &r = info.samplers.emplace_back();
            fetch(r.sharp_fetch, flat);
            r.post_op = static_cast<Shader::SharpFetchPostOp>(roll(2) ? 0 : 4 + roll(4));
            r.post_op_tsharp_dw3_off = static_cast<u16>(roll(flat));
        }
    }
}

bool PipelineCache::PrepareGraphicsPipeline(PipelineSelection &sel) {
    thread_local u32 user[Programs][32];
    const u32 *w = sel.regs->reg_array.data();
    // The registers the streams set most.
    const u64 seed = XXH3_64bits(w + 0x2c00, 0x1c0 * 4) ^ XXH3_64bits(w + 0xa000, 0x300 * 4);
    Rolls roll{seed | 1};
    if (roll(16) == 0) return false;
    auto *key = reinterpret_cast<u32 *>(&sel.graphics_key);
    for (u32 i = 0; i < sizeof(sel.graphics_key) / 4; ++i) key[i] = roll(0x7fffffff);
    sel.infos = {};
    sel.fetch_shader.reset();
    const u32 stages = 1 + roll(3), first = roll(Programs);
    for (u32 s = 0; s < stages; ++s) {
        const u32 p = (first + s) % Programs;
        const auto *program = reinterpret_cast<const Program *>(0x5000000ull + p * 0x1000);
        auto &info = sel.worker->infos.try_emplace(program, templates[p]).first->second;
        for (auto &v : info.flattened_ud_buf) v = roll(3) ? roll(0x7fffffff) * 2 + 1 : w[0x2c00 + roll(0x1c0)];
        for (u32 i = 0; i < 32; i += 2) {
            const u64 at = roll(12) == 0 ? 0 : reinterpret_cast<u64>(tables) + roll(700) * 16 + (u64{roll(3)} << 48);
            std::memcpy(&user[p][i], &at, 8);
        }
        if (roll(4) == 0) std::memcpy(&user[p][8], &tables[roll(900) * 4], 32);
        info.user_data = {user[p], 32};
        sel.worker->stages.push_back({program, seed * 3 + p, static_cast<Shader::HwStage>(roll(6)), info.pgm_base, &info.flattened_ud_buf});
        if (s == 0 && roll(9)) {
            sel.infos[static_cast<u32>(Shader::SwStage::Vertex)] = &info;
            if (roll(9)) {
                auto &f = sel.fetch_shader.emplace();
                for (u32 i = 0, n = roll(9); i < n; ++i) {
                    Shader::Gcn::VertexAttribute a{};
                    a.semantic = static_cast<u8>(i);
                    const u32 table = roll(12) * 2; // not 8 to 15, where a descriptor may lie
                    a.sgpr_base = static_cast<u8>(roll(4) == 0 ? 104 : table < 8 ? table : table + 8);
                    a.dword_offset = static_cast<u8>(a.sgpr_base == 104 ? 8 : roll(16) * 4);
                    a.instance_data = static_cast<u8>(roll(4));
                    a.inst_offset = static_cast<u8>(roll(3) * 4);
                    if (roll(6) == 0) a.data_format = static_cast<u8>(10 + roll(5)), a.num_format = 7;
                    f.attributes.push_back(a);
                }
            }
        }
    }
    return true;
}

/// Everything a prepared draw says and points to.
static u64 Digest(const PreparedDraw &d, bool note) {
    u64 h = d.reg_checksum;
    const auto mix = [&](const void *data, size_t bytes) { h = XXH3_64bits_withSeed(data, bytes, h); };
    const auto value = [&](u64 v) { mix(&v, 8); };
    mix(&d.key, sizeof(d.key));
    if (note) Note(30, h);
    value(d.num_stages);
    for (u32 i = 0; i < d.num_stages; ++i) {
        const auto &s = d.stages[i];
        value(reinterpret_cast<u64>(s.program)), value(s.hash), value(static_cast<u64>(s.hw_stage)), value(s.pgm_base), value(s.flat_size);
        mix(s.flat, s.flat_size * 4);
        if (note) Note(31, h);
        value(s.num_images), value(s.num_samplers), value(s.num_buffers);
        mix(s.image_sharps, s.num_images * 32), mix(s.image_hashes, s.num_images * 8);
        mix(s.sampler_sharps, s.num_samplers * 16), mix(s.buffer_sharps, s.num_buffers * 16);
        if (note) Note(32, h);
    }
    const auto &v = d.vertex;
    value(v.valid);
    if (v.valid) {
        value(v.count), value(v.num_ranges), value(v.buffers_hash);
        for (u32 i = 0; i < v.count; ++i) {
            // Not the 4 bytes between the type and the pointer.
            static_assert(sizeof(*v.attributes) == 32 && sizeof(*v.bindings) == 32);
            value(static_cast<u64>(v.attributes[i].sType)), mix(&v.attributes[i].pNext, 24);
            value(static_cast<u64>(v.bindings[i].sType)), mix(&v.bindings[i].pNext, 24);
        }
        if (note) Note(34, h);
        mix(v.buffers, v.count * 16);
        if (note) Note(33, h);
        mix(v.ranges, v.num_ranges * 16);
        u32 with_memory = 0;
        for (u32 i = 0; i < v.count; ++i) with_memory += v.buffers[i].base_address != 0 && v.buffers[i].GetSize() > 0;
        mix(v.range_index, with_memory);
    }
    return h;
}

void Rasterizer::Draw(bool indexed, u32 first, const PreparedDraw *prepared) {
    Note(26, indexed, first);
    State();
    if (wait_ready == 2) {
        while (prepared && prepared->state.load(std::memory_order_acquire) == PreparedDraw::Pending) _mm_pause();
    } else if (wait_ready) {
        for (u64 i = 0; prepared && prepared->state.load(std::memory_order_acquire) == PreparedDraw::Pending && i < 5000; ++i) std::this_thread::sleep_for(std::chrono::microseconds(200));
        const u32 state = prepared ? prepared->state.load(std::memory_order_acquire) : 9;
        known.push_back(state == PreparedDraw::Ready ? Digest(*prepared, true) : state);
        Note(27, state, known.back());
    } else if (compare_known && prepared && prepared->state.load(std::memory_order_acquire) == PreparedDraw::Ready && prepared->reg_checksum == cp->gfx_reg_checksum) {
        ++ready;
        stale += draws >= known.size() || known[draws] != Digest(*prepared, false);
    }
    ++draws;
    prep->Count(prepared != nullptr);
    Progress();
}
} // namespace Vulkan

// BB_COPY_GPU_BUFFERS, which is read once, for each run.
#include "core/emulator_settings.h"
static bool copies = true;
#define IsCopyGpuBuffers() IsVkGuestMarkersEnabled() && false || copies
#ifndef PORTED
#include "video_core/amdgpu/liverpool.cpp"
#include "video_core/renderer_vulkan/vk_draw_prep.cpp"
#else
#include "../glue/liverpool.h"
#include "../glue/draw_prep.h"
#endif

namespace {
AmdGpu::Liverpool *cp;
Vulkan::Rasterizer *r;
Libraries::VideoOut::VideoOutPort *port;
std::mutex hold_mutex;
std::condition_variable hold_cv;
u64 held, idle_before;
} // namespace

// mode: bits 0-1 as Rasterizer::mode, 2 without rasterizer, 3 markers, 4 draws note their state, 5 BB_COPY_GPU_BUFFERS=0
DOORS void DOOR(open)(u64 workers, u64 mode, u64 clock_area) {
    Vulkan::MakeTemplates();
    _putenv_s("BB_PREP_WORKERS", std::to_string(workers).c_str());
    clocks = clock_area, clocks_end = clock_area + 0x1000;
    notes.clear();
    noting = true, polite = false;
    copies = !(mode & 32);
    Platform::IrqC::Instance()->idle = 0;
    // The emulator's is a static object: what its constructor leaves alone is 0.
    static void *place = _aligned_malloc(sizeof(AmdGpu::Liverpool), 64);
    std::memset(place, 0, sizeof(AmdGpu::Liverpool));
    cp = new (place) AmdGpu::Liverpool();
    port = new Libraries::VideoOut::VideoOutPort();
    cp->SetVoPort(port);
    const_cast<bool &>(cp->guest_markers_enabled) = mode & 8;
    r = new Vulkan::Rasterizer();
    r->cp = cp;
    r->mode = mode & 3;
    r->with_state = mode & 16;
    r->prep = std::make_unique<Vulkan::DrawPreparation>(r->cache);
    if (r->mode == 2) r->recorder = std::thread{[] { r->RecorderLoop(); }};
    if (!(mode & 4)) cp->BindRasterizer(r);
}
DOORS void DOOR(close)() {
    cp->~Liverpool();
    if (r->recorder.joinable()) {
        { std::scoped_lock lk{r->pipe_mutex}; r->stop = true; }
        r->pipe_cv.notify_all();
        r->recorder.join();
    }
    delete r;
    delete port;
    cp = nullptr, r = nullptr, port = nullptr;
}
DOORS u64 DOOR(label)(u64 i) { return reinterpret_cast<u64>(&port->buffer_labels[i]); }
/// The command thread stands still until `go`.
DOORS void DOOR(hold)() {
    idle_before = Platform::IrqC::Instance()->idle;
    held = 1;
    cp->SendCommand([] {
        std::unique_lock lk{hold_mutex};
        hold_cv.wait(lk, [] { return held == 0; });
    });
}
DOORS void DOOR(submit)(const u32 *dcb, u64 words, const u32 *ccb, u64 ccb_words) { cp->SubmitGfx({dcb, words}, {ccb, ccb_words}); }
DOORS void DOOR(ring)(u64 base, u32 *read, u64 words, u64 pipe) { cp->asc_queues.insert(VAddr{base}, read, u32(words), u32(pipe)); }
DOORS void DOOR(submit_compute)(u64 queue, const u32 *acb, u64 words) { cp->SubmitAsc(u32(queue), {acb, words}); }
DOORS void DOOR(frame_done)() { cp->SubmitDone(); }
DOORS void DOOR(command)(u64 v) { cp->SendCommand([v] { Note(28, v); }); }
DOORS void DOOR(go)() {
    cp->SendCommand([] { polite = true; });
    { std::scoped_lock lk{hold_mutex}; held = 0; }
    hold_cv.notify_all();
}
/// 1 when everything submitted is done, 0 after `ms` without that.
DOORS u64 DOOR(wait)(u64 ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (Platform::IrqC::Instance()->idle > idle_before && cp->IsGpuIdle()) return 1;
        if (r->mode == 1) {
            if (cp->num_commands == 0) cp->SendCommand([] {});
            std::this_thread::yield();
            continue;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    return 0;
}
DOORS void DOOR(wait_idle)() { cp->WaitGpuIdle(); }
/// The game shows a picture `ms` later: its label is written.
DOORS void DOOR(show)(u64 i, u64 value, u64 ms) {
    std::thread{[=] {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        { std::scoped_lock lk{port->vo_mutex}; port->buffer_labels[i] = value; }
        port->SignalVoLabel();
    }}.detach();
}
DOORS void DOOR(set)(u64 what, u64 v) {
    switch (what) {
    case 0: noting = v; break;
    case 1: if ((r->wait_ready = v)) r->known.clear(); break;
    case 2: r->compare_known = v; break;
    case 3: r->draws = r->ready = r->stale = 0; break;
    case 4: runtime_disabled_optimizations = v; break;
    }
}
DOORS u64 DOOR(get)(u64 what) {
    switch (what) {
    case 0: return reinterpret_cast<u64>(notes.data());
    case 1: return notes.size();
    case 2: return reinterpret_cast<u64>(&cp->regs);
    case 3: return cp->gfx_reg_checksum;
    case 4: return XXH3_64bits(&cp->last_cb_extent, 36);
    case 5: return XXH3_64bits(&cp->pipe_dirty.blocks, sizeof(cp->pipe_dirty.blocks)) + cp->pipe_dirty.reset;
    case 6: { u64 h = 0; for (auto &q : cp->mapped_queues) h = XXH3_64bits_withSeed(&q.cs_state, sizeof(q.cs_state), h); return h; }
    case 7: return cp->indirect_args_addr;
    case 8: return cp->pixel_counter;
    case 9: return u64{cp->cblock.ce_count} << 32 | cp->cblock.de_count;
    case 10: return u64{cp->num_mapped_queues} << 32 | cp->num_submits;
    case 11: return r->draws;
    case 12: return r->ready;
    case 13: return r->stale;
    case 14: { u64 h = 0; for (auto &q : cp->asc_queues) h = XXH3_64bits_withSeed(&q.tmp_dwords, 4, h); return h; }
    }
    return 0;
}
