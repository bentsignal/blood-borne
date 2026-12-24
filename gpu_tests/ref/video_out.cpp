// Video out for gpu_tests/video_out.blood: the original's files are compiled here once more, in a made-up world with its
// own clock, presenter, command thread and event queues. Blood's version runs in the same world through its table
// (gpu_tests/ref/video_out_world.h). What each side does, and when, is a text; the texts must be equal.
#include "bbport_flip_tail.h"
#include "bbport_hang.h"
#include "bbport_present_pacing.h"
#include "bbport_settings.h"
#include "bbport_toggles.h"
#include "common/debug.h"
#include "common/elf_info.h"
#include "common/logging/log.h"
#include "common/polyfill_thread.h"
#include "common/thread.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "core/libraries/kernel/equeue.h"
#include "core/libraries/kernel/time.h"
#include "core/libraries/libs.h"
#include "core/libraries/videoout/video_out.h"
#include "core/libraries/videoout/videoout_error.h"
#include "core/platform.h"
#include "imgui/renderer/imgui_core.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/renderer_vulkan/vk_frame_capture.h"
#include "video_core/renderer_vulkan/vk_low_latency.h"
#include "video_core/renderer_vulkan/vk_presenter.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <random>
#include <string>
#include <thread>
#include <windows.h>
#include "video_out_world.h"
#define REF extern "C" __declspec(dllexport)

REF u64 ref_steady_clock() { return std::chrono::steady_clock::now().time_since_epoch().count(); }
namespace Vulkan {
extern std::atomic<u64> g_bb_compile_ns;
extern std::atomic<u32> g_bb_compiles;
} // namespace Vulkan

namespace Sim {
u64 now;
std::string text;
std::mt19937_64 random;
u64 Below(u64 n) { return random() % n; }
void Note(const char *format, ...) {
    char line[1024];
    va_list args;
    va_start(args, format);
    const int n = std::snprintf(line, sizeof(line), "%llu ", (unsigned long long)now);
    std::vsnprintf(line + n, sizeof(line) - n, format, args);
    va_end(args);
    text += line;
    text += '\n';
}

// What comes to video out from the other threads, in order.
struct Arrival { u64 at; std::function<void()> run; };
std::deque<Arrival> arrivals;
bool in_arrival;
u64 lateness; // of a thread that wakes, at most
void Pass(u64 to) {
    while (!in_arrival && !arrivals.empty() && arrivals.front().at <= to) {
        const auto a = std::move(arrivals.front());
        arrivals.pop_front();
        now = std::max(now, a.at);
        in_arrival = true;
        a.run();
        in_arrival = false;
    }
    now = std::max(now, to);
}
void Sleep(const char *how, u64 until) {
    Note("sleep %s %lld", how, (long long)(until - now));
    Pass(std::max(now, until) + (lateness ? Below(lateness) : 0));
}
// Waits for a signal: true when the time has come.
bool Wait(u64 until) {
    Note("wait %lld", (long long)(until - now));
    if (!arrivals.empty() && arrivals.front().at < until) { Pass(arrivals.front().at); return false; }
    Pass(until);
    return true;
}

struct Config {
    u32 hz, limit;
    bool paces, initialized, limits_presets;
    int log_level;
} config;
std::atomic<int> flip_limit;
Vulkan::Frame frames[8];
u32 next_frame;
u64 latency_ids;
bool hdr;
u32 frame_us = 300, lost_frames;

void *Prepare(const void *group, u64 address) {
    const auto *g = static_cast<const Libraries::VideoOut::BufferAttributeGroup *>(group);
    auto *f = &frames[next_frame++ % 8];
    Note("prepare %u: %ux%u at %llx", next_frame, g->attrib.width, g->attrib.height, (unsigned long long)address);
    return lost_frames && next_frame % lost_frames == 0 ? nullptr : f;
}
void *PrepareBlank() { Note("prepare a blank"); return &frames[next_frame++ % 8]; }
void Present(const void *frame) {
    Note("present %d hdr %d", int(static_cast<const Vulkan::Frame *>(frame) - frames), hdr);
    // What the game and the graphics do meanwhile, for the statistics.
    BbStats::draws += 2000 + Below(500); BbStats::gpu_user_us += Below(7000); BbStats::gpu_sys_us += Below(900);
    BbStats::hot_pages = s64(Below(100)) - 5; BbStats::tracker_faults += Below(100); BbStats::gpu_idle_ns += Below(1000000);
    BbStats::sync_recording_ns += Below(100000); BbStats::host_copies_wait_ns += Below(300000); BbStats::host_copy_waits += Below(4);
    BbStats::host_copies_helped += Below(3); BbStats::copy_threads_wait_ns += Below(90000); BbStats::tick_wait_ns += Below(400000);
    BbStats::reduced_draws += Below(900); BbStats::scene_draws += Below(1500); Vulkan::Scheduler::direct_recordings += Below(3);
    if (Below(20) == 0) { ++Vulkan::g_bb_compiles; Vulkan::g_bb_compile_ns += Below(9000000); }
    auto &site = BbStats::wait_sites[Below(12)];
    if (site.key.load() != 0) { site.ns += Below(3000000); ++site.calls; }
    Pass(now + Below(frame_us * 1000));
}
void PresentBlank() { Note("present a blank"); Pass(now + 50000); }
u64 SubmitEnd() { Note("submit end %llu", (unsigned long long)++latency_ids); return latency_ids; }
void GpuWork(void *frame) { Note("gpu work %llu", (unsigned long long)static_cast<Vulkan::Frame *>(frame)->latency_id); }
u64 PresentTarget(u64 id) {
    const u64 target = now + Below(4000000) - 1000000;
    Note("target %llu: %lld", (unsigned long long)id, (long long)(target - now));
    return target;
}
void *port;
// Runs at the end of the frame's commands, here at once. The label is mostly written by then.
void OnIrq(const std::function<void()> &run, u64 *labels, u64 buffer) {
    if (Below(9) != 0) labels[buffer] = 1;
    run();
}
bool KnownQueue(s64 q) { return q >= 100 && q < 104; }
u64 AddEvent(s64 queue, u64 ident, int filter, int flags, u64 udata) {
    Note("queue %lld: add %llu %d %d %llx", queue, (unsigned long long)ident, filter, flags, (unsigned long long)udata);
    return 1;
}
bool Logs(int level) { return level >= config.log_level; }
void Log(int level, const char *file, int line, const char *function, const std::string &message) {
    for (const char *p = file; *p; ++p) if (*p == '/' || *p == '\\') file = p + 1;
    Note("log %d %s:%d %s: %s", level, file, line, function, message.c_str());
}
} // namespace Sim

