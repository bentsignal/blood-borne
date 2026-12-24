// The swapchain, the passes and the presenter for gpu_tests/present.blood: what is around them, made up. Included twice,
// before the original (present_original.cpp) and before the port's glue (present_blood.cpp), which both call
// these classes in place of the renderer's. SimVulkan is the name that the namespace Vulkan has there.
#include "bbport_overlay.h"
#include "bbport_settings.h"
#include "common/assert.h"
#include "common/debug.h"
#include "common/elf_info.h"
#include "common/io_file.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/singleton.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "core/libraries/videoout/buffer.h"
#include "imgui/renderer/imgui_core.h"
#include "sdl_window.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/host_shaders/fs_tri_vert.h"
#include "video_core/host_shaders/fsr_easu_comp.h"
#include "video_core/host_shaders/fsr_rcas_comp.h"
#include "video_core/host_shaders/post_process_frag.h"
#include "video_core/renderdoc.h"
#include "video_core/renderer_vulkan/vk_checkpoints.h"
#include "video_core/renderer_vulkan/vk_frame_generation.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_low_latency.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/renderer_vulkan/vk_temporal_upscaler.h"
#include "video_core/texture_cache/image.h"
#include "video_core/texture_cache/texture_cache.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <boost/container/static_vector.hpp>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <memory>
#include <mutex>
#include <queue>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <vk_mem_alloc.h>
#include "present_sim.h"
#ifdef MemoryBarrier
#undef MemoryBarrier
#endif

namespace PresentSim {
/// What both sides find; set anew for each, changed by the steps and by the made-up driver.
struct State {
    s32 width, height; // the window's
    bool on_hdr_display, overlay, upscaled, generates, overlaps, hudless;
    u32 display_width, display_height, count, hz;
    bool hdr, hdr_gamma, vrr, markers, fsr, rcas, present_id;
    int rcas_attenuation;
    const char *present_mode;
    bool one_queue;
    VkSemaphore detached;
    u64 detached_tick;
    u64 made; // handles
    std::mutex submit_lock;
    VmaAllocator allocator;
    BbSettings::Values values;
};
extern State state;
extern bool quiet; // while it is timed
#define NOTE(...) do { if (!PresentSim::quiet) PresentSim::Note(__VA_ARGS__); } while (0)
/// A new handle; the numbers go on.
template <typename T> T New() { return T(0x1000 + ++state.made); }
inline const char *Held() {
    if (!state.submit_lock.try_lock()) return "locked";
    state.submit_lock.unlock();
    return "open";
}

/// One of the two, through what video out calls. A frame is a Vulkan::Frame.
struct Side {
    void (*open)();
    void (*close)();
    void (*hdr)(bool on);
    void *(*prepare)(const void *group, u64 address);
    void *(*blank)(bool on_present_thread);
    void (*present)(void *frame, bool again, bool of_game);
    /// Its number, the size it has and all else; the text of it.
    std::string (*frame)(const void *frame);
    void (*latency_id)(void *frame, u64 id);
    std::atomic<int> *(*frame_gen)(); // its settings, from here on
};
extern const Side original, blood;
} // namespace PresentSim

namespace SimFrontend {
struct WindowSDL {
    s32 GetWidth() const { return PresentSim::state.width; }
    s32 GetHeight() const { return PresentSim::state.height; }
    bool IsOnHdrDisplay() const { return PresentSim::state.on_hdr_display; }
};
} // namespace SimFrontend

namespace SimCore {
using namespace VideoCore;
struct Image {
    struct { struct { u32 width, height; } size; } info;
    struct { u32 vo_surface; } usage;
    u32 number;
    vk::ImageView view;
    struct View { const vk::ImageView *image_view; };
    View FindView(const ImageViewInfo &i) {
        NOTE("view of picture %u: %d %d, %d %d %d %d, %d %d, %u %d", number, int(i.type), int(i.format), int(i.mapping.r), int(i.mapping.g),
             int(i.mapping.b), int(i.mapping.a), i.range.extent.levels, i.range.extent.layers, i.min_lod, i.is_storage);
        view = vk::ImageView{VkImageView(0x900 + number)};
        return {&view};
    }
    vk::Image GetImage() const { return vk::Image{VkImage(0x800 + number)}; }
};
struct TextureCache {
    struct ImageDesc { const Libraries::VideoOut::BufferAttributeGroup &attribute; u64 address; };
    Image images[4];
    ImageId FindImage(ImageDesc &d) {
        const u32 number = u32(d.address >> 24) & 3;
        images[number] = {{{d.attribute.attrib.width, d.attribute.attrib.height}}, {}, number};
        NOTE("find %llx: %u x %u", d.address, d.attribute.attrib.width, d.attribute.attrib.height);
        return ImageId{number};
    }
    void UpdateImage(ImageId id) { NOTE("update picture %u", id.index); }
    Image &GetImage(ImageId id) { return images[id.index]; }
};
} // namespace SimCore

