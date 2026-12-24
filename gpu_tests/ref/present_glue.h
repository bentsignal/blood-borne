// The port's presenter in the test's world: the classes around it, made up in present_side.h, as the table of functions
// that Blood calls (glue/present_world.h). In the game most of these are Blood's own (`present_do`).
#include "../glue/port_gpu.h"
#include "../glue/present_world.h"
#include "bbport_overlay.h"
#include "core/emulator_settings.h"
#include "sdl_window.h"
#include "video_core/host_shaders/fs_tri_vert.h"
#include "video_core/host_shaders/fsr_easu_comp.h"
#include "video_core/host_shaders/fsr_rcas_comp.h"
#include "video_core/host_shaders/post_process_frag.h"
#include "video_core/renderer_vulkan/vk_checkpoints.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_presenter.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_temporal_upscaler.h"

namespace Vulkan {
namespace {
BLOOD(void, gpu_swapchain_open, (const PresentWorld *world))
BLOOD(void, gpu_swapchain_close, ()) // the passes too
BLOOD(u64, gpu_present_open, ())     // the images' format, and how many << 32
BLOOD(void, gpu_present_ready, ())
BLOOD(void, gpu_present_close, ())
BLOOD(void, gpu_present_hdr, (u32 on))
BLOOD(Frame *, gpu_present_prepare, (const void *attribute, u64 address))
BLOOD(Frame *, gpu_present_blank, (u32 on_present_thread))
BLOOD(void, gpu_present_frame, (Frame *frame, u32 again, u32 of_game))

// What Blood has by its constants.
static_assert(sizeof(SubmitInfo) == 144 && offsetof(SubmitInfo, fence) == 128 && offsetof(SubmitInfo, num_wait_semas) == 136);
static_assert(offsetof(Libraries::VideoOut::BufferAttributeGroup, attrib) == 8);
static_assert(sizeof(Frame) == 152 && sizeof(FrameGenerator::Output) == 16 && FrameGenerator::MaxGenerated == 3);
static_assert(sizeof(std::mutex) == 8);

PresentWorld world;
const Frontend::WindowSDL *shown_in;
u64 Pair(u32 a, u32 b) { return a | u64(b) << 32; }
Scheduler &On(void *scheduler) { return *static_cast<Scheduler *>(scheduler); }
template <typename T> void Shader(T &out, const auto &code) { out = {std::data(code), std::size(code) * sizeof(code[0])}; }
} // namespace

Swapchain::Swapchain(const Instance &instance_, const Frontend::WindowSDL &window_)
    : instance{instance_}, window{window_}, surface{CreateSurface(instance.GetInstance(), window)} {
    static std::string mode;
    mode = EmulatorSettings.GetPresentMode();
    shown_in = &window;
    world.surface = surface;
    world.graphics_family = instance.GetGraphicsQueueFamilyIndex();
    world.present_family = instance.GetPresentQueueFamilyIndex();
    world.graphics_queue = instance.GetGraphicsQueue();
    world.present_queue = instance.GetPresentQueue();
    world.flags = (instance.IsPresentIdEnabled() ? 1 : 0) | (EmulatorSettings.IsHdrAllowed() ? 2 : 0) |
        (EmulatorSettings.IsHdrGammaEnabled() ? 4 : 0) | (EmulatorSettings.IsVrr() ? 8 : 0) |
        (EmulatorSettings.IsVkHostMarkersEnabled() ? 16 : 0) | (EmulatorSettings.IsFsrEnabled() ? 32 : 0) |
        (EmulatorSettings.IsRcasEnabled() ? 64 : 0);
    world.frame_limit = EmulatorSettings.GetFrameLimit();
    world.present_mode = mode.c_str();
    world.window = []() noexcept { return Pair(shown_in->GetWidth(), shown_in->GetHeight()); };
    world.on_hdr_display = []() noexcept -> u64 { return shown_in->IsOnHdrDisplay(); };
    world.refresh_hz = []() noexcept -> u64 { return BbDisplayRefreshHz(); };
    gpu_swapchain_open(&world);
}
Swapchain::~Swapchain() { gpu_swapchain_close(); }

Presenter::Presenter(Frontend::WindowSDL &window_, AmdGpu::Liverpool *liverpool_)
    : window{window_}, liverpool{liverpool_},
      instance{window, EmulatorSettings.GetGpuId(), EmulatorSettings.IsVkValidationEnabled(),
               EmulatorSettings.IsVkCrashDiagnosticEnabled()},
      draw_scheduler{instance, true}, present_scheduler{instance}, flip_scheduler{instance},
      swapchain{instance, window}, runtime{instance, draw_scheduler},
      rasterizer{std::make_unique<Rasterizer>(instance, draw_scheduler, runtime, liverpool)},
      texture_cache{rasterizer->GetTextureCache()} {
    static Presenter *self;
    self = this;
    Shader(world.triangle, FS_TRI_VERT);
    Shader(world.post_process, POST_PROCESS_FRAG);
    Shader(world.easu, FSR_EASU_COMP);
    Shader(world.rcas, FSR_RCAS_COMP);
    world.rcas_attenuation = std::bit_cast<u32>(static_cast<float>(EmulatorSettings.GetRcasAttenuation() / 1000.f));
    world.draw = &draw_scheduler;
    world.present = &present_scheduler;
    world.flip = &flip_scheduler;
    world.submit_lock = &Scheduler::submit_mutex;
    world.end_rendering = [](void *scheduler) noexcept { On(scheduler).EndRendering(); };
    world.commands = [](void *scheduler) noexcept -> VkCommandBuffer { return On(scheduler).CommandBuffer(); };
    world.tick = [](void *scheduler) noexcept { return On(scheduler).CurrentTick(); };
    world.semaphore = [](void *scheduler) noexcept -> VkSemaphore { return On(scheduler).GetWorkSemaphore()->Handle(); };
    world.flush = [](void *scheduler, void *info) noexcept { On(scheduler).Flush(*static_cast<SubmitInfo *>(info)); };
    world.wait = [](void *scheduler, u64 tick) noexcept { On(scheduler).Wait(tick); };
    world.wait_submitted = [](void *scheduler) noexcept { On(scheduler).WaitSubmitted(); };
    world.finish = [](void *scheduler) noexcept { On(scheduler).Finish(); };
    world.set_queue = [](void *scheduler, VkQueue queue) noexcept { On(scheduler).SetExecutionQueue(queue); };
    world.queue = [](void *scheduler) noexcept -> VkQueue { return On(scheduler).ExecutionQueue(); };
    world.later = [](void *scheduler, u64 at_once, void (*function)(const u64 *), const u64 *words) noexcept {
        // Moved in: a UniqueFunction made of a variable only keeps a reference to it.
        auto run = [function, copy = std::array{words[0], words[1], words[2], words[3]}] { function(copy.data()); };
        at_once ? On(scheduler).DeferPriorityOperation(std::move(run)) : On(scheduler).DeferOperation(std::move(run));
    };

    world.display = [](u64 address, u64 *out) noexcept -> u64 {
        TemporalUpscaler::Display display{};
        if (!self->rasterizer->GetUpscaler().DisplayOverride(address, display)) return 0;
        out[0] = u64(VkImage(display.image));
        out[1] = Pair(display.width, display.height);
        return 1;
    };
    world.find = [](const void *attribute, u64 address) noexcept -> u64 {
        auto desc = VideoCore::TextureCache::ImageDesc{*static_cast<const Libraries::VideoOut::BufferAttributeGroup *>(attribute), address};
        const auto id = self->texture_cache.FindImage(desc);
        self->texture_cache.UpdateImage(id);
        return std::bit_cast<u32>(id);
    };
    world.to_copy = [](u64 id, u64 *out) noexcept {
        auto &image = self->texture_cache.GetImage(std::bit_cast<VideoCore::ImageId>(u32(id)));
        self->runtime.Transit(&image, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eTransfer,
                              vk::AccessFlagBits2::eTransferRead);
        self->runtime.FlushBarriers();
        out[0] = u64(VkImage(image.GetImage()));
        out[1] = Pair(image.info.size.width, image.info.size.height);
    };
    world.to_read = [](u64 id, u64 format, u64 *out) noexcept {
        auto &image = self->texture_cache.GetImage(std::bit_cast<VideoCore::ImageId>(u32(id)));
        VideoCore::ImageViewInfo info{};
        info.format = vk::Format(format);
        info.mapping.a = vk::ComponentSwizzle::eOne; // its alpha is not to blend with the UI
        out[0] = u64(VkImageView(*image.FindView(info).image_view));
        out[1] = Pair(image.info.size.width, image.info.size.height);
        self->runtime.Transit(&image, vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eFragmentShader,
                              vk::AccessFlagBits2::eShaderRead);
        self->runtime.FlushBarriers();
    };

    world.wanted = []() noexcept -> u64 { return self->frame_generator->Wanted(); };
    world.wanted_count = []() noexcept -> u64 { return self->frame_generator->WantedCount(); };
    world.overlaps = []() noexcept -> u64 { return FrameGenerator::OverlapWanted(); };
    world.hudless = [](u64 format, u64 *size) noexcept -> VkImageView {
        vk::Extent2D its{};
        const auto view = self->frame_generator->Hudless(vk::Format(format), its);
        *size = Pair(its.width, its.height);
        return view;
    };
    world.generate = [](PresentGenerate *w, const void *outputs) noexcept -> u64 {
        vk::CommandBuffer commands{w->commands};
        const u32 made = self->frame_generator->Generate(commands, w->color, w->color_view, vk::ImageUsageFlags{w->color_usage},
            w->hudless, w->hudless_view, w->width, w->height,
            std::span{static_cast<const FrameGenerator::Output *>(outputs), w->count});
        w->commands = commands;
        return made;
    };
    world.skip = []() noexcept { self->frame_generator->Skip(); };
    world.release = []() noexcept { self->frame_generator->Release(); };
    world.ticket = [](u64 *out) noexcept {
        const auto ticket = self->frame_generator->CompletionTicket();
        out[0] = u64(VkSemaphore(ticket.semaphore));
        out[1] = ticket.tick;
    };
    world.drain = []() noexcept { self->frame_generator->DrainOverlap(); };

    world.overlay_presented = []() noexcept { BbOverlay::NotePresent(); };
    world.overlay_visible = []() noexcept -> u64 { return BbOverlay::Visible(); };
    world.overlay_draw = [](VkCommandBuffer commands, VkImageView view, u64 size) noexcept {
        BbOverlay::Render(commands, view, vk::Extent2D{u32(size), u32(size >> 32)});
    };
    world.next_frame = []() noexcept { Checkpoints::NextFrame(); };
    world.lost = [](const char *where) noexcept { self->instance.ReportDeviceLost(where); };
    world.over_budget = [](const char *what) noexcept { NoteOverBudget(what); };

    const u64 images = gpu_present_open();
    // The menu is drawn over every image shown, generated ones too: its vertices must last as long as one may be drawn.
    BbOverlay::Init(instance, vk::Format(u32(images)), u32(images >> 32) * (FrameGenerator::MaxGenerated + 1));
    frame_generator = std::make_unique<FrameGenerator>(instance, draw_scheduler);
    gpu_present_ready();
    rasterizer->GetUpscaler().SetFrameGenerator(frame_generator.get());
}
Presenter::~Presenter() {
    rasterizer->GetUpscaler().SetFrameGenerator(nullptr);
    gpu_present_close();
}
void Presenter::SetHDR(bool on) { gpu_present_hdr(on); }
Frame *Presenter::PrepareFrame(const Libraries::VideoOut::BufferAttributeGroup &attribute, VAddr address) {
    return gpu_present_prepare(&attribute, address);
}
Frame *Presenter::PrepareBlankFrame(bool on_present_thread) { return gpu_present_blank(on_present_thread); }
void Presenter::Present(Frame *frame, bool again, bool of_game) { gpu_present_frame(frame, again, of_game); }
} // namespace Vulkan