namespace std::chrono {
struct SimClock {
    using duration = nanoseconds;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = std::chrono::time_point<SimClock>;
    static constexpr bool is_steady = true;
    static time_point now() { return time_point{duration{Sim::now}}; }
};
} // namespace std::chrono
namespace std::this_thread {
inline void sim_sleep_until(chrono::SimClock::time_point t) { Sim::Sleep("coarse", t.time_since_epoch().count()); }
inline void sim_yield() { Sim::now += 100000; }
} // namespace std::this_thread
namespace std {
inline int SimPrintf(const char *format, ...) {
    char line[2048];
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    Sim::text += line;
    return n;
}
struct SimCondition {
    void *place{};
    void notify_one() {}
    void notify_all() {}
    void wait(auto &, auto pred) { if (!pred()) std::abort(); }
    bool wait_until(auto &lock, chrono::SimClock::time_point until, auto pred) {
        while (!pred()) {
            lock.unlock();
            const bool over = Sim::Wait(until.time_since_epoch().count());
            lock.lock();
            if (over) return pred();
        }
        return true;
    }
};
// Kept, not run: the test runs it.
inline std::function<void(std::stop_token)> sim_thread;
struct SimThread {
    SimThread() = default;
    explicit SimThread(auto f) { sim_thread = f; }
};
} // namespace std
namespace Common {
struct SimTimer {
    std::chrono::nanoseconds target_interval{}, total_wait{};
    std::chrono::SimClock::time_point start_time;
    explicit SimTimer(std::chrono::nanoseconds t) : target_interval(t) {}
    void Start() { // common/thread.cpp
        const auto begin_sleep = std::chrono::SimClock::now();
        if (total_wait.count() > 0) Sim::Sleep("accurate", Sim::now + total_wait.count());
        start_time = std::chrono::SimClock::now();
        total_wait -= start_time - begin_sleep;
    }
    void End() { total_wait += target_interval - (std::chrono::SimClock::now() - start_time); }
    auto GetTotalWait() const { return total_wait; }
};
inline void SimPrecise(std::chrono::SimClock::time_point t) { Sim::Sleep("precise", t.time_since_epoch().count()); }
inline void SimPriority(ThreadPriority) {}
inline void SimName(const char *) {}
namespace Log {
inline bool SimShouldLog(Level level) { return Sim::Logs(int(level)); }
inline void SimWrite(std::string_view, Level level, const char *file, int line, const char *function, std::string &&m) {
    Sim::Log(int(level), file, line, function, m);
}
} // namespace Log
} // namespace Common
namespace Vulkan {
struct SimPresenter {
    void SetHDR(bool on) { Sim::hdr = on; }
    void Present(Frame *frame, bool = false, bool game = true) { if (game) Sim::Present(frame); else Sim::PresentBlank(); }
    Frame *PrepareFrame(const Libraries::VideoOut::BufferAttributeGroup &g, u64 address) { return static_cast<Frame *>(Sim::Prepare(&g, address)); }
    Frame *PrepareBlankFrame(bool present_thread) { return present_thread ? nullptr : static_cast<Frame *>(Sim::PrepareBlank()); }
    Frame *PrepareLastFrame() { return nullptr; }
    void RegisterVideoOutSurface(const Libraries::VideoOut::BufferAttributeGroup &g, u64 address) {
        Sim::Note("surface %u at %llx", g.attrib.pitch_in_pixel, (unsigned long long)address);
    }
    bool IsHDRSupported() { return false; }
    struct { float gamma; } pp;
    auto &GetPPSettingsRef() { return pp; }
};
struct SimCapture {
    static void OnFlip(VAddr a) { Sim::Note("shown %llx", (unsigned long long)a); }
    static void AddDisplayBuffer(VAddr a) { Sim::Note("display buffer %llx", (unsigned long long)a); }
};
namespace SimLatency {
inline bool PacesFrames() { return Sim::config.paces; }
inline bool Initialized() { return Sim::config.initialized; }
inline bool LimitsVblankPresets() { return Sim::config.limits_presets; }
inline u64 RenderSubmitEnd() { return Sim::SubmitEnd(); }
inline void FrameGpuWork(u64 id, vk::Semaphore, u64) { Sim::Note("gpu work %llu", (unsigned long long)id); }
inline auto PresentTarget(u64 id) { return std::chrono::SimClock::time_point{std::chrono::nanoseconds{Sim::PresentTarget(id)}}; }
inline void PresentShown(std::chrono::SimClock::time_point t) { Sim::Note("shown at %lld", (long long)(t.time_since_epoch().count() - Sim::now)); }
inline void VblanksPerFlip(u32 n) { Sim::Note("%u vblanks", n); }
} // namespace SimLatency
} // namespace Vulkan
namespace AmdGpu {
struct SimLiverpool {
    void SetVoPort(Libraries::VideoOut::VideoOutPort *port) { Sim::port = port; Sim::Note("port"); }
    void SendCommand(auto &&f) { f(); }
};
} // namespace AmdGpu
namespace SimHang { inline void OnFlip() { Sim::Note("flip"); } }
struct SimSettings {
    std::atomic<int> &frame_gen_flip_limit = Sim::flip_limit;
    static SimSettings &Get() { static SimSettings s; return s; }
};
struct {
    u32 GetVblankFrequency() { return Sim::config.hz; }
    u32 GetFrameLimit() { return Sim::config.limit; }
    u32 GetInternalScreenWidth() { return 1920; }
    u32 GetInternalScreenHeight() { return 1080; }
} sim_settings;
namespace Platform {
u64 *SimLabels();
u32 sim_buffer;
struct SimIrq {
    static SimIrq *Instance() { static SimIrq i; return &i; }
    void RegisterOnce(InterruptId irq, IrqHandler h) { Sim::OnIrq([=] { h(irq); }, SimLabels(), sim_buffer); }
};
} // namespace Platform
namespace Libraries::Kernel {
struct SimQueue {
    s64 id;
    void AddEvent(EqueueEvent &e) { Sim::AddEvent(id, e.event.ident, int(e.event.filter), int(e.event.flags), u64(e.event.udata)); }
    void TriggerEvent(u64 ident, s16 filter, void *data) { Sim::Note("queue %lld: event %llu %d %llx", id, (unsigned long long)ident, filter, (unsigned long long)data); }
    void RemoveEvent(u64 ident, s16 filter) { Sim::Note("queue %lld: remove %llu %d", id, (unsigned long long)ident, filter); }
};
inline SimQueue *SimGetQueue(s64 id) { static SimQueue q; q.id = id; return Sim::KnownQueue(id) ? &q : nullptr; }
inline u64 SimProcessTime() { return Sim::now / 1000; }
inline u64 SimTsc() { return Sim::now * 3; }
} // namespace Libraries::Kernel