namespace SimOverlay {
void Init(const auto &, vk::Format format, u32 images) { NOTE("menu for format %d, %u images", int(format), images); }
inline void NotePresent() { NOTE("menu: presented"); if (PresentSim::Below(40) == 0) PresentSim::state.overlay ^= 1; }
inline bool Visible() { return PresentSim::state.overlay; }
inline void Render(vk::CommandBuffer c, vk::ImageView v, vk::Extent2D e) { NOTE("menu drawn: %llx %llx %u x %u", u64(VkCommandBuffer(c)), u64(VkImageView(v)), e.width, e.height); }
} // namespace SimOverlay
namespace SimSettings {
using namespace BbSettings;
inline Values &Get() { return PresentSim::state.values; }
} // namespace SimSettings
namespace ImGui::Core { void Initialize(const auto &, const auto &, u32, vk::Format) {} }
inline struct SimEmulator {
    s32 GetGpuId() { return 0; }
    bool IsVkValidationEnabled() { return false; }
    bool IsVkCrashDiagnosticEnabled() { return false; }
    bool IsHdrAllowed() { return PresentSim::state.hdr; }
    bool IsHdrGammaEnabled() { return PresentSim::state.hdr_gamma; }
    bool IsVrr() { return PresentSim::state.vrr; }
    bool IsVkHostMarkersEnabled() { return PresentSim::state.markers; }
    bool IsFsrEnabled() { return PresentSim::state.fsr; }
    bool IsRcasEnabled() { return PresentSim::state.rcas; }
    int GetRcasAttenuation() { return PresentSim::state.rcas_attenuation; }
    u32 GetFrameLimit() { return 117; }
    std::string GetPresentMode() { return PresentSim::state.present_mode; }
} sim_emulator;
namespace std::SimThread {
inline void sleep_for(chrono::nanoseconds n) {
    NOTE("sleep %lld", (long long)n.count());
    PresentSim::now += n.count() + PresentSim::Below(900'000);
}
inline void yield() { PresentSim::now += 1 + PresentSim::Below(200'000); }
} // namespace std::SimThread

namespace Vulkan::LowOriginal { // low_latency.cpp
void OnSwapchain(vk::SwapchainKHR swapchain);
const void *SwapchainCreateNext();
void PresentStart(u64 id);
void PresentEnd(u64 id);
void WatchGpu(u64 id, vk::Semaphore semaphore, u64 value);
} // namespace Vulkan::LowOriginal

namespace SimVulkan {
using namespace Vulkan;
namespace LowLatency = Vulkan::LowOriginal;
using PresentSim::Below;
using PresentSim::state;
namespace Checkpoints { inline void NextFrame() { NOTE("next frame"); } }
inline void NoteOverBudget(const char *what) { NOTE("over the budget: %s", what); }
inline u32 BbDisplayRefreshHz() { return state.hz; }
inline vk::SurfaceKHR CreateSurface(vk::Instance i, const SimFrontend::WindowSDL &) { NOTE("surface of %llx", u64(VkInstance(i))); return VkSurfaceKHR(0x5f0); }

struct Instance {
    Instance(const SimFrontend::WindowSDL &, s32, bool, bool) { NOTE("instance"); }
    ~Instance() { NOTE("no instance"); }
    vk::Instance GetInstance() const { return VkInstance(0x151); }
    vk::PhysicalDevice GetPhysicalDevice() const { return VkPhysicalDevice(0x152); }
    vk::Device GetDevice() const { return VkDevice(0xde0); }
    VmaAllocator GetAllocator() const { return state.allocator; }
    u32 GetGraphicsQueueFamilyIndex() const { return 1; }
    u32 GetPresentQueueFamilyIndex() const { return state.one_queue ? 1 : 2; }
    vk::Queue GetGraphicsQueue() const { return VkQueue(0x961); }
    vk::Queue GetPresentQueue() const { return VkQueue(state.one_queue ? 0x961 : 0x962); }
    bool IsPresentIdEnabled() const { return state.present_id; }
    void ReportDeviceLost(const char *where) const { NOTE("device lost: %s", where); }
};

struct Scheduler {
    static inline std::mutex &submit_mutex = state.submit_lock;
    static inline u32 count;
    u32 number;
    u64 tick = 1, begun = 0;
    vk::Queue on = VkQueue(0x960);
    std::deque<Common::UniqueFunction<void>> later[2];
    explicit Scheduler(const Instance &, bool threaded = false) : number{++count} { NOTE("scheduler %u, %d", number, threaded); }
    ~Scheduler() { Run(0); Run(1); NOTE("no scheduler %u", number); --count; }
    struct Work {
        u32 number;
        vk::Semaphore Handle() const { return VkSemaphore(0x700 + number); }
    } work{number};
    Work *GetWorkSemaphore() { return &work; }
    void Run(u32 which) {
        auto all = std::move(later[which]);
        later[which].clear();
        for (auto &f : all) f();
    }
    void EndRendering() { NOTE("scheduler %u: rendering ends", number); }
    vk::CommandBuffer CommandBuffer() { return VkCommandBuffer(u64(number) << 20 | begun); }
    u64 CurrentTick() const { return tick; }
    void Next() { ++tick; ++begun; }
    void Flush(SubmitInfo &i) {
        if (!PresentSim::quiet) {
            std::string s;
            for (u32 n = 0; n < i.num_wait_semas; ++n) s += fmt::format(" {:x}={}", u64(VkSemaphore(i.wait_semas[n])), i.wait_ticks[n]);
            s += ", signals";
            for (u32 n = 0; n < i.num_signal_semas; ++n) s += fmt::format(" {:x}={}", u64(VkSemaphore(i.signal_semas[n])), i.signal_ticks[n]);
            NOTE("scheduler %u flushes tick %llu, %s: waits%s, fence %llx", number, tick, PresentSim::Held(), s.c_str(), u64(VkFence(i.fence)));
        }
        Next();
        Run(1);
        if (Below(3) == 0) Run(0);
    }
    void Wait(u64 t) { NOTE("scheduler %u waits for %llu", number, t); PresentSim::now += Below(3'000'000); }
    void WaitSubmitted() { NOTE("scheduler %u waits", number); }
    void Finish() { NOTE("scheduler %u finishes", number); Next(); Run(1); Run(0); }
    void SetExecutionQueue(vk::Queue q) { if (on != q) NOTE("scheduler %u on %llx", number, u64(VkQueue(q))); on = q; }
    vk::Queue ExecutionQueue() const { return on; }
    // As the real one takes it: made of a variable, it keeps a reference to that.
    void DeferOperation(Common::UniqueFunction<void> &&f) { later[0].push_back(std::move(f)); }
    void DeferPriorityOperation(Common::UniqueFunction<void> &&f) { later[1].push_back(std::move(f)); }
};

struct Runtime {
    Runtime(const Instance &, Scheduler &) {}
    void Transit(SimCore::Image *i, vk::ImageLayout l, vk::PipelineStageFlags2 s, vk::AccessFlags2 a) {
        NOTE("picture %u to %d, %llx %llx", i->number, int(l), VkFlags64(s), VkFlags64(a));
    }
    void FlushBarriers() { NOTE("barriers"); }
};

struct FrameGenerator {
    static constexpr u32 MaxGenerated = 3;
    static constexpr vk::Format ColorFormat = vk::Format::eR8G8B8A8Unorm;
    struct Output { vk::Image image; vk::ImageView view; };
    struct Completion { vk::Semaphore semaphore; u64 tick; };
    FrameGenerator(const Instance &, Scheduler &s) { NOTE("frame generation on scheduler %u", s.number); }
    ~FrameGenerator() { NOTE("no frame generation"); }
    bool Wanted() const { return state.generates; }
    u32 WantedCount() const { return state.count; }
    static bool OverlapWanted() { return state.overlaps; }
    void Skip() { NOTE("generation: skipped"); state.detached = {}; }
    void Release() { NOTE("generation: released"); }
    void DrainOverlap() { NOTE("generation: drained"); }
    vk::ImageView Hudless(vk::Format f, vk::Extent2D &size) {
        NOTE("generation: picture without the UI, %d", int(f));
        if (!state.hudless) return {};
        size = Below(30) ? vk::Extent2D{state.display_width, state.display_height} : vk::Extent2D{640, 360};
        return VkImageView(0xbad);
    }
    u32 Generate(vk::CommandBuffer &c, vk::Image color, vk::ImageView view, vk::ImageUsageFlags usage, vk::Image hudless, vk::ImageView hudless_view,
                 u32 w, u32 h, std::span<const Output> outputs) {
        std::string s;
        if (!PresentSim::quiet) for (const auto &o : outputs) s += fmt::format(" {:x}/{:x}", u64(VkImage(o.image)), u64(VkImageView(o.view)));
        NOTE("generate in %llx: %llx %llx %x, %llx %llx, %u x %u:%s", u64(VkCommandBuffer(c)), u64(VkImage(color)), u64(VkImageView(view)),
             VkFlags(usage), u64(VkImage(hudless)), u64(VkImageView(hudless_view)), w, h, s.c_str());
        state.detached = {};
        if (state.overlaps && !outputs.empty() && Below(3)) {
            state.detached = VkSemaphore(0x77);
            ++state.detached_tick;
            c = VkCommandBuffer(0x9000000 + state.detached_tick);
        }
        return outputs.empty() || Below(12) == 0 ? 0 : u32(outputs.size());
    }
    Completion CompletionTicket() const { return {state.detached, state.detached_tick}; }
};

struct TemporalUpscaler {
    struct Display { vk::Image image; vk::Format format; u32 width, height; };
    bool DisplayOverride(u64 address, Display &d) {
        NOTE("upscaler's picture for %llx: %d", address, state.upscaled);
        if (state.upscaled) d = {VkImage(0x5ca1e), vk::Format::eR8G8B8A8Unorm, state.display_width, state.display_height};
        return state.upscaled;
    }
    void SetFrameGenerator(FrameGenerator *g) { NOTE("upscaler: %s", g ? "frame generation" : "no frame generation"); }
};
struct Rasterizer {
    SimCore::TextureCache cache;
    TemporalUpscaler upscaler;
    Rasterizer(const Instance &, Scheduler &, Runtime &, AmdGpu::Liverpool *) {}
    SimCore::TextureCache &GetTextureCache() { return cache; }
    TemporalUpscaler &GetUpscaler() { return upscaler; }
};
} // namespace SimVulkan

#undef EmulatorSettings
#undef LOG_DEBUG
#undef LOG_WARNING
#undef LOG_ERROR
#define LOG_DEBUG(c, ...) (void)0
#define LOG_WARNING(c, ...) PresentSim::Log(__FILE__, __LINE__, __func__, fmt::format(__VA_ARGS__))
#define LOG_ERROR(c, ...) PresentSim::Log(__FILE__, __LINE__, __func__, fmt::format(__VA_ARGS__))
#define Vulkan SimVulkan
#define VideoCore SimCore
#define Frontend SimFrontend
#define BbOverlay SimOverlay
#define BbSettings SimSettings
#define EmulatorSettings sim_emulator
#define steady_clock LowClock
#define this_thread SimThread
#define printf LowPrintf
#include "video_core/renderer_vulkan/vk_presenter.h"

namespace SimVulkan {
static SimFrontend::WindowSDL side_window;
static Presenter *side;
static std::string FrameText(const void *frame) {
    const auto &f = *static_cast<const Frame *>(frame);
    std::string s = fmt::format("frame {}: {} x {}, {:x} {:x}, fence {:x}, ready {:x}={}, hdr {}, {} generated, detached {}", f.id, f.width, f.height,
        u64(VkImage(f.image)), u64(VkImageView(f.image_view)), u64(VkFence(f.present_done)), u64(VkSemaphore(f.ready_semaphore)), f.ready_tick,
        f.is_hdr, f.generated_count, f.detached_output);
    for (const auto &g : f.generated) s += fmt::format(" {:x}/{:x}", u64(VkImage(g.image)), u64(VkImageView(g.view)));
    return s;
}
#define PRESENT_SIDE(settings)                                                                                            \
    {[] { side = new Presenter(side_window, nullptr); }, [] { delete side; side = nullptr; }, [](bool on) { side->SetHDR(on); }, \
     [](const void *g, u64 a) -> void * { return side->PrepareFrame(*static_cast<const Libraries::VideoOut::BufferAttributeGroup *>(g), a); }, \
     [](bool on_present_thread) -> void * { return side->PrepareBlankFrame(on_present_thread); },                        \
     [](void *f, bool again, bool of_game) { side->Present(static_cast<Frame *>(f), again, of_game); }, FrameText,       \
     [](void *f, u64 id) { static_cast<Frame *>(f)->latency_id = id; }, settings}
} // namespace SimVulkan
