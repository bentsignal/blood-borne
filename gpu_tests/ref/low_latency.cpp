// Low latency for gpu_tests/low_latency.blood: the original is compiled here once more, in a made-up world with its own
// clock and driver. Blood's version runs in the same world. What each side asks of the driver, how long it sleeps, what
// it returns and what it prints is a text; the texts must be equal.
#include "bbport_present_pacing.h"
#include "bbport_settings.h"
#include "common/logging/log.h"
#include "common/thread.h"
#include "core/emulator_settings.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <windows.h>
#include "present_sim.h"
#define REF extern "C" __declspec(dllexport)

namespace PresentSim {
s64 now;
std::string text;
std::mt19937_64 randoms;
Capture *capture;
u64 Below(u64 n) { return randoms() % n; }
void Note(const char *format, ...) {
    if (capture) capture->Take();
    char line[2048];
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    text.append(line, std::min<size_t>(n, sizeof(line) - 1));
    text += '\n';
}
int Print(const char *format, ...) {
    char line[2048];
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    text.append(line, std::min<size_t>(n, sizeof(line) - 1));
    return n;
}
void Log(const char *file, int line, const char *function, const std::string &message) {
    for (const char *p = file; *p; ++p) if (*p == '/' || *p == '\\') file = p + 1;
    text += fmt::format("log {}:{} {}: {}\n", file, line, function, message);
}

Capture::Capture(bool b) : on(b) {
    if (!on) return;
    capture = this;
    CreatePipe(&read, &write, nullptr, 1 << 20);
    for (const DWORD which : {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) { before[which == STD_ERROR_HANDLE] = GetStdHandle(which); SetStdHandle(which, write); }
}
// What Blood printed since, put where the original's own lines are.
void Capture::Take() {
    DWORD n = 0;
    if (!on || !PeekNamedPipe(read, nullptr, 0, nullptr, &n, nullptr) || n == 0) return;
    std::string s(n, 0);
    ReadFile(read, s.data(), n, &n, nullptr);
    for (size_t at = 0; at < s.size();) {
        size_t end = s.find('\n', at);
        if (end == std::string::npos) end = s.size();
        std::string line = s.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // `GPU [class] <level> file:line function: text`
        if (line.starts_with("GPU [")) line = "log " + line.substr(line.find("> ") + 2);
        text += line + '\n';
        at = end + 1;
    }
}
Capture::~Capture() {
    if (!on) return;
    Take();
    capture = nullptr;
    SetStdHandle(STD_OUTPUT_HANDLE, before[0]);
    SetStdHandle(STD_ERROR_HANDLE, before[1]);
    CloseHandle(read);
    CloseHandle(write);
}

void Env(const char *name, const char *v) { _putenv_s(name, v ? v : ""); SetEnvironmentVariableA(name, v); }

u64 Differ(const std::string &a, const std::string &b, u64 *lines) {
    u64 bad = 0;
    size_t x = 0, y = 0;
    while (x < a.size() || y < b.size()) {
        const size_t p = std::min(a.find('\n', x), a.size()), q = std::min(b.find('\n', y), b.size());
        const std::string l = x < a.size() ? a.substr(x, p - x) : "(nothing)", m = y < b.size() ? b.substr(y, q - y) : "(nothing)";
        if (l != m && ++bad <= 5) std::printf("  line %llu: C++   %s\n            Blood %s\n", (unsigned long long)*lines, l.c_str(), m.c_str());
        ++*lines;
        x = p + 1; y = q + 1;
    }
    std::fflush(stdout);
    return bad;
}
} // namespace PresentSim

namespace std {
struct LowStop {};
struct LowCondition {
    void notify_one() {}
    void wait(auto &, auto pred) { if (!pred()) throw LowStop{}; }
};
struct LowThread {
    LowThread() = default;
    explicit LowThread(auto) { PresentSim::Note("the watcher starts"); }
    void detach() {}
};
} // namespace std
namespace Common {
inline void LowSleepUntil(std::chrono::LowClock::time_point t) {
    PresentSim::Note("sleep %lld", (long long)(t.time_since_epoch().count() - PresentSim::now));
    PresentSim::now = std::max<s64>(PresentSim::now, t.time_since_epoch().count()) + PresentSim::Below(4) / 3 * PresentSim::Below(900000);
}
} // namespace Common

struct Facts {
    VkDevice device;
    PFN_vkCreateSemaphore create_semaphore;
    u32 vendor, reflex, anti_lag, vrr, limit, vblank_hz;
};
static Facts facts;
namespace Vulkan {
struct LowInstance {
    VkDevice GetDevice() const { return facts.device; }
    u32 GetVendorID() const { return facts.vendor; }
    bool IsNvLowLatencyEnabled() const { return facts.reflex; }
    bool IsAmdAntiLagEnabled() const { return facts.anti_lag; }
};
} // namespace Vulkan
static struct {
    bool IsVrr() { return facts.vrr; }
    u32 GetFrameLimit() { return facts.limit; }
    u32 GetVblankFrequency() { return facts.vblank_hz; }
} low_settings;
// The original's, where Blood has the game's.
struct LowSettings {
    std::atomic<int> latency_mode;
    std::atomic<float> latency_ms;
    static LowSettings &Get() { static LowSettings s; return s; }
};
static struct Driver {
    PFN_vkSetLatencyMarkerNV vkSetLatencyMarkerNV;
    PFN_vkAntiLagUpdateAMD vkAntiLagUpdateAMD;
    PFN_vkLatencySleepNV vkLatencySleepNV;
    PFN_vkWaitSemaphores vkWaitSemaphores;
    PFN_vkGetSemaphoreCounterValue vkGetSemaphoreCounterValue;
    PFN_vkSignalSemaphore vkSignalSemaphore;
    PFN_vkSetLatencySleepModeNV vkSetLatencySleepModeNV;
    PFN_vkCreateSemaphore vkCreateSemaphore;
} low_driver;

#undef EmulatorSettings
#undef VULKAN_HPP_DEFAULT_DISPATCHER
#undef LOG_WARNING
#define LOG_WARNING(c, ...) PresentSim::Log(__FILE__, __LINE__, __func__, fmt::format(__VA_ARGS__))
#define VULKAN_HPP_DEFAULT_DISPATCHER low_driver
#define EmulatorSettings low_settings
#define BbSettings LowSettings
#define Instance LowInstance
#define LowLatency LowOriginal
#define steady_clock LowClock
#define condition_variable LowCondition
#define thread LowThread
#define PreciseSleepUntil LowSleepUntil
#define printf LowPrintf
#define static // its settings are read once: here at every call
#include "video_core/renderer_vulkan/vk_low_latency.cpp"
#undef static
#undef printf
#undef thread
#undef condition_variable
#undef steady_clock
#undef Instance

namespace {
namespace L = Vulkan::LowOriginal;
using Clock = std::chrono::LowClock;

// Blood's functions, in the order of gpu.low_latency_ports(), and the watcher's turn.
struct Blood {
    u32 (*wanted)(u32);
    void (*init)(const Facts *);
    const void *(*swapchain_next)();
    void (*swapchain)(u64);
    void (*submitting)();
    void (*not_submitted)();
    void (*submitted)();
    u32 (*state)();
    void (*flip_vblanks)(u32);
    s64 (*present_target)(u64);
    void (*present_shown)(s64);
    u64 (*submit_end)();
    void (*gpu_work)(u64, u64, u64);
    void (*present_start)(u64);
    void (*present_end)(u64);
    void (*watch)(u64, u64, u64);
    void (*watch_one)();
};
struct Side {
    const Blood *b;
    bool Wanted(u32 v) { return b ? b->wanted(v) != 0 : L::Wanted(v); }
    void Init() { if (b) b->init(&facts); else L::Init(Vulkan::LowInstance{}); }
    const void *Next() { return b ? b->swapchain_next() : L::SwapchainCreateNext(); }
    void Swapchain(u64 s) { if (b) b->swapchain(s); else L::OnSwapchain(vk::SwapchainKHR{VkSwapchainKHR(s)}); }
    void Submitting() { if (b) b->submitting(); else L::FrameSubmitting(); }
    void NotSubmitted() { if (b) b->not_submitted(); else L::FrameNotSubmitted(); }
    void Submitted() { if (b) b->submitted(); else L::FrameSubmitted(); }
    u32 State() { return b ? b->state() : u32(L::PacesFrames()) | u32(L::Initialized()) << 1 | u32(L::LimitsVblankPresets()) << 2; }
    void FlipVblanks(u32 n) { if (b) b->flip_vblanks(n); else L::VblanksPerFlip(n); }
    s64 Target(u64 id) { return b ? b->present_target(id) : L::PresentTarget(id).time_since_epoch().count(); }
    void Shown(s64 t) { if (b) b->present_shown(t); else L::PresentShown(Clock::time_point{Clock::duration{t}}); }
    u64 SubmitEnd() { return b ? b->submit_end() : L::RenderSubmitEnd(); }
    void GpuWork(u64 id, u64 s, u64 v) { if (b) b->gpu_work(id, s, v); else L::FrameGpuWork(id, vk::Semaphore{VkSemaphore(s)}, v); }
    void PresentStart(u64 id) { if (b) b->present_start(id); else L::PresentStart(id); }
    void PresentEnd(u64 id) { if (b) b->present_end(id); else L::PresentEnd(id); }
    void Watch(u64 id, u64 s, u64 v) { if (b) b->watch(id, s, v); else L::WatchGpu(id, vk::Semaphore{VkSemaphore(s)}, v); }
    // Everything that waits there.
    void Watches(u32 n) {
        if (b) { while (n--) b->watch_one(); return; }
        try { L::WatchLoop(); } catch (std::LowStop) {}
    }
};

using PresentSim::Below;
using PresentSim::Note;
std::atomic<int> *latency_mode;
std::atomic<float> *latency_ms;
u32 trouble; // calls of the driver that fail, in a thousand
VkResult Answer(VkResult bad) { return Below(1000) < trouble ? bad : VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL Marker(VkDevice d, VkSwapchainKHR s, const VkSetLatencyMarkerInfoNV *i) {
    Note("marker %llx %llx: %u %p %llu %d", u64(d), u64(s), i->sType, i->pNext, i->presentID, i->marker);
}
VKAPI_ATTR void VKAPI_CALL AntiLagUpdate(VkDevice d, const VkAntiLagDataAMD *i) {
    const auto *p = i->pPresentationInfo;
    Note("anti-lag %llx: %u %p %d %u; %u %p %d %llu", u64(d), i->sType, i->pNext, i->mode, i->maxFPS, p->sType, p->pNext, p->stage, p->frameIndex);
    PresentSim::now += Below(3000000);
}
VKAPI_ATTR VkResult VKAPI_CALL LatencySleep(VkDevice d, VkSwapchainKHR s, const VkLatencySleepInfoNV *i) {
    Note("sleep %llx %llx: %u %p %llx %llu", u64(d), u64(s), i->sType, i->pNext, u64(i->signalSemaphore), i->value);
    return Answer(VK_ERROR_UNKNOWN);
}
std::function<void()> meanwhile; // what the other threads do while one waits
VKAPI_ATTR VkResult VKAPI_CALL Wait(VkDevice d, const VkSemaphoreWaitInfo *i, uint64_t timeout) {
    std::string s;
    for (u32 n = 0; n < i->semaphoreCount; ++n) s += fmt::format(" {:x}={}", u64(i->pSemaphores[n]), i->pValues[n]);
    Note("wait %llx: %u %p %u %u%s, %llu", u64(d), i->sType, i->pNext, i->flags, i->semaphoreCount, s.c_str(), timeout);
    const u64 kind = Below(12);
    if (kind == 0) { PresentSim::now += timeout + Below(100000); return VK_TIMEOUT; }
    if (timeout == 1'000'000 && kind < 7) {
        PresentSim::now += timeout + Below(50000);
        if (kind < 5 && meanwhile) std::exchange(meanwhile, nullptr)();
        return VK_TIMEOUT;
    }
    PresentSim::now += Below(std::min<u64>(timeout, Below(20) == 0 ? timeout : 5'000'000) + 1);
    return Answer(VK_ERROR_DEVICE_LOST);
}
VKAPI_ATTR VkResult VKAPI_CALL Counter(VkDevice d, VkSemaphore s, uint64_t *v) {
    *v = Below(2) ? 1ull << 40 : 0;
    Note("counter %llx %llx: %llu", u64(d), u64(s), *v);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL NewSemaphore(VkDevice d, const VkSemaphoreCreateInfo *i, const VkAllocationCallbacks *a, VkSemaphore *s) {
    const auto *t = static_cast<const VkSemaphoreTypeCreateInfo *>(i->pNext);
    Note("new semaphore %llx: %u %u; %u %p %d %llu; %p", u64(d), i->sType, i->flags, t->sType, t->pNext, t->semaphoreType, t->initialValue, a);
    if (Below(1000) < trouble * 20) return VK_ERROR_OUT_OF_HOST_MEMORY;
    *s = VkSemaphore(0x5111);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Signal(VkDevice d, const VkSemaphoreSignalInfo *i) {
    Note("signal %llx: %u %p %llx %llu", u64(d), i->sType, i->pNext, u64(i->semaphore), i->value);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL SleepMode(VkDevice d, VkSwapchainKHR s, const VkLatencySleepModeInfoNV *i) {
    Note("sleep mode %llx %llx: %u %p %u %u %u", u64(d), u64(s), i->sType, i->pNext, i->lowLatencyMode, i->lowLatencyBoost, i->minimumIntervalUs);
    return Answer(VK_ERROR_INITIALIZATION_FAILED);
}
s64 BloodNow() { return PresentSim::now; }
void BloodSleep(s64 t) { Common::LowSleepUntil(Clock::time_point{Clock::duration{t}}); }

struct Run {
    const char *low, *cap, *wake, *pacing, *vblank, *fps, *log;
    u32 vendor, reflex, anti_lag, vrr, limit, hz;
    u64 frame_us;
    u32 trouble;
};
const Run runs[] = {
    {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, "1", 0x10DE, 1, 0, 0, 0, 60, 16000, 0},
    {"off", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0x10DE, 1, 0, 0, 120, 480, 8000, 0},
    {"off", nullptr, nullptr, nullptr, nullptr, nullptr, "1", 0x1002, 0, 1, 1, 117, 480, 8000, 0},
    {"on", nullptr, nullptr, nullptr, nullptr, nullptr, "1", 0x10DE, 1, 0, 0, 120, 480, 7000, 0},
    {"boost", nullptr, nullptr, nullptr, nullptr, nullptr, "1", 0x10DE, 1, 0, 0, 0, 480, 4000, 3},
    {"auto", nullptr, nullptr, nullptr, nullptr, nullptr, "1", 0x10DE, 1, 0, 0, 120, 480, 5000, 3},
    {"auto", nullptr, nullptr, nullptr, nullptr, nullptr, "1", 0x1002, 0, 1, 0, 120, 480, 5000, 3},
    {"auto", nullptr, nullptr, nullptr, nullptr, "60", "1", 0x10DE, 1, 0, 0, 0, 60, 6000, 3},
    {"on", "3.5", nullptr, nullptr, nullptr, "30", "1", 0x10DE, 1, 0, 0, 0, 60, 14000, 20},
    {"on", "0", nullptr, "0", nullptr, "60", "1", 0x10DE, 1, 0, 0, 0, 90, 14000, 3},
    {"on", "x", "0", nullptr, "0", "60", "1", 0x10DE, 1, 0, 0, 0, 90, 14000, 3},
    {"boost", "1", "0", nullptr, nullptr, nullptr, "1", 0x10DE, 1, 0, 0, 240, 480, 3000, 50},
    {"on", nullptr, nullptr, nullptr, nullptr, nullptr, "1", 0x1002, 0, 1, 0, 120, 480, 7000, 0},
    {"on", nullptr, nullptr, "0", nullptr, "90", "1", 0x1002, 0, 1, 0, 0, 90, 9000, 0},
    {"on", nullptr, nullptr, nullptr, nullptr, "junk", "1", 0x8086, 0, 0, 0, 0, 60, 12000, 0},
    {"boost", nullptr, nullptr, nullptr, nullptr, "-5", nullptr, 0x8086, 0, 0, 0, 50, 60, 22000, 0},
    {"auto", nullptr, nullptr, nullptr, nullptr, "45", "1", 0x10DE, 1, 0, 0, 0, 120, 6000, 20},
    {"on", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0x8086, 0, 0, 0, 120, 480, 7000, 0}, // timed afterwards
};

// The game's frames: made, submitted, flipped by the GPU thread, waited for by video out, presented.
void Play(Side side, const Run &r, u32 seed) {
    const auto state = [&] { Note("state %u, mode %d, %a ms", side.State(), latency_mode->load(), latency_ms->load()); };
    PresentSim::Capture capture(side.b != nullptr);
    std::deque<u64> flipped; // as the driver of this test sees them, to be presented
    u64 swapchain = 0, frame = 0, value = 0;
    u32 watched = 0;
    const bool logs = r.log != nullptr;
    state();
    const auto submit = [&] {
        ++frame;
        side.Submitting();
        if (Below(300) == 0) { side.NotSubmitted(); --frame; return; }
        if (Below(400) == 0) { side.NotSubmitted(); side.NotSubmitted(); side.Submitting(); }
        side.Submitted();
        capture.Take();
    };
    const auto flip = [&] {
        const u64 id = side.SubmitEnd();
        ++value;
        side.GpuWork(id, Below(100) == 0 ? 0 : 0x6000 + seed, value);
        Note("flip of %llu", id);
        flipped.push_back(id);
    };
    // Before the device.
    for (u32 i = 0; i < seed % 4; ++i) { submit(); flip(); }
    Note("wanted %d", side.Wanted(r.vendor));
    capture.Take();
    if (logs && side.b) Note("the watcher starts"); // Blood starts none here
    side.Init();
    capture.Take();
    state();
    for (u32 i = 0; i < 9000; ++i) {
        const u64 what = Below(1000);
        if (what < 3 || (swapchain == 0 && what < 100)) {
            side.Swapchain(0);
            const auto *next = static_cast<const VkSwapchainLatencyCreateInfoNV *>(side.Next());
            if (next) Note("chained %u %p %u", next->sType, next->pNext, next->latencyModeEnable); else Note("nothing chained");
            swapchain = 0x7000 + i;
            side.Swapchain(swapchain);
            capture.Take();
        }
        if (what > 990) side.FlipVblanks(u32(Below(4)));
        if (what > 985) state();
        // The game makes a frame, and mostly the GPU thread flips it while the game's thread sleeps.
        PresentSim::now += r.frame_us * 700 + Below(r.frame_us * 600) + (Below(150) == 0 ? 60'000'000 : 0);
        if (Below(5) != 0) meanwhile = [&] { PresentSim::now += Below(300000); flip(); };
        submit();
        if (meanwhile || Below(5) == 0) { meanwhile = nullptr; if (Below(100) != 0) flip(); }
        while (flipped.size() > Below(2)) {
            const u64 id = Below(200) == 0 ? frame + 70 : flipped.front();
            flipped.pop_front();
            const s64 target = side.Target(id);
            Note("target %lld", target ? target - PresentSim::now : -1);
            if (target > PresentSim::now) PresentSim::now = target + (Below(10) == 0 ? Below(1'500'000) : Below(20000));
            side.Shown(target);
            const u64 semaphore = Below(100) == 0 ? 0 : 0x6000 + seed;
            side.Watch(id, semaphore, value);
            if (id && semaphore && logs) watched = std::min(watched + 1, 16u);
            side.PresentStart(id);
            PresentSim::now += Below(900000);
            side.PresentEnd(id);
            capture.Take();
        }
        if (Below(3) == 0 || Below(100) == 0) { if (watched) side.Watches(watched); watched = 0; }
    }
    state();
}
} // namespace

REF u32 ref_ll_runs() { return u32(std::size(runs)); }

// Where Blood has its variables, zeroed for each run, its clock's and its sleep's place in them, its settings, its table of
// Vulkan's functions, and which of them are the driver's.
struct World {
    u8 *variables;
    void **now, **sleep;
    std::atomic<int> *mode;
    std::atomic<float> *ms;
    void **table;
    u64 slots[7];
};
static void Prepare(u32 which, const World *w) {
    const Run &r = runs[which];
    using PresentSim::Env;
    Env("BB_LOW_LATENCY", r.low); Env("BB_REFLEX_CAP", r.cap); Env("BB_REFLEX_GPU_WAKE", r.wake); Env("BB_PRESENT_PACING", r.pacing);
    Env("BB_VBLANK_LIMIT", r.vblank); Env("BB_FPS", r.fps); Env("BB_LATENCY_LOG", which % 2 ? r.log : nullptr); Env("BB_FRAME_STATS", which % 2 ? nullptr : r.log);
    trouble = r.trouble;
    facts = {VkDevice(0xde0), NewSemaphore, r.vendor, r.reflex, r.anti_lag, r.vrr, r.limit, r.hz};
    low_driver = {Marker, AntiLagUpdate, LatencySleep, Wait, Counter, Signal, SleepMode, NewSemaphore};
    for (u32 i = 0; i < 7; ++i) w->table[w->slots[i]] = reinterpret_cast<void **>(&low_driver)[i];
    std::memset(w->variables, 0, 0x3000);
    *w->now = reinterpret_cast<void *>(BloodNow);
    *w->sleep = reinterpret_cast<void *>(BloodSleep);
}
static void Begin(const Blood *b, const World *w) {
    if (!b) {
        std::destroy_at(&L::state);
        std::construct_at(&L::state);
        L::resolved = {};
    }
    meanwhile = nullptr;
    latency_mode = b ? w->mode : &LowSettings::Get().latency_mode;
    latency_ms = b ? w->ms : &LowSettings::Get().latency_ms;
    *latency_mode = 0; *latency_ms = 0;
}
REF u64 ref_ll_run(const Blood *functions, u32 which, u64 *lines, const World *w) {
    Prepare(which, w);
    std::string texts[2];
    for (const Blood *b : {static_cast<const Blood *>(nullptr), functions}) {
        PresentSim::text.clear();
        PresentSim::randoms.seed(which + 1);
        PresentSim::now = 86'400'000'000'000 + which * 1'234'567;
        Begin(b, w);
        Play({b}, runs[which], which);
        texts[b != nullptr] = std::move(PresentSim::text);
    }
    return PresentSim::Differ(texts[0], texts[1], lines);
}

namespace PresentSim {
void LowStart(const void *functions, const void *world, bool reflex) {
    const auto *b = static_cast<const Blood *>(functions);
    const auto *w = static_cast<const World *>(world);
    const u32 which = reflex ? 3 : 17;
    Prepare(which, w);
    Begin(b, w);
    if (reflex && b) Note("the watcher starts"); // Blood starts none here
    Side{b}.Init();
}
u64 LowFrame(const void *functions) {
    Side side{static_cast<const Blood *>(functions)};
    side.Submitting();
    side.Submitted();
    const u64 id = side.SubmitEnd();
    side.GpuWork(id, 0x6000, id);
    return id;
}
} // namespace PresentSim

// Nanoseconds for `n` frames without a log, after a run.
REF u64 ref_ll_time(const Blood *functions, u64 n) {
    Side side{functions};
    const auto start = std::chrono::steady_clock::now();
    for (u64 i = 0; i < n; ++i) {
        PresentSim::now += 7'000'000;
        side.Submitting(); side.Submitted();
        const u64 id = side.SubmitEnd();
        side.GpuWork(id, 0x6000, i);
        side.Shown(side.Target(id));
        side.PresentStart(id); side.PresentEnd(id);
    }
    return (std::chrono::steady_clock::now() - start).count();
}