extern std::unique_ptr<Vulkan::SimPresenter> sim_presenter;
extern std::unique_ptr<AmdGpu::SimLiverpool> sim_liverpool;
std::unique_ptr<Vulkan::SimPresenter> sim_presenter = std::make_unique<Vulkan::SimPresenter>();
std::unique_ptr<AmdGpu::SimLiverpool> sim_liverpool = std::make_unique<AmdGpu::SimLiverpool>();

#undef EmulatorSettings
#define EmulatorSettings sim_settings
#define presenter sim_presenter
#define Presenter SimPresenter
#define liverpool sim_liverpool
#define Liverpool SimLiverpool
#define FrameCapture SimCapture
#define LowLatency SimLatency
#define BbHang SimHang
#define BbSettings SimSettings
#define BbFrameRate SimFrameRate
#define bbgpu_frame_rate_patch sim_frame_rate_patch
#define IrqC SimIrq
#define GetEqueue SimGetQueue
#define sceKernelGetProcessTime SimProcessTime
#define sceKernelReadTsc SimTsc
#define steady_clock SimClock
#define sleep_until sim_sleep_until
#define yield sim_yield
#define printf SimPrintf
#define condition_variable SimCondition
#define jthread SimThread
#define AccurateTimer SimTimer
#define PreciseSleepUntil SimPrecise
#define SetCurrentThreadPriority SimPriority
#define SetCurrentThreadName SimName
#define ShouldLog SimShouldLog
#define Write SimWrite
#include "bbport_frame_rate.cpp"
#include "core/libraries/videoout/driver.cpp"
#include "core/libraries/videoout/video_out.cpp"
#undef printf
#undef yield

using namespace Libraries::VideoOut;
u64 *Platform::SimLabels() { return driver->GetPort(1)->buffer_labels.data(); }

// Blood's functions, in the order of gpu.video_out_ports().
struct Blood {
    void (*open)(VideoOutWorld *, u32);
    void (*stop)();
    void (*submit_now)(void *, s32, s64, u32);
    void (*irq)(void *, u32, s64);
    void (*attribute)(void *, u32, u32, u32, u32, u32, u32);
    s32 (*add_flip_event)(s64, s32, void *);
    s32 (*register_buffers)(s32, s32, const void *, s32, const void *);
    s32 (*flip_rate)(s32, s32);
    s32 (*submit)(s32, s32, s32, s64);
    s32 (*status)(s32, void *);
    s32 (*open_port)(s32, s32);
    s32 (*close)(s32);
    s32 (*labels)(s32, uintptr_t *);
    s32 (*submit_eop)(s32, u32, s64);
    void (*frame_rate_patch)(void *, u64);
    u32 (*loop)(u64); // the present thread's
};

namespace {
const Blood *blood;
u64 Counters() {
    using namespace BbStats;
    static const void *at[] = {&Vulkan::g_bb_compiles, &Vulkan::g_bb_compile_ns, &Vulkan::Scheduler::direct_recordings,
        &tracker_faults, &hot_pages, &draws, &gpu_user_us, &gpu_sys_us, &gpu_idle_ns, &sync_recording_ns, &host_copies_wait_ns,
        &host_copy_waits, &host_copies_helped, &copy_threads_wait_ns, &tick_wait_ns, &reduced_draws, &scene_draws, wait_sites};
    return u64(at);
}
VideoOutWorld world = {
    .vblank_hz = [] { return u64(Sim::config.hz); },
    .frame_limit = [] { return u64(Sim::config.limit); },
    .flip_limit = [] { return u64(&Sim::flip_limit); },
    .set_port = [](void *port) { Sim::port = port; Sim::Note("port"); },
    .send_flip = [](void *port, s64 index, s64 arg) { blood->submit_now(port, s32(index), arg, 0); },
    .on_flip_irq = [](void *port, u64 buffer, s64 arg) {
        uintptr_t labels = 0;
        blood->labels(1, &labels);
        Sim::OnIrq([=] { blood->irq(port, u32(buffer), arg); }, reinterpret_cast<u64 *>(labels), buffer);
    },
    .present = [](void *frame, u64 hdr) { Sim::hdr = hdr != 0; Sim::Present(frame); },
    .present_blank = [] { Sim::PresentBlank(); },
    .prepare = [](void *group, u64 address) { return Sim::Prepare(group, address); },
    .prepare_blank = [] { return Sim::PrepareBlank(); },
    .surface = [](void *group, u64 address) -> u64 {
        sim_presenter->RegisterVideoOutSurface(*static_cast<BufferAttributeGroup *>(group), address);
        return 1;
    },
    .capture_buffer = [](u64 address) { Vulkan::SimCapture::AddDisplayBuffer(address); },
    .capture_flip = [](u64 address) { Vulkan::SimCapture::OnFlip(address); },
    .hang_flip = [] { SimHang::OnFlip(); },
    .submit_end = [] { return Sim::SubmitEnd(); },
    .gpu_work = [](void *frame) { Sim::GpuWork(frame); },
    .pacing = [] { return u64(Sim::config.paces) | u64(Sim::config.initialized) << 1 | u64(Sim::config.limits_presets) << 2; },
    .present_target = [](u64 id) { return Sim::PresentTarget(id); },
    .present_shown = [](u64 t) { Sim::Note("shown at %lld", (long long)(t - Sim::now)); },
    .vblanks_per_flip = [](u64 n) { Sim::Note("%u vblanks", u32(n)); },
    .event_add = [](s64 queue, void *udata, void *) -> u64 {
        using Event = Libraries::Kernel::OrbisKernelEvent;
        return Sim::KnownQueue(queue) ? Sim::AddEvent(queue, u64(OrbisVideoOutInternalEventId::Flip), int(Event::Filter::VideoOut), int(Event::Flags::Add), u64(udata)) : 0;
    },
    .event_trigger = [](s64 queue, u64 data) {
        if (auto *q = Libraries::Kernel::SimGetQueue(queue)) q->TriggerEvent(u64(OrbisVideoOutInternalEventId::Flip), Libraries::Kernel::OrbisKernelEvent::Filter::VideoOut, reinterpret_cast<void *>(data));
    },
    .event_remove = [](s64 queue) {
        if (auto *q = Libraries::Kernel::SimGetQueue(queue)) q->RemoveEvent(u64(OrbisVideoOutInternalEventId::Flip), Libraries::Kernel::OrbisKernelEvent::Filter::VideoOut);
    },
    .process_time = [] { return Sim::now / 1000; },
    .tsc = [] { return Sim::now * 3; },
    .logs = [](u64 level) { return u64(Sim::Logs(int(level))); },
    .log = [](u64 level, const char *file, u64 line, const char *function, const char *text) { Sim::Log(int(level), file, int(line), function, text); },
    .sleep_accurate = [](u64 ns) { Sim::Sleep("accurate", Sim::now + ns); },
    .sleep_precise = [](u64 until) { Sim::Sleep("precise", until); },
    .counters = Counters,
    .now = [] { return Sim::now; },
    .sleep = [](u64 until) { Sim::Sleep("coarse", until); },
    .wait = [](void *, void *lock, u64 until) -> u64 {
        ReleaseSRWLockExclusive(static_cast<SRWLOCK *>(lock));
        const bool over = Sim::Wait(until);
        AcquireSRWLockExclusive(static_cast<SRWLOCK *>(lock));
        return over;
    },
    .yield = [] { Sim::now += 100000; },
};

// The game's calls on either side.
struct Side {
    bool b;
    s32 Open(s32 index) { return b ? blood->open_port(0, index) : sceVideoOutOpen(0, 0, index, nullptr); }
    s32 Close() { return b ? blood->close(1) : sceVideoOutClose(1); }
    void Attribute(BufferAttribute *a, u32 f, u32 t, u32 r, u32 w, u32 h, u32 p) {
        if (b) blood->attribute(a, f, t, r, w, h, p); else sceVideoOutSetBufferAttribute(a, PixelFormat(f), t, r, w, h, p);
    }
    s32 Register(s32 handle, s32 first, void *const *at, s32 n, const BufferAttribute *a) {
        return b ? blood->register_buffers(handle, first, at, n, a) : sceVideoOutRegisterBuffers(handle, first, at, n, a);
    }
    s32 AddEvent(s64 q, s32 handle, void *u) { return b ? blood->add_flip_event(q, handle, u) : sceVideoOutAddFlipEvent(q, handle, u); }
    s32 Rate(s32 rate) { return b ? blood->flip_rate(1, rate) : sceVideoOutSetFlipRate(1, rate); }
    s32 Submit(s32 handle, s32 index, s32 mode, s64 arg) { return b ? blood->submit(handle, index, mode, arg) : sceVideoOutSubmitFlip(handle, index, mode, arg); }
    s32 Status(s32 handle, FlipStatus *s) { return b ? blood->status(handle, s) : sceVideoOutGetFlipStatus(handle, s); }
    s32 Labels(s32 handle, uintptr_t *l) { return b ? blood->labels(handle, l) : sceVideoOutGetBufferLabelAddress(handle, l); }
    s32 SubmitEop(s32 handle, u32 buffer, s64 arg) {
        Platform::sim_buffer = buffer;
        return b ? blood->submit_eop(handle, buffer, arg) : sceVideoOutSubmitEopFlip(handle, buffer, 1, arg, nullptr);
    }
    void NoteStatus() {
        FlipStatus s{};
        const s32 r = Status(1, &s);
        const auto *w = reinterpret_cast<const u64 *>(&s);
        Sim::Note("status %x: %llx %llx %llx %llx %llx %llx %llx %llx", r, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
    }
    void NotePort() {
        uintptr_t labels = 0;
        const s32 n = Labels(1, &labels);
        const auto *p = reinterpret_cast<const VideoOutPort *>(labels - offsetof(VideoOutPort, buffer_labels));
        std::string s;
        for (const auto &x : p->buffer_slots) s += fmt::format(" {}:{:x}", x.group_index, x.address_left);
        for (const auto x : p->buffer_labels) s += fmt::format(" {}", x);
        for (const auto &g : p->groups) s += fmt::format(" {}:{}x{}", int(g.is_occupied), g.attrib.width, g.attrib.height);
        Sim::Note("port %d open %d rate %d before %d vblanks %llu;%s", n, p->is_open, p->flip_rate, p->prev_index, p->vblank_status.count, s.c_str());
    }
};

void Begin(u64 seed, const Sim::Config &c) {
    Sim::text.clear();
    Sim::random.seed(seed);
    Sim::now = 1'000'000'000'000 * (seed + 1);
    Sim::config = c;
    Sim::arrivals.clear();
    Sim::next_frame = 0; Sim::latency_ids = 0; Sim::hdr = false; Sim::flip_limit = 0; Sim::lost_frames = 0; Sim::lateness = 0;
    for (auto &f : Sim::frames) f.latency_id = 0;
    BbStats::draws = seed * 100'000'000; BbStats::gpu_user_us = seed * 1'000'000'000; BbStats::gpu_sys_us = 0;
    for (auto *p : {&BbStats::tracker_faults, &BbStats::gpu_idle_ns, &BbStats::sync_recording_ns, &BbStats::host_copies_wait_ns,
             &BbStats::host_copy_waits, &BbStats::host_copies_helped, &BbStats::copy_threads_wait_ns, &BbStats::tick_wait_ns,
             &BbStats::reduced_draws, &BbStats::scene_draws}) *p = 0;
    Vulkan::Scheduler::direct_recordings = 0; Vulkan::g_bb_compiles = 0; Vulkan::g_bb_compile_ns = 0;
    static const char *files[] = {"C:\\a\\one.cpp", "b/two.cpp", "three.cpp"};
    for (u32 i = 0; i < 10; ++i) {
        auto &s = BbStats::wait_sites[i];
        s.key = i == 7 ? ~0ull : i + 1; s.file = files[i % 3]; s.line = 100 + i; s.thread = i % 2 ? GetCurrentThreadId() : 3; s.ns = 0; s.calls = 0;
    }
}

// Standard output of Blood's side goes into the text too.
struct Capture {
    HANDLE before = GetStdHandle(STD_OUTPUT_HANDLE), read{}, write{};
    bool on;
    explicit Capture(bool b) : on(b) { if (on) { CreatePipe(&read, &write, nullptr, 1 << 20); SetStdHandle(STD_OUTPUT_HANDLE, write); } }
    void Take() {
        DWORD n = 0;
        if (!on || !PeekNamedPipe(read, nullptr, 0, nullptr, &n, nullptr) || n == 0) return;
        std::string s(n, 0);
        ReadFile(read, s.data(), n, &n, nullptr);
        Sim::text += s;
    }
    ~Capture() { if (on) { SetStdHandle(STD_OUTPUT_HANDLE, before); CloseHandle(read); CloseHandle(write); } }
};

void Start(Side side) {
    if (side.b) { blood->open(&world, 0); return; }
    driver.reset(); // before the new one: its thread is only noted
    driver = std::make_unique<VideoOutDriver>(1920, 1080);
}

void *const display[16] = {(void *)0x1000, (void *)0x2000, (void *)0x3000, (void *)0x4000, (void *)0x5000, (void *)0x6000};

// The present thread for a while: flips of every kind come at uneven times.
void Schedule(Side side, u32 which, u64 frame_ns, s32 rate, std::function<void()> stop) {
    Start(side);
    BufferAttribute a{};
    auto flip = [side](u64 n) mutable {
        // A full queue ends the program: the game waits long before.
        FlipStatus status;
        side.Status(1, &status);
        if (status.flip_pending_num > 12) { Sim::Note("the queue is long"); return; }
        const u32 kind = Sim::Below(40);
        s32 r;
        if (kind == 0) r = side.Submit(1, -1, 1, s64(n));
        else if (kind < 12) r = side.Submit(1, s32(n % 3), 1, -s64(n));
        else r = side.SubmitEop(1, n % 3, s64(n));
        Sim::Note("submitted %x", r);
        if (n % 5 == 0) side.NoteStatus();
    };
    u64 at = Sim::now + 5'000'000;
    Sim::arrivals.push_back({at, [=]() mutable {
        side.Open(0); side.Rate(rate);
        side.Attribute(&a, 0x80002200, 0, 0, 1920, 1080, 1920);
        side.Register(1, 0, display, 3, &a);
        side.AddEvent(100, 1, (void *)0x77); side.AddEvent(102, 1, nullptr);
    }});
    const u64 end = Sim::now + 12'000'000'000;
    std::mt19937_64 when(which + 7);
    for (u64 n = 1; at < end; ++n) {
        // Mostly even, now and then late, sometimes several at once.
        at += when() % 50 == 0 ? frame_ns * 5 : when() % 30 == 0 ? 1000 : frame_ns * 9 / 10 + when() % (frame_ns / 5);
        Sim::arrivals.push_back({at, [=]() mutable { flip(n); }});
        if (n == 200) Sim::arrivals.push_back({at + 1, [=] { Sim::config.initialized = true; Sim::flip_limit = which % 3 == 2 ? 45 : 0; }});
        if (n == 300) Sim::arrivals.push_back({at + 1, [=]() mutable { side.Rate(rate + 1); Sim::flip_limit = 0; }});
        if (n == 380) Sim::arrivals.push_back({at + 1, [=]() mutable { side.Rate(rate); }});
    }
    Sim::arrivals.push_back({at + 1, [=]() mutable { side.Close(); }});
    Sim::arrivals.push_back({at + 100'000'000, stop});
    // Something to wait for after the end.
    Sim::arrivals.push_back({at + 10'000'000'000, [] {}});
}

void Calls(Side side) {
    Start(side);
    static const u32 formats[] = {0x80000000, 0x80002200, 0x88060000, 0x88000000, 0x88740000, 0xC1060000};
    for (u32 i = 0; i < 4000; ++i) {
        const auto below = Sim::Below;
        const s32 handle = below(10) ? 1 : s32(below(4)) - 1;
        s32 r = 0;
        Sim::now += below(100000);
        switch (below(12)) {
        case 0: r = side.Open(below(4) == 0); break;
        case 1: if (below(6) == 0) r = side.Close(); break;
        case 2: case 3: case 4: {
            BufferAttribute a{};
            side.Attribute(&a, formats[below(6)], below(8) ? below(2) : 2, below(8) == 0, 1920 + below(9) / 8, 1080, 1920);
            if (below(12) == 0) a.reserved0 = 1;
            if (below(12) == 0) a.reserved1 = 1;
            r = side.Register(handle, below(17), below(20) ? display : nullptr, below(6) ? below(4) : 17, below(20) ? &a : nullptr);
            break;
        }
        case 5: r = side.AddEvent(99 + below(6), handle, (void *)below(1000)); break;
        case 6: r = below(3) ? side.Rate(s32(below(4)) - 1) : 0; break;
        case 7: r = below(20) ? (side.NoteStatus(), 0) : side.Status(handle, nullptr); break;
        case 8: { FlipStatus s; r = side.Status(handle, &s); break; }
        case 9: { uintptr_t l = 0; r = side.Labels(handle, &l); if (below(9) == 0) r = side.Labels(handle, nullptr); break; }
        default: r = side.Submit(handle, s32(below(19)) - 2, below(9) ? 1 : 2, s64(Sim::random())); break;
        }
        Sim::Note("%u: %x", i, r);
        if (i % 16 == 0) side.NotePort();
    }
}
} // namespace

struct Run { Sim::Config c; u64 frame_ns; s32 rate; u64 lateness; u32 frame_us, lost; };
static const Run runs[] = {
    {{480, 120, false, false, false, 3}, 8'300'000, 0, 0, 300, 0},          // as game.sh plays
    {{480, 120, false, false, false, 0}, 4'000'000, 0, 700'000, 300, 50},   // more frames than the limit lets through
    {{480, 0, false, false, false, 3}, 2'700'000, 0, 700'000, 300, 0},      // no limit
    {{60, 0, false, false, false, 3}, 16'600'000, 0, 300'000, 300, 0},      // vblanks on the grid
    {{60, 0, false, false, false, 2}, 33'300'000, 1, 300'000, 20000, 0},    // 30 FPS, a slow presenter
    {{240, 0, false, false, false, 3}, 9'000'000, 0, 1'500'000, 300, 0},    // vblanks by the timer
    {{480, 120, true, true, true, 3}, 8'300'000, 0, 700'000, 300, 0},       // low latency
    {{60, 0, true, false, true, 3}, 16'600'000, 0, 700'000, 300, 0},        // low latency on a vblank preset
    {{90, 0, true, false, true, 3}, 11'000'000, 0, 300'000, 300, 9},
};
REF u32 ref_vo_runs() { return u32(std::size(runs)) + 1; }

/// Runs one in the original and in Blood. The number of lines that differ, or that there is only on one side.
REF u64 ref_vo_run(const Blood *functions, u32 which, u64 *lines) {
    blood = functions;
    const auto env = [](const char *name, const char *v) { _putenv_s(name, v); SetEnvironmentVariableA(name, v); };
    env("BB_FRAME_STATS", "1"); env("BB_PRESENT_THREAD", "0");
    std::string texts[2];
    for (const bool b : {false, true}) {
        Side side{b};
        Capture capture(b);
        if (b) {
            // Its variables as they are at the start, but for what the original keeps too.
            uintptr_t labels = 0;
            blood->labels(1, &labels);
            u64 *variables = reinterpret_cast<u64 *>(labels - offsetof(VideoOutPort, buffer_labels) - 0x1000);
            const u64 late_labels = variables[15];
            std::memset(variables, 0, 0x6000);
            variables[15] = late_labels;
        }
        if (which == std::size(runs)) {
            Begin(which, {480, 120, false, false, false, 0});
            Calls(side);
        } else {
            const Run &r = runs[which];
            Begin(which, r.c);
            Sim::lateness = r.lateness; Sim::frame_us = r.frame_us; Sim::lost_frames = r.lost;
            std::stop_source stop;
            Schedule(side, which, r.frame_ns, r.rate, [&stop, b] { if (b) blood->stop(); else stop.request_stop(); });
            if (b) blood->loop(1); else std::sim_thread(stop.get_token());
        }
        side.NotePort();
        capture.Take();
        texts[b] = std::move(Sim::text);
    }
    // The lines Blood prints are at the end of its text, the original's between the others: compared apart.
    std::vector<std::string> kinds[2][2];
    for (int b = 0; b < 2; ++b) {
        for (size_t at = 0; at < texts[b].size();) {
            size_t end = texts[b].find('\n', at);
            if (end == std::string::npos) end = texts[b].size();
            const std::string line = texts[b].substr(at, end - at);
            kinds[b][!line.empty() && line[0] >= '0' && line[0] <= '9'].push_back(line);
            at = end + 1;
        }
    }
    u64 bad = 0;
    *lines = kinds[0][0].size() + kinds[0][1].size();
    for (int k = 0; k < 2; ++k) {
        const auto &a = kinds[0][k], &b = kinds[1][k];
        for (size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
            const std::string x = i < a.size() ? a[i] : "(nothing)", y = i < b.size() ? b[i] : "(nothing)";
            if (x != y && ++bad <= 3) std::printf("  run %u, line %zu:\n    C++   %s\n    Blood %s\n", which, i, x.c_str(), y.c_str());
        }
    }
    if (std::getenv("BB_SHOW")) for (const auto &l : kinds[1][0]) std::printf("  %s\n", l.c_str());
    std::fflush(stdout);
    return bad;
}

// The frame rate's values.
namespace R = SimFrameRate;
static float F(u64 bits) { return std::bit_cast<float>(u32(bits)); }
REF void ref_rate_values(float *out, u64 dt) {
    const auto v = R::ValuesFor(F(dt));
    const float all[] = {v.dt, v.approach30, v.approach10, -v.step, v.step, v.decay08, v.grow12};
    std::memcpy(out, all, sizeof(all));
}
REF void ref_rate_main_step(const unsigned char *image, u64 size, u32 *out) {
    const auto m = R::ReadMainStep(image, size);
    out[0] = u32(m.form); out[1] = std::bit_cast<u32>(m.fixed); out[2] = std::bit_cast<u32>(m.bound);
}
REF u64 ref_rate_step_for(const u32 *m, u64 measured, u64 target) {
    R::MainStep s;
    s.form = decltype(s.form)(m[0]); s.fixed = F(m[1]); s.bound = F(m[2]);
    return std::bit_cast<u32>(R::StepFor(s, F(measured), F(target)));
}
REF u64 ref_rate_redirect(unsigned char *image, u64 site, u64 constant, const void *value) { return R::RedirectOperand(image, site, constant, value); }
REF u64 ref_rate_detour(unsigned char *image, u64 site, unsigned char *stub, const void *value) { return R::DetourStepStore(image, site, stub, value); }
REF void ref_rate_flip() { R::OnFlip(); }
/// Patches one image with the original and one with Blood's function, and compares what they print. 0: the same.
REF u64 ref_rate_patch(const Blood *functions, unsigned char *a, unsigned char *b, u64 size) {
    Sim::text.clear();
    R::PatchImage(a, size);
    const std::string theirs = std::move(Sim::text);
    Sim::text.clear();
    { Capture capture(true); functions->frame_rate_patch(b, size); capture.Take(); }
    if (theirs == Sim::text) return 0;
    std::printf("  C++   %s  Blood %s", theirs.c_str(), Sim::text.c_str());
    std::fflush(stdout);
    return 1;
}
/// The sites and constants, so that the test can write its image: {site, constant} each, and how many.
REF u64 ref_rate_sites(u64 *out) {
    for (const auto &r : R::Redirects) { *out++ = r.site; *out++ = r.constant; }
    return std::size(R::Redirects);
}

REF u64 ref_keep_after_garbage(const u32 *words, u64 count, const u32 *at) {
    const auto kept = BbKeepAfterGarbage({words, count}, at);
    return kept.empty() ? 0 : u64(kept.data());
}
static double D(u64 bits) { return std::bit_cast<double>(bits); }
using Pacer = BbPresentPacing::Pacer;
REF u64 ref_pacer_bytes() { return sizeof(Pacer); }
REF void ref_pacer_new(void *p) { std::memset(p, 0, sizeof(Pacer)); new (p) Pacer; }
REF u64 ref_pacer_show(Pacer *p, u64 start, u64 now, u64 period) { return std::bit_cast<u64>(p->Show(D(start), D(now), D(period))); }
REF void ref_pacer_shown(Pacer *p, u64 now) { p->Shown(D(now)); }
REF u64 ref_pacer_lead(Pacer *p, u64 done, u64 period) { return std::bit_cast<u64>(p->Lead(D(done), D(period))); }
/// `n` frames, for the time.
REF void ref_pacer_time(Pacer *p, u64 n) { for (u64 i = 0; i < n; ++i) { p->Show(i * 8.0, i * 8.0 + 4.0 + i * 37 % 100 / 50.0, 8.0); p->Shown(i * 8.0 + 6.0); } }
REF void ref_rate_time(u64 n) { for (u64 i = 0; i < n; ++i) R::OnFlip(); }
