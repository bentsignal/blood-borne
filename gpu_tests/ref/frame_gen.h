// Frame generation and DLSS for gpu_tests/frame_gen.blood: the last part of upscaler.cpp, whose small game, hooks and
// traces it uses. Each case runs once with the original and once with Blood's, each with a scheduler of its own.
#include <d3d12.h>
#include <winternl.h>
#include "ffx_vk_fsr3_3_1_5_bridge.h"
#include "../../old/gpu/fg401_dx12/fg401_support.h"
Fg401Support ProbeFg401Any(const uint8_t luid[8], uint32_t version);

namespace {
// Blood's functions, by number: gpu_tests/frame_gen.blood.
enum FgCall { SchedNew, SchedFree, SchedCommands, SchedFinish, GenNew, GenFree, GenAsk, GenBegin, GenEnd, GenPicture, GenInner, DlssNames, DlssOpen, DlssOff, DlssState, UpHas, UpCreate, UpEvaluate, UpRelease, UpQuality, Probe };
u64 (*fg_blood)(u32, const u64 *);
template <typename... A> u64 Fg(FgCall f, A... a) {
    const u64 words[] = {u64(a)..., 0};
    std::memcpy(static_cast<void *>(blood_settings), static_cast<void *>(&BbSettings::Get()), sizeof(Settings));
    const u64 r = fg_blood(f, words);
    std::memcpy(static_cast<void *>(&BbSettings::Get()), static_cast<void *>(blood_settings), sizeof(Settings));
    return r;
}
bool EnvSet(const char *name) { const char *v = std::getenv(name); return v && *v && *v != '0'; }

// ---- a device with a second queue that shares with DirectX 12, as an RX 9000's is made: this GPU can do both

PFN_vkGetInstanceProcAddr driver_get;
VkInstance driver_instance;
VkResult VKAPI_CALL OnDevice(VkPhysicalDevice p, const VkDeviceCreateInfo *c, const VkAllocationCallbacks *a, VkDevice *out) {
    VkDeviceCreateInfo info = *c;
    std::vector<VkDeviceQueueCreateInfo> queues(c->pQueueCreateInfos, c->pQueueCreateInfos + c->queueCreateInfoCount);
    const float priorities[2] = {1, 1};
    queues[0].queueCount = 2;
    queues[0].pQueuePriorities = priorities;
    info.pQueueCreateInfos = queues.data();
    std::vector<const char *> list(c->ppEnabledExtensionNames, c->ppEnabledExtensionNames + c->enabledExtensionCount);
    for (const char *more : {"VK_KHR_external_memory_win32", "VK_KHR_external_semaphore_win32"})
        if (std::ranges::none_of(list, [&](const char *n) { return !std::strcmp(n, more); })) list.push_back(more);
    info.ppEnabledExtensionNames = list.data();
    info.enabledExtensionCount = u32(list.size());
    return PFN_vkCreateDevice(driver_get(driver_instance, "vkCreateDevice"))(p, &info, a, out);
}
PFN_vkVoidFunction VKAPI_CALL DriverGet(VkInstance i, const char *name) {
    if (!std::strcmp(name, "vkCreateDevice")) { driver_instance = i; return PFN_vkVoidFunction(&OnDevice); }
    return driver_get(i, name);
}
decltype(&GetProcAddress) find; // the real one: this DLL's own import is OnProc then
FARPROC WINAPI OnProc(HMODULE m, const char *name) {
    const auto at = find(m, name);
    if (u64(name) < 0x10000 || std::strcmp(name, "vkGetInstanceProcAddr")) return at;
    driver_get = PFN_vkGetInstanceProcAddr(at);
    return FARPROC(&DriverGet);
}
// Puts `f` where `module` calls `name` of another DLL.
bool Import(HMODULE module, const char *name, void *f) {
    auto *base = reinterpret_cast<u8 *>(module);
    const auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const auto at = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    bool found = false;
    for (auto *d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + at); at && d->Name; ++d) {
        auto *list = reinterpret_cast<IMAGE_THUNK_DATA *>(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        auto **own = reinterpret_cast<void **>(base + d->FirstThunk);
        for (; list->u1.AddressOfData; ++list, ++own) {
            if (IMAGE_SNAP_BY_ORDINAL(list->u1.Ordinal) || std::strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + list->u1.AddressOfData)->Name, name)) continue;
            DWORD old;
            VirtualProtect(own, 8, PAGE_READWRITE, &old);
            *own = f;
            found = true;
        }
    }
    if (!found) std::printf("  no import %s\n", name);
    return found;
}

// ---- more of what is recorded

void VKAPI_CALL FgFromBuffer(VkCommandBuffer cmd, VkBuffer from, VkImage to, VkImageLayout l, u32 n, const VkBufferImageCopy *r) {
    static const auto real = Real<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage");
    {
        HOOKED for (u32 i = 0; i < n; ++i)
            Note(trace->commands, "from buffer to {} in {}: {} rows {} {}, {:x} {}+{} at {} {}, {}x{}", Name(u64(to)), u32(l), r[i].bufferOffset, r[i].bufferRowLength, r[i].bufferImageHeight, r[i].imageSubresource.aspectMask,
                 r[i].imageSubresource.baseArrayLayer, r[i].imageSubresource.layerCount, r[i].imageOffset.x, r[i].imageOffset.y, r[i].imageExtent.width, r[i].imageExtent.height);
    }
    real(cmd, from, to, l, n, r);
}
// With what the upscaler's leaves out.
void VKAPI_CALL OnBarrierToo(VkCommandBuffer cmd, const VkDependencyInfo *c) {
    {
        HOOKED for (u32 i = 0; i < c->bufferMemoryBarrierCount; ++i) {
            const auto &b = c->pBufferMemoryBarriers[i];
            Note(trace->commands, "buffer {:x} {:x} to {:x} {:x}, queues {} {}, {} {:x}", b.srcStageMask, b.srcAccessMask, b.dstStageMask, b.dstAccessMask, b.srcQueueFamilyIndex, b.dstQueueFamilyIndex, b.offset, b.size);
        }
    }
    OnBarrier(cmd, c);
}
void VKAPI_CALL OnToBufferToo(VkCommandBuffer cmd, VkImage from, VkImageLayout l, VkBuffer to, u32 n, const VkBufferImageCopy *r) {
    { HOOKED for (u32 i = 0; i < n; ++i) Note(trace->commands, "at {}, rows {} {}", r[i].bufferOffset, r[i].bufferRowLength, r[i].bufferImageHeight); }
    OnToBuffer(cmd, from, l, to, n, r);
}
// Semaphores that end soon would leave their numbers to others: only the values count.
VkResult VKAPI_CALL FgSubmit(VkQueue q, u32 n, const VkSubmitInfo *s, VkFence f) {
    static const auto real = Real<PFN_vkQueueSubmit>("vkQueueSubmit");
    {
        HOOKED for (u32 i = 0; i < n; ++i) {
            std::string text = fmt::format("submit to the {} queue: {} lists", q == VkQueue(instance->GetGraphicsQueue()) ? "first" : "second", s[i].commandBufferCount);
            for (auto *x = static_cast<const VkBaseInStructure *>(s[i].pNext); x; x = x->pNext) {
                if (x->sType != VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) continue;
                const auto &t = *reinterpret_cast<const VkTimelineSemaphoreSubmitInfo *>(x);
                for (u32 k = 0; k < s[i].waitSemaphoreCount; ++k) text += fmt::format(", waits for {} in {:x}", t.pWaitSemaphoreValues[k], s[i].pWaitDstStageMask[k]);
                for (u32 k = 0; k < s[i].signalSemaphoreCount; ++k) text += fmt::format(", signals {}", t.pSignalSemaphoreValues[k]);
            }
            Note(trace->commands, "{}", text);
        }
    }
    return real(q, n, s, f);
}
VkResult VKAPI_CALL OnImageToo(VkDevice d, const VkImageCreateInfo *c, const VkAllocationCallbacks *a, VkImage *out) {
    const auto r = OnImage(d, c, a, out);
    HOOKED {
        u32 outside = 0;
        for (auto *n = static_cast<const VkBaseInStructure *>(c->pNext); n; n = n->pNext)
            if (n->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO) outside = reinterpret_cast<const VkExternalMemoryImageCreateInfo *>(n)->handleTypes;
        Note(trace->made, "image {:x} {}x{}x{} format {} mips {} layers {} samples {} tiling {} usage {:x} sharing {} layout {} outside {:x}", c->flags, c->extent.width, c->extent.height, c->extent.depth, u32(c->format), c->mipLevels,
             c->arrayLayers, u32(c->samples), u32(c->tiling), c->usage, u32(c->sharingMode), u32(c->initialLayout), outside);
    }
    return r;
}
VkResult VKAPI_CALL FgAllocate(VkDevice d, const VkMemoryAllocateInfo *c, const VkAllocationCallbacks *a, VkDeviceMemory *out) {
    static const auto real = Real<PFN_vkAllocateMemory>("vkAllocateMemory");
    HOOKED {
        std::string text = fmt::format("memory {} type {}", c->allocationSize, c->memoryTypeIndex);
        for (auto *n = static_cast<const VkBaseInStructure *>(c->pNext); n; n = n->pNext) {
            if (n->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR) text += fmt::format(" shared {:x}", u32(reinterpret_cast<const VkImportMemoryWin32HandleInfoKHR *>(n)->handleType));
            if (n->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO) {
                const auto &x = *reinterpret_cast<const VkMemoryDedicatedAllocateInfo *>(n);
                text += x.image ? " for an image" : x.buffer ? " for a buffer" : " for none";
            }
        }
        Note(trace->made, "{}", text);
    }
    return real(d, c, a, out);
}
VkResult VKAPI_CALL OnFence(VkDevice d, const VkImportSemaphoreWin32HandleInfoKHR *c) {
    static const auto real = Real<PFN_vkImportSemaphoreWin32HandleKHR>("vkImportSemaphoreWin32HandleKHR");
    { HOOKED Note(trace->made, "fence type {:x} flags {:x}", u32(c->handleType), c->flags); }
    return real(d, c);
}
const Hook fg_hooks[] = {
    {"vkCmdCopyBufferToImage", PFN_vkVoidFunction(&FgFromBuffer)}, {"vkCmdPipelineBarrier2", PFN_vkVoidFunction(&OnBarrierToo)}, {"vkCmdPipelineBarrier2KHR", PFN_vkVoidFunction(&OnBarrierToo)},
    {"vkCmdCopyImageToBuffer", PFN_vkVoidFunction(&OnToBufferToo)}, {"vkQueueSubmit", PFN_vkVoidFunction(&FgSubmit)}, {"vkCreateImage", PFN_vkVoidFunction(&OnImageToo)},
    {"vkAllocateMemory", PFN_vkVoidFunction(&FgAllocate)}, {"vkImportSemaphoreWin32HandleKHR", PFN_vkVoidFunction(&OnFence)},
};
PFN_vkVoidFunction VKAPI_CALL FgDeviceProc(VkDevice d, const char *name) {
    for (const auto &h : fg_hooks) if (!std::strcmp(h.name, name)) return h.own;
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return PFN_vkVoidFunction(&FgDeviceProc); // Blood asks it for itself, too
    return DeviceProc(d, name);
}
PFN_vkVoidFunction VKAPI_CALL FgInstanceProc(VkInstance i, const char *name) {
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return PFN_vkVoidFunction(&FgDeviceProc);
    return VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(i, name);
}
std::string fail_fsr3; // which function of FSR 3.1's library fails
void FgImage(const char *name, const FfxVkFsr3_3_1_6FrameGenerationImage &i) {
    std::printf("  %s 0x%llx format %d %ux%u layout %d usage %x\n", name, u64(i.image), i.format, i.width, i.height, i.layout, i.usage);
}
// Times are never the same twice, and FSR 3.1 looks at them.
const char *Time(float ms) { return ms > 0 && ms < 200 ? "given" : "wrong"; }
constexpr float SameTime = 16.6f;
} // namespace

// ---- FSR 3.1's library, as both sides call it

extern "C" {
FfxVkFsr3_3_1_6FrameGenerationResult FgCreate(const FfxVkFsr3_3_1_6FrameGenerationCreateInfo *c, FfxVkFsr3_3_1_6FrameGenerationContext **out) {
    std::printf("FSR 3.1: create %d %d %ux%u to %ux%u format %d, was %d\n", c->physicalDevice == VkPhysicalDevice(instance->GetPhysicalDevice()), c->device == VkDevice(instance->GetDevice()), c->maxRenderWidth, c->maxRenderHeight,
                c->displayWidth, c->displayHeight, c->colorFormat, *out != nullptr);
    if (fail_fsr3 == "create") return FFX_VK_FSR3_3_1_6_FRAMEGEN_ERROR_BACKEND;
    return ffxVkFsr3_3_1_6FrameGenerationContextCreate(c, out);
}
void FgDestroy(FfxVkFsr3_3_1_6FrameGenerationContext *c) { std::printf("FSR 3.1: destroy\n"); ffxVkFsr3_3_1_6FrameGenerationContextDestroy(c); }
FfxVkFsr3_3_1_6FrameGenerationResult FgMemory(FfxVkFsr3_3_1_6FrameGenerationContext *c, FfxVkFsr3_3_1_6FrameGenerationMemoryUsage *out) { return ffxVkFsr3_3_1_6FrameGenerationContextGetMemoryUsage(c, out); }
FfxVkFsr3_3_1_6FrameGenerationResult FgPrepare(FfxVkFsr3_3_1_6FrameGenerationContext *c, const FfxVkFsr3_3_1_6FrameGenerationPrepareInfo *p) {
    std::printf("FSR 3.1: prepare %ux%u jitter %g %g scale %g %g time %s light %g %g transfer %d near %g far %g meters %g fov %g at %g %g %g up %g %g %g right %g %g %g forward %g %g %g frame %llu reset %u\n", p->renderWidth, p->renderHeight,
                p->jitterOffsetX, p->jitterOffsetY, p->motionVectorScaleX, p->motionVectorScaleY, Time(p->frameTimeMilliseconds), p->minLuminance, p->maxLuminance, p->transferFunction, p->cameraNear, p->cameraFar, p->viewSpaceToMeters,
                p->cameraVerticalFovRadians, p->cameraPosition[0], p->cameraPosition[1], p->cameraPosition[2], p->cameraUp[0], p->cameraUp[1], p->cameraUp[2], p->cameraRight[0], p->cameraRight[1], p->cameraRight[2], p->cameraForward[0],
                p->cameraForward[1], p->cameraForward[2], (unsigned long long)p->frameId, p->reset);
    FgImage("color", p->color); FgImage("depth", p->depth); FgImage("motion", p->motionVectors);
    if (fail_fsr3 == "prepare") return FFX_VK_FSR3_3_1_6_FRAMEGEN_ERROR_BACKEND;
    auto same = *p;
    same.frameTimeMilliseconds = SameTime;
    return ffxVkFsr3_3_1_6FrameGenerationContextRecordPrepare(c, &same);
}
FfxVkFsr3_3_1_6FrameGenerationResult FgDispatch(FfxVkFsr3_3_1_6FrameGenerationContext *c, const FfxVkFsr3_3_1_6FrameGenerationDispatchInfo *p) {
    std::printf("FSR 3.1: dispatch %ux%u part %u %u %u %u time %s near %g far %g meters %g fov %g light %g %g transfer %d frame %llu reset %u\n", p->displayWidth, p->displayHeight, p->interpolationX, p->interpolationY, p->interpolationWidth,
                p->interpolationHeight, Time(p->frameTimeMilliseconds), p->cameraNear, p->cameraFar, p->viewSpaceToMeters, p->cameraVerticalFovRadians, p->minLuminance, p->maxLuminance, p->transferFunction, (unsigned long long)p->frameId, p->reset);
    FgImage("color", p->color); FgImage("output", p->output); FgImage("distortion", p->distortionField);
    if (fail_fsr3 == "dispatch") return FFX_VK_FSR3_3_1_6_FRAMEGEN_ERROR_BACKEND;
    auto same = *p;
    same.frameTimeMilliseconds = SameTime;
    return ffxVkFsr3_3_1_6FrameGenerationContextRecordDispatch(c, &same);
}
FfxVkFsr3_3_1_6FrameGenerationResult FgRetire(FfxVkFsr3_3_1_6FrameGenerationContext *c, uint64_t frame) {
    std::printf("FSR 3.1: retire %llu\n", (unsigned long long)frame);
    return ffxVkFsr3_3_1_6FrameGenerationContextRetireFrame(c, frame);
}
}

namespace {
// ---- a generator and its scheduler, of one side

struct Maker {
    // The presenter's numbers (gpu/present_world.blood).
    enum : u32 { PwWanted = 312, PwWantedCount = 320, PwOverlaps = 328, PwHudless = 336, PwGenerate = 344, PwSkip = 352, PwRelease = 360, PwTicket = 368, PwDrain = 376 };
    bool blood;
    Scheduler *s{};
    FrameGenerator *g{};
    u64 bs{}, bg{};
    explicit Maker(bool blood_) : blood{blood_} {
        if (blood) { bs = Fg(SchedNew, instance); bg = Fg(GenNew, instance, bs); }
        else { s = new Scheduler{*instance, true}; g = new FrameGenerator{*instance, *s}; }
    }
    ~Maker() {
        Finish();
        if (blood) { Fg(GenFree, bg); Fg(SchedFree, bs); } else { delete g; delete s; }
    }
    vk::CommandBuffer Commands() { return blood ? vk::CommandBuffer(VkCommandBuffer(Fg(SchedCommands, bs))) : s->CommandBuffer(); }
    void Finish() { if (blood) Fg(SchedFinish, bs); else s->Finish(); }
    u64 Ask(u32 what, u64 a = 0, u64 b = 0) { return Fg(GenAsk, what, a, b); }
    bool Wanted() { return blood ? Ask(PwWanted) != 0 : g->Wanted(); }
    u32 Count() { return blood ? u32(Ask(PwWantedCount)) : g->WantedCount(); }
    bool Overlaps() { return blood ? Ask(PwOverlaps) != 0 : FrameGenerator::OverlapWanted(); }
    void Skip() { if (blood) Ask(PwSkip); else g->Skip(); }
    void Release() { if (blood) Ask(PwRelease); else g->Release(); }
    void Drain() { if (blood) Ask(PwDrain); else g->DrainOverlap(); }
    vk::ImageView Begin(vk::CommandBuffer cmd, vk::ImageView depth, u32 w, u32 h) {
        return blood ? vk::ImageView(VkImageView(Fg(GenBegin, bg, VkCommandBuffer(cmd), VkImageView(depth), w, h))) : g->BeginCapture(cmd, depth, w, h);
    }
    void End(vk::CommandBuffer cmd, std::array<float, 2> jitter, bool valid, const FrameGenCamera &camera) {
        if (blood) Fg(GenEnd, bg, VkCommandBuffer(cmd), jitter.data(), valid, &camera); else g->EndCapture(cmd, jitter, valid, camera);
    }
    void Picture(vk::CommandBuffer cmd, vk::Image source, vk::Format format, u32 w, u32 h) {
        if (blood) Fg(GenPicture, bg, VkCommandBuffer(cmd), VkImage(source), u32(format), w, h); else g->CaptureHudless(cmd, source, format, w, h);
    }
    vk::ImageView Hudless(vk::Format format, vk::Extent2D &size) { return blood ? vk::ImageView(VkImageView(Ask(PwHudless, u64(format), u64(&size)))) : g->Hudless(format, size); }
    // PresentGenerate of gpu/presenter_generate.blood.
    struct What { VkCommandBuffer commands; VkImage color; VkImageView color_view; VkImage hudless; VkImageView hudless_view; u32 usage, width, height, count; };
    u32 Generate(vk::CommandBuffer &cmd, vk::Image color, vk::ImageView color_view, vk::ImageUsageFlags usage, vk::Image hudless, vk::ImageView hudless_view, u32 w, u32 h, std::span<const FrameGenerator::Output> outputs) {
        if (!blood) return g->Generate(cmd, color, color_view, usage, hudless, hudless_view, w, h, outputs);
        What what{cmd, color, color_view, hudless, hudless_view, u32(usage), w, h, u32(outputs.size())};
        const u64 made = Ask(PwGenerate, u64(&what), u64(outputs.data()));
        cmd = what.commands;
        return u32(made);
    }
    FrameGenerator::Completion Ticket() {
        if (!blood) return g->CompletionTicket();
        u64 t[2]{};
        Ask(PwTicket, u64(&t[0]));
        return {vk::Semaphore(VkSemaphore(t[0])), t[1]};
    }
    // What is inside, in the order of gpu_tests/frame_gen.blood.
    enum { Depth, Motion, Hud, Width, Height, HudFormat, HudWidth, HudHeight, HasHud, Captured, Reset, With, Provider, Changes, Jitter, Context, FrameId, Pending, Views, Other, Inverted, CameraHash, InnerCount };
    std::array<u64, InnerCount> Inner() {
        std::array<u64, InnerCount> v{};
        FrameGenCamera camera;
        if (blood) {
            Fg(GenInner, bg, v.data(), &camera);
        } else {
            v = {u64(VkImage(vk::Image(g->depth_image))), u64(VkImage(vk::Image(g->motion_image))), u64(VkImage(vk::Image(g->hudless_image))), g->input_width, g->input_height, u64(g->hudless_format), g->hudless_width, g->hudless_height,
                g->hudless_captured, g->captured, g->reset, g->last_hudless, u64(g->last_provider), g->hudless_changes, std::bit_cast<u64>(g->capture_jitter), g->fsr3 != nullptr, g->fsr3_frame_id, g->fsr3_pending.size(), g->hudless_views.size(),
                g->fg401_completion_scheduler != nullptr, g->depth_inverted};
            camera = g->capture_camera;
        }
        const u8 *at = reinterpret_cast<const u8 *>(&camera);
        v[CameraHash] = Hash(at, 14) ^ Hash(at + 16, 240) * 3; // without the two bytes between
        return v;
    }
};

// The presenter's pictures of one size: the frame, the same without UI, and room for three between.
struct Pictures {
    struct One { VideoCore::UniqueImage image; vk::UniqueImageView view; };
    static constexpr auto Usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eColorAttachment;
    static constexpr vk::ImageSubresourceRange All{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    u32 w, h;
    One color, hudless, out[3];
    Pictures(World &world, u32 w_, u32 h_) : w{w_}, h{h_} {
        const auto cmd = world.scheduler.CommandBuffer();
        for (One *o : {&color, &hudless, &out[0], &out[1], &out[2]}) {
            o->image = VideoCore::UniqueImage(instance->GetDevice(), instance->GetAllocator());
            o->image.Create(vk::ImageCreateInfo{.imageType = vk::ImageType::e2D, .format = FrameGenerator::ColorFormat, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = vk::SampleCountFlagBits::e1,
                .tiling = vk::ImageTiling::eOptimal, .usage = Usage, .initialLayout = vk::ImageLayout::eUndefined});
            o->view = instance->GetDevice().createImageViewUnique({.image = vk::Image(o->image), .viewType = vk::ImageViewType::e2D, .format = FrameGenerator::ColorFormat, .subresourceRange = All}).value;
            const vk::ImageMemoryBarrier2 b{.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands, .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands, .dstAccessMask = vk::AccessFlagBits2::eMemoryWrite,
                .oldLayout = vk::ImageLayout::eUndefined, .newLayout = vk::ImageLayout::eGeneral, .image = vk::Image(o->image), .subresourceRange = All};
            cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b});
        }
        world.scheduler.Finish();
    }
    // The game's picture as the presenter composes it; the UI is a rectangle.
    void Compose(World &world, vk::Image from, int f) {
        const auto cmd = world.scheduler.CommandBuffer();
        Barrier(cmd);
        const vk::ImageBlit part{.srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1}, .srcOffsets = std::array{vk::Offset3D{0, 0, 0}, vk::Offset3D{1920, 1080, 1}},
            .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1}, .dstOffsets = std::array{vk::Offset3D{0, 0, 0}, vk::Offset3D{s32(w), s32(h), 1}}};
        for (One *o : {&color, &hudless}) cmd.blitImage(from, vk::ImageLayout::eTransferSrcOptimal, vk::Image(o->image), vk::ImageLayout::eGeneral, part, vk::Filter::eNearest);
        for (auto &o : out) cmd.clearColorImage(vk::Image(o.image), vk::ImageLayout::eGeneral, vk::ClearColorValue{.float32 = std::array{0.5f, 0.5f, 0.5f, 1.0f}}, All);
        Barrier(cmd);
        Rect(world, {*color.view, vk::ImageLayout::eGeneral, w, h}, nullptr, false, {{40, 40 + f}, {300, 90}}, {0.9f, 0.8f, 0.1f, 1.0f});
    }
};

struct GenCase {
    const char *name;
    // A letter for each frame: w the world, n without the picture before the UI, i with motion that does not count, b with a camera that is none, m a menu, s shown without
    // any between, r switched off, c with room for none, z drawn smaller, Z shown smaller, B with the game's picture in another order, D nothing on the other queue any more.
    std::string frames;
    std::function<void(int, Settings &)> set;
    std::vector<std::pair<const char *, const char *>> env{};
    int needs = 0; // what must be there: 1 the made-up DLSS, 2 the made-up FidelityFX
    bool world_camera = true;
    std::string fails{};
};

vk::UniqueImageView DepthView(World &w) {
    return instance->GetDevice().createImageViewUnique({.image = w[w.depth].GetImage(), .viewType = vk::ImageViewType::e2D, .format = vk::Format::eD32SfloatS8Uint, .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1}}).value;
}
void NoteProblems() {
    auto &v = BbSettings::Get();
    Note(trace->log, "settings: {} active {} fallback {} can {} {} most {}", v.frame_gen.load(), v.ActiveFrameGen(), v.fg401_fallback.load(), v.fg401_supported.load(), v.fg402_supported.load(), v.dlssg_max_multiplier.load());
    for (const char *text : {v.frame_gen_problem.load(), v.fg401_problem.load(), v.fg402_problem.load()}) Note(trace->log, "problem: {}", text ? text : "-");
}

// FSR 3.1's library, with a history, does not make the same picture twice: C++ against C++ differs in up to some hundred
// pixels, now and then by a lot. So few may differ there, and nothing in all other pictures.
constexpr u64 SomePixels = 1920 * 1080 / 500;
std::map<std::string, std::vector<u32>> between; // the first side's
u64 most_pixels;
// The motion is made by C++ on both sides, and the GPU does not round it the same way every time (upscaler.blood).
bool SameMotion(const u32 *a, const u32 *b, u64 n) {
    // Halves: in the order of their values some apart, or next to nothing.
    const auto order = [](u32 h) { return h & 0x8000 ? -int(h & 0x7fff) : int(h); };
    const auto pixels = [](u32 h) { const u32 e = h >> 10 & 31; return std::ldexp(float((h & 1023) + (e ? 1024 : 0)), int(e ? e : 1) - 25) * (h & 0x8000 ? -1 : 1); };
    for (u64 i = 0; i < n; ++i)
        for (const u32 by : {0, 16}) {
            const u32 x = a[i] >> by & 0xffff, y = b[i] >> by & 0xffff;
            if (std::abs(order(x) - order(y)) > 4 && std::abs(pixels(x) - pixels(y)) > 0.01f) return false;
        }
    return true;
}
void Near(World &w, const std::string &name, u32 width, u32 height) {
    const auto *data = reinterpret_cast<const u32 *>(w.buffer->mapped_data.data());
    const u64 n = u64(width) * height, at = trace->values.size() - 2;
    if (trace == &traces[0]) { between[where + name].assign(data, data + n); return; }
    const auto &first = between[where + name];
    if (first.size() != n || at >= traces[0].values.size()) return;
    if (SameMotion(data, first.data(), n)) trace->values[at].second = traces[0].values[at].second;
}
void Between(World &w, const std::string &name, vk::Image image, u32 width, u32 height, bool history) {
    Shot(w, name.c_str(), image, width, height, 4, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eGeneral);
    if (!history) return;
    const auto *data = reinterpret_cast<const u32 *>(w.buffer->mapped_data.data());
    const u64 n = u64(width) * height, at = trace->values.size() - 2;
    if (trace == &traces[0]) { between[where + name].assign(data, data + n); return; }
    const auto &first = between[where + name];
    if (first.size() != n || at >= traces[0].values.size()) return;
    u64 other = 0;
    for (u64 i = 0; i < n; ++i) other += data[i] != first[i];
    most_pixels = std::max(most_pixels, other);
    if (other <= SomePixels) trace->values[at].second = traces[0].values[at].second;
}

void GenFrame(World &w, Maker &m, Pictures &full, Pictures &small, vk::ImageView depth_view, const GenCase &c, int f, char kind) {
    c.set(f, BbSettings::Get());
    const u32 rw = kind == 'z' ? 1280 : 1920, rh = kind == 'z' ? 720 : 1080;
    auto &p = kind == 'Z' ? small : full;
    const auto source = kind == 'B' ? w.shown[0] : w.ldr;
    {
        Quiet quiet{w};
        Fill(w, source, f, 1);
        Fill(w, w.depth, f, 2);
        w.runtime.Transit(&w[source], vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
        w.runtime.Transit(&w[w.depth], vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eAllCommands, vk::AccessFlagBits2::eShaderRead);
        w.runtime.FlushBarriers();
        p.Compose(w, w[source].GetImage(), f);
        Look(w.camera.current, f);
        Look(w.camera.previous, f - 1);
    }
    auto cmd = m.Commands();
    Say(where + "wanted", m.Wanted() | m.Count() << 8 | u64(m.Overlaps()) << 16);
    if (kind == 'D') m.Drain();
    if (kind == 'r') m.Release();
    if (kind != 'm' && kind != 'r' && kind != 'D') {
        const auto motion = m.Begin(cmd, depth_view, rw, rh);
        Say(where + "motion wanted", bool(motion));
        Say(where + "nothing to begin with", bool(m.Begin(cmd, {}, rw, rh)) | bool(m.Begin(cmd, depth_view, 0, rh)) << 1 | bool(m.Begin(cmd, depth_view, rw, 0)) << 2);
        if (motion) {
            w.camera.RecordMotion(cmd, depth_view, motion, rw, rh);
            FrameGenCamera camera{};
            camera.near_plane = kind == 'b' ? 0.0f : 0.2f;
            camera.far_plane = 5000.0f + float(f);
            camera.vertical_fov = 0.9f;
            camera.has_matrices = f % 3 != 2;
            camera.has_world_camera = c.world_camera;
            camera.view_to_world = w.camera.current.inv_view;
            for (u32 i = 0; i < 16; ++i) { camera.view_to_clip[i] = float(i) * 0.5f; camera.clip_to_prev_clip[i] = float(f) + float(i); camera.prev_clip_to_clip[i] = float(i) - float(f); }
            m.End(cmd, {0.25f - float(f) * 0.1f, float(f) * 0.05f}, kind != 'i', camera);
            Say(where + "camera", m.Inner()[Maker::CameraHash]);
        }
        vk::Extent2D size{};
        Say(where + "no picture yet", bool(m.Hudless(vk::Format::eB8G8R8A8Srgb, size)) | u64(size.width) << 8 | u64(size.height) << 32);
        if (kind != 'n') {
            m.Picture(cmd, w[source].GetImage(), w[source].info.pixel_format, 1920, 0);
            for (u32 twice = 0; twice < 2; ++twice) m.Picture(cmd, w[source].GetImage(), w[source].info.pixel_format, 1920, 1080);
        }
        bool same = true;
        for (const auto format : {vk::Format::eR8G8B8A8Srgb, vk::Format::eB8G8R8A8Srgb, vk::Format::eR8G8B8A8Unorm, vk::Format::eB8G8R8A8Unorm}) {
            const auto view = m.Hudless(format, size);
            same = same && view == m.Hudless(format, size);
            Say(where + "picture", bool(view) | u64(size.width) << 8 | u64(size.height) << 32);
        }
        Say(where + "the same view again", same);
    }
    if (kind == 's') { m.Skip(); m.Finish(); return; }
    std::array<FrameGenerator::Output, 3> outputs;
    for (u32 i = 0; i < 3; ++i) outputs[i] = {vk::Image(p.out[i].image), *p.out[i].view};
    const bool with = kind != 'n';
    const u32 room = kind == 'c' ? 0 : std::min(m.Count(), 3u);
    const u32 made = m.Generate(cmd, vk::Image(p.color.image), *p.color.view, Pictures::Usage, with ? vk::Image(p.hudless.image) : vk::Image{}, with ? *p.hudless.view : vk::ImageView{}, p.w, p.h, {outputs.data(), room});
    Say(where + "made", made);
    Say(where + "commands to go on with", cmd == m.Commands());
    const auto ticket = m.Ticket();
    Say(where + "ticket", ticket.tick);
    Say(where + "a ticket", bool(ticket.semaphore));
    m.Finish();
    if (ticket.semaphore) {
        const vk::SemaphoreWaitInfo wait{.semaphoreCount = 1, .pSemaphores = &ticket.semaphore, .pValues = &ticket.tick};
        Say(where + "ready", u64(instance->GetDevice().waitSemaphores(wait, 10'000'000'000ull)));
    }
    const auto inner = m.Inner();
    static constexpr const char *What[] = {"depth image", "motion image", "picture image", "width", "height", "picture format", "picture width", "picture height", "has a picture", "captured", "reset", "with", "provider", "changes", "jitter", "context",
        "frame", "pending", "views", "other queue", "inverted"};
    for (u32 i = 0; i < Maker::CameraHash; ++i) Say(where + What[i], i < 3 ? inner[i] != 0 : inner[i]);
    {
        Quiet quiet{w};
        const auto color = vk::ImageAspectFlagBits::eColor;
        const auto general = vk::ImageLayout::eGeneral;
        for (u32 i = 0; i < made; ++i) Between(w, fmt::format("between {}", i), vk::Image(p.out[i].image), p.w, p.h, inner[Maker::Provider] == BbSettings::FrameGenFsr3);
        if (kind != 'm' && inner[Maker::Depth]) {
            Shot(w, "depth", vk::Image(VkImage(inner[Maker::Depth])), u32(inner[Maker::Width]), u32(inner[Maker::Height]), 4, color, general);
            Shot(w, "motion", vk::Image(VkImage(inner[Maker::Motion])), u32(inner[Maker::Width]), u32(inner[Maker::Height]), 4, color, general);
            Near(w, "motion", u32(inner[Maker::Width]), u32(inner[Maker::Height]));
        }
        // The picture before the UI is not made to be read back: what comes of it, is.
    }
    NoteProblems();
}

// DLSS's upscaling, as the upscaler asks for it.
void Upscale(Maker &m, Pictures &p) {
    auto *dlss = Dlss::Get();
    for (const float scale : {0.5f, 1.0f, 1.01f, 1.02f, 1.5f, 1.65f, 1.649f, 1.7f, 1.95f, 2.0f, 2.9f, 3.0f}) Say(fmt::format("quality for {}", scale), u32(m.blood ? Fg(UpQuality, std::bit_cast<u32>(scale)) : u64(Dlss::QualityForScale(scale))));
    if (!dlss) return;
    const auto cmd = m.Commands();
    const auto has = [&](const Dlss::FeatureDesc &d) { return m.blood ? Fg(UpHas, &d) != 0 : dlss->HasFeature(d); };
    const auto make = [&](const Dlss::FeatureDesc &d) { return m.blood ? Fg(UpCreate, VkCommandBuffer(cmd), &d) != 0 : dlss->CreateFeature(cmd, d); };
    const auto evaluate = [&](const Dlss::Frame &f) { return m.blood ? Fg(UpEvaluate, VkCommandBuffer(cmd), &f) != 0 : dlss->Evaluate(cmd, f); };
    const auto image = [&](Pictures::One &o) { return Dlss::Resource{vk::Image(o.image), *o.view, FrameGenerator::ColorFormat, vk::ImageAspectFlagBits::eColor, p.w, p.h}; };
    auto depth = image(p.hudless);
    depth.aspect = vk::ImageAspectFlagBits::eDepth;
    depth.format = vk::Format::eD32SfloatS8Uint;
    Dlss::Frame f{image(p.color), depth, image(p.hudless), image(p.out[0]), 0.25f, -0.125f, true, 12.5f, 0.75f};
    const Dlss::FeatureDesc d{1280, 720, 1920, 1080, 1, true};
    Say("evaluated without a feature", evaluate(f));
    for (const char *fail : {"create", "", "evaluate"}) {
        Env("FAKE_DLSS", fail);
        Say("made", make(d));
        Say("has it", has(d));
        auto other = d;
        other.hdr = false; Say("has one without HDR", has(other));
        other = d; other.quality = 2; Say("has another quality", has(other));
        other = d; other.output_height = 1081; Say("has another size", has(other));
        Say("evaluated", evaluate(f));
        f.reset = false;
        f.jitter_x = -0.5f;
    }
    Env("FAKE_DLSS", "");
    if (m.blood) Fg(UpRelease); else dlss->ReleaseFeature();
    Say("has it no more", has(d));
    m.Finish();
}

// What the choice in the menu does.
std::function<void(int, Settings &)> With(int provider, int times = 2) {
    return [=](int f, Settings &v) {
        if (f != 0) return;
        v.frame_gen = provider;
        v.frame_gen_multiplier = times;
        v.frame_gen_problem = nullptr;
        v.fg401_fallback = -1;
        v.fg401_supported = v.fg402_supported = true;
    };
}
constexpr int GenOff = BbSettings::FrameGenOff, GenFsr3 = BbSettings::FrameGenFsr3, GenDlss = BbSettings::FrameGenDlss, Gen401 = BbSettings::FrameGenFsr401, Gen402 = BbSettings::FrameGenFsr402;
// Switched in the menu, too, to what `other` says for a frame.
std::function<void(int, Settings &)> Then(int provider, int times, std::function<int(int)> other) {
    return [=](int f, Settings &v) { With(provider, times)(f, v); v.frame_gen = other(f); };
}
// With another answer of the made-up FidelityFX.
GenCase Ffx(const char *name, const char *fails, std::string frames, int provider) { return {name, std::move(frames), With(provider), {{"FAKE_FFX", fails}}, 2}; }

const std::vector<GenCase> gen_cases = {
    {"off", "wmrw", With(GenOff)},
    {"FSR 3.1", "wwwmwwcwww", With(GenFsr3)},
    {"FSR 3.1, without the picture before the UI", "nnnn", With(GenFsr3)},
    {"FSR 3.1, sometimes with it", "wwnnwwnwnwn", With(GenFsr3)},
    {"FSR 3.1, other frames", "wwiwbwcwsww", With(GenFsr3)},
    {"FSR 3.1, sizes", "wwzzwwZZww", With(GenFsr3)},
    {"FSR 3.1, another order of colours", "wwBBww", With(GenFsr3)},
    {"FSR 3.1, switched off and on", "wwrrwwrDww", Then(GenFsr3, 2, [](int f) { return f == 2 || f == 3 || f == 6 || f == 7 ? GenOff : GenFsr3; })},
    {"FSR 3.1, no context", "www", With(GenFsr3), {}, 0, true, "create"},
    {"FSR 3.1, no preparation", "www", With(GenFsr3), {}, 0, true, "prepare"},
    {"FSR 3.1, no dispatch", "www", With(GenFsr3), {}, 0, true, "dispatch"},
    {"FSR 3.1, depth the other way", "ww", With(GenFsr3), {{"BB_DEPTH_INVERTED", "1"}}},
    {"FSR 3.1, dumps", "wzw", [](int f, Settings &v) { With(GenFsr3)(f, v); if (f == 1) std::ofstream{"fg_test_dump"} << 1; else std::filesystem::remove("fg_test_dump"); }},
    {"DLSS without it", "www", With(GenDlss)},
    {"ML-FG 4.0.1 without support", "www", [](int f, Settings &v) { With(Gen401)(f, v); v.fg401_supported = false; }},
    {"ML-FG 4.0.2 without support", "wwnn", [](int f, Settings &v) { With(Gen402)(f, v); v.fg402_supported = false; }},
    {"ML-FG 4.0.1 without a camera", "www", With(Gen401), {}, 0, false},
    {"DLSS itself", "", With(GenOff), {}, 1},
    {"DLSS, 2x", "wwwmwnn", With(GenDlss), {}, 1},
    {"DLSS, 4x, depth the other way", "wwwibw", With(GenDlss, 4), {{"BB_DEPTH_INVERTED", "1"}}, 1},
    {"DLSS, 3x, sizes", "wwzzZZww", With(GenDlss, 3), {}, 1},
    {"DLSS, switched off and on", "wwrwsw", Then(GenDlss, 9, [](int f) { return f == 2 ? GenOff : GenDlss; }), {}, 1},
    {"DLSS, no feature", "www", With(GenDlss, 2), {{"FAKE_DLSS", "gen-create"}}, 1},
    {"DLSS, the second fails", "www", With(GenDlss, 4), {{"FAKE_DLSS", "gen-evaluate"}}, 1},
    {"DLSS, to FSR 3.1 and back", "wwwwww", Then(GenDlss, 3, [](int f) { return f == 2 || f == 3 ? GenFsr3 : GenDlss; }), {}, 1},
    {"ML-FG 4.0.1", "wwwmwwwnnD", With(Gen401), {}, 2},
    {"ML-FG 4.0.2", "wwwmwwwnnD", With(Gen402), {}, 2},
    {"ML-FG 4.0.2, checked", "ww", With(Gen402), {{"BB_FSR24_DEBUG", "1"}}, 2},
    {"ML-FG 4.0.2, checks fail", "ww", With(Gen402), {{"BB_FSR24_DEBUG", "1"}, {"FAKE_FFX", "debug memory"}}, 2},
    {"ML-FG 4.0.1, sizes", "wwzzZZww", With(Gen401), {}, 2},
    {"ML-FG, one and the other", "wwwwwww", Then(Gen401, 2, [](int f) { return f == 2 || f == 3 ? Gen402 : f == 5 ? GenFsr3 : Gen401; }), {}, 2},
    {"ML-FG 4.0.1 through the buffer", "wwwnnzz", With(Gen401), {{"BB_FG401_SHARED_TEXTURES", "0"}}, 2},
    {"ML-FG 4.0.2 through the buffer", "wwwnn", With(Gen402), {{"BB_FG401_SHARED_TEXTURES", "0"}}, 2},
    {"ML-FG 4.0.1, switched off and on", "wwrwswib", Then(Gen401, 2, [](int f) { return f == 2 ? GenOff : Gen401; }), {}, 2},
    Ffx("ML-FG 4.0.1, a provider of the driver", "driver", "ww", Gen401), Ffx("ML-FG 4.0.2, a provider of the driver", "driver", "ww", Gen402),
    Ffx("ML-FG 4.0.1, no list", "query1", "ww", Gen401), Ffx("ML-FG 4.0.1, no second list", "query2", "ww", Gen401), Ffx("ML-FG 4.0.1, none", "none", "ww", Gen401), Ffx("ML-FG 4.0.1, too many", "many", "ww", Gen401),
    Ffx("ML-FG 4.0.1, absent", "absent null", "ww", Gen401), Ffx("ML-FG 4.0.1, more than before", "more", "ww", Gen401), Ffx("ML-FG 4.0.1, another", "other", "ww", Gen401), Ffx("ML-FG 4.0.1, no context", "create", "ww", Gen401),
    Ffx("ML-FG 4.0.1, setup fails", "setup", "wwww", Gen401), Ffx("ML-FG 4.0.1, preparation fails", "prepare", "wwww", Gen401), Ffx("ML-FG 4.0.1, generation fails", "generate", "wwww", Gen401),
    Ffx("ML-FG 4.0.2, no list", "query1", "ww", Gen402), Ffx("ML-FG 4.0.2, no second list", "query2", "ww", Gen402), Ffx("ML-FG 4.0.2, too many", "many", "ww", Gen402), Ffx("ML-FG 4.0.2, absent", "absent null", "ww", Gen402),
    Ffx("ML-FG 4.0.2, more than before", "more", "ww", Gen402), Ffx("ML-FG 4.0.2, another", "other", "ww", Gen402), Ffx("ML-FG 4.0.2, no context", "create", "ww", Gen402), Ffx("ML-FG 4.0.2, generation fails", "generate", "wwww", Gen402),
    // The last: it takes the second queue away.
    {"ML-FG 4.0.1 on one queue", "www", With(Gen401), {}, 2},
};

// Addresses by their first appearance.
std::string Tidy(const std::string &said) {
    std::map<std::string, u32> seen;
    std::string out;
    const std::regex hex{"0x[0-9a-f]+"};
    auto from = said.cbegin();
    for (std::sregex_iterator i{said.begin(), said.end(), hex}, end; i != end; ++i) {
        const auto at = said.cbegin() + i->position();
        out.append(from, at);
        const auto handle = i->str();
        out += handle == "0x0" ? "none" : fmt::format("handle {}", seen.try_emplace(handle, u32(seen.size())).first->second);
        from = at + i->length();
    }
    out.append(from, said.cend());
    out = std::regex_replace(out, std::regex{"fg_test_(cpp|blood)"}, "DIR");
    return std::regex_replace(out, std::regex{"Frame generation: the picture before[^\n]*\n"}, ""); // once in the process
}
std::string Only(const std::string &said, const char *what) {
    std::istringstream in{said};
    std::string out;
    for (std::string line; std::getline(in, line);) if (line.find(what) != std::string::npos) out += line + "\n";
    return out;
}
std::string started; // what the original's DLSS said while the device was made
bool Talk(char how = '1') { const char *v = std::getenv("BB_TEST_TALK"); return v && *v >= how; }
} // namespace

REF void ref_fg_open(u64 *out, u64 (*blood)(u32, const u64 *), u64 *settings, u64 settings_bytes) {
    fg_blood = blood;
    HMODULE self;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&ref_fg_open), &self);
    find = reinterpret_cast<decltype(find)>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetProcAddress"));
    if (EnvSet("BB_TEST_ML")) Import(self, "GetProcAddress", reinterpret_cast<void *>(&OnProc));
    const auto program = GetModuleHandleW(nullptr);
#define THEIRS(name, f) Import(program, "ffxVkFsr3_3_1_6FrameGenerationContext" name, reinterpret_cast<void *>(&f))
    THEIRS("Create", FgCreate); THEIRS("Destroy", FgDestroy); THEIRS("GetMemoryUsage", FgMemory); THEIRS("RecordPrepare", FgPrepare); THEIRS("RecordDispatch", FgDispatch); THEIRS("RetireFrame", FgRetire);
#undef THEIRS
    std::filesystem::remove("fg_test_dump");
    Env("BB_FRAME_DUMP_TRIGGER", "fg_test_dump");
    Listen listen;
    ref_up_open(out, nullptr, settings, settings_bytes);
    const auto said = listen.End();
    started = Tidy(Only(said, "DLSS"));
    if (Talk()) std::printf("%s", said.c_str());
    for (const char *d : {"fg_test_cpp", "fg_test_blood"}) { std::filesystem::remove_all(d); std::filesystem::create_directories(d); }
    auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
    d.vkCmdCopyBufferToImage = &FgFromBuffer; d.vkCmdPipelineBarrier2 = &OnBarrierToo; d.vkCmdPipelineBarrier2KHR = &OnBarrierToo; d.vkCmdCopyImageToBuffer = &OnToBufferToo; d.vkQueueSubmit = &FgSubmit; d.vkCreateImage = &OnImageToo;
    d.vkAllocateMemory = &FgAllocate; d.vkImportSemaphoreWin32HandleKHR = &OnFence;
    if (EnvSet("BB_TEST_ML")) {
        instance->native_fsr411_async = true;
        instance->fg401_interop = true;
        instance->present_queue = instance->GetDevice().getQueue(instance->GetGraphicsQueueFamilyIndex(), 1);
        // One device of DirectX 12 stays: each look at the PC makes one and lets it go, and NVIDIA's driver, unloaded and
        // loaded that often, now and then dies in a thread of its own.
        static ID3D12Device *stays;
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&stays)))) std::printf("  no device of DirectX 12\n");
    }
    out[0] = u64(&FgInstanceProc);
    out[5] = gen_cases.size();
}

// DLSS from the start on, and what this PC has for ML-FG. Returns how many differ.
REF u64 ref_fg_start(u64 *checks) {
    std::string said[2];
    auto *dlss = Dlss::Get();
    const VkInstance vulkan = instance->GetInstance();
    const VkPhysicalDevice gpu = instance->GetPhysicalDevice();
    {
        // As the device is made (gpu/device_open.blood).
        Listen listen;
        const char *list[256];
        Fg(DlssNames, 0, 0, list, 0, 256);
        Fg(DlssNames, vulkan, gpu, list, 0, 256);
        Fg(DlssOpen, vulkan, gpu, VkDevice(instance->GetDevice()));
        said[1] = Tidy(Only(listen.End(), "DLSS"));
    }
    u64 bad = Differ("DLSS from the start", said[1], started);
    if (Talk()) std::printf("%s", said[1].c_str());
    ++*checks;
    const std::vector<const char *> some{"VK_KHR_surface", "VK_KHR_push_descriptor", "VK_KHR_other"};
    for (u32 blood = 0; blood < 2; ++blood) {
        const auto state = [&](const char *when) {
            const char *why = nullptr;
            const u64 words = blood ? Fg(DlssState, &why) : dlss ? 1 | u64(dlss->Available()) << 1 | u64(dlss->FrameGenMaxCount()) << 8 : 0;
            const std::string problem = blood ? (why ? why : "") : dlss ? dlss->Problem() : "";
            std::printf("%s: there %llu, can %llu, frames %llu, \"%s\"\n", when, words & 1, words >> 1 & 1, words >> 8, problem.c_str());
        };
        const auto list = [&](bool device) {
            std::vector<const char *> all = some;
            if (blood) {
                all.resize(256);
                all.resize(Fg(DlssNames, device ? u64(vulkan) : 0, device ? u64(gpu) : 0, all.data(), some.size(), 256));
            } else if (dlss) {
                if (device) dlss->AppendDeviceExtensions(vulkan, gpu, all); else dlss->AppendInstanceExtensions(all);
            }
            for (const char *name : all) std::printf(" %s", name);
            std::printf("\n");
        };
        Listen listen;
        state("after the start");
        list(false);
        list(true);
        state("asked again");
        const auto ids = instance->GetPhysicalDevice().getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceIDProperties>().get<vk::PhysicalDeviceIDProperties>().deviceLUID;
        const auto probe = [&](const u8 *luid, bool second, bool any) {
            const char *fake = std::getenv("FAKE_FFX");
            std::printf("probe %d %d, \"%s\": ", second, any, fake ? fake : "");
            if (blood) { Fg(Probe, luid, second, any); return; }
            const auto r = any ? ProbeFg401Any(luid, second ? Fg402Version : Fg401Version) : ProbeFg401(luid, second ? Fg402Version : Fg401Version);
            std::printf("%s (%s) %s\n", r.supported ? "yes" : r.reason.c_str(), r.detail.c_str(), Fg401SupportMessage(r).c_str());
        };
        // This GPU's, none's and nobody's.
        const u8 none[8]{}, nobody[8]{1, 2, 3, 4, 5, 6, 7, 8};
        for (const u8 *luid : {ids.data(), &none[0], &nobody[0]}) for (const bool second : {false, true}) for (const bool any : {false, true}) if (luid != ids.data() || !any) probe(luid, second, any);
        // 4.0.2's folder: once it is loaded, it stays.
        for (const char *folder : {"nowhere", "bad", ""}) {
            const auto path = *folder ? (std::filesystem::current_path() / folder).string() : "";
            Env("BB_TEST_FG24_DIR", path.c_str());
            probe(ids.data(), true, true);
        }
        for (const char *fake : {"", "query1", "query2", "none", "many", "absent", "absent null", "more", "driver"}) {
            Env("FAKE_FFX", fake);
            for (const bool second : {false, true}) probe(ids.data(), second, true);
        }
        Env("FAKE_FFX", "");
        if (EnvSet("BB_TEST_DISABLE")) {
            if (blood) Fg(DlssOff, "nobody wants it"); else if (dlss) dlss->Disable("nobody wants it");
            state("switched off");
        }
        said[blood] = Tidy(listen.End());
    }
    *checks += u64(std::ranges::count(said[1], '\n'));
    bad += Differ("DLSS and ML-FG on this PC", said[1], said[0]);
    if (Talk()) std::printf("%s", said[1].c_str());
    std::fflush(stdout);
    return bad;
}
// Null: it needs what is not there.
REF const char *ref_fg_name(u64 n) {
    const int has = (Dlss::Get() && Dlss::Get()->Available() ? 1 : 0) | (EnvSet("BB_TEST_ML") ? 2 : 0);
    return (gen_cases[n].needs & ~has) ? nullptr : gen_cases[n].name;
}

REF void ref_fg_run(u64 n, u64 blood, u64 slot) {
    const GenCase &c = gen_cases[n];
    // The made-up FidelityFX sees the commands of DirectX's lists only after its first call: that one does not count.
    static bool seen[2];
    if (const bool second = std::strstr(c.name, "4.0.2"); c.needs == 2 && !std::exchange(seen[second], true)) ref_fg_run(n, 0, slot);
    traces[slot] = {};
    {
        std::scoped_lock lock{log_mutex};
        trace = &traces[slot];
        named.clear();
        names = 0;
    }
    BbSettings::Get().~Settings();
    new (&BbSettings::Get()) Settings;
    const char *const was = std::getenv("FAKE_DLSS");
    const std::string fake = was ? was : "";
    Env("BB_DUMP_DIR", slot ? "fg_test_blood" : "fg_test_cpp");
    for (const auto &[name, value] : c.env) Env(name, value);
    fail_fsr3 = c.fails;
    if (slot == 0) { between.clear(); most_pixels = 0; }
    if (n + 1 == gen_cases.size()) instance->present_queue = instance->graphics_queue;
    Listen listen;
    {
        World w{1920, 1080};
        w.camera.SetObjectMotion(nullptr);
        Pictures full{w, 1920, 1080}, small{w, 1280, 720};
        const auto depth_view = DepthView(w);
        // Chosen before the generator is made.
        c.set(0, BbSettings::Get());
        BbSettings::Get().fg401_supported = BbSettings::Get().fg402_supported = false;
        logging = true;
        {
            Maker m{blood != 0};
            NoteProblems();
            if (c.frames.empty()) Upscale(m, full);
            for (int f = 0; f < int(c.frames.size()); ++f) {
                where = fmt::format("{}, frame {} {}: ", c.name, f, c.frames[u64(f)]);
                std::printf("%s\n", where.c_str());
                GenFrame(w, m, full, small, *depth_view, c, f, c.frames[u64(f)]);
            }
            std::printf("the end\n");
        }
        logging = false;
        w.scheduler.Finish();
    }
    for (const auto &[name, value] : c.env) Env(name, "");
    Env("FAKE_DLSS", fake.c_str());
    fail_fsr3 = "";
    const std::string said = listen.End();
    std::scoped_lock lock{log_mutex};
    trace->log = std::regex_replace(trace->log, std::regex{"\\b0x[0-9a-f]+"}, "HANDLE") + Tidy(said);
    trace = nullptr;
    if (most_pixels) std::printf("  up to %llu pixels differ in FSR 3.1's pictures\n", most_pixels);
    if (Talk()) std::printf("%s", traces[slot].log.c_str());
    if (Talk('2')) std::printf("%s", traces[slot].made.c_str());
    if (Talk('3')) std::printf("%s", traces[slot].commands.c_str());
}
// The files of the "dumps" case.
REF u64 ref_fg_files(u64 *count) {
    u64 bad = 0;
    *count = 0;
    const auto read = [](const std::filesystem::path &p) { std::ifstream in{p, std::ios::binary}; return std::string{std::istreambuf_iterator<char>{in}, {}}; };
    for (const auto &[one, other] : {std::pair{"fg_test_cpp", "fg_test_blood"}, std::pair{"fg_test_blood", "fg_test_cpp"}})
        for (const auto &e : std::filesystem::directory_iterator{one}) {
            ++*count;
            const auto a = read(e.path()), b = read(std::filesystem::path{other} / e.path().filename());
            const bool motion = e.path().filename().string().find("motion") != std::string::npos;
            if (a.empty() || a.size() != b.size() || (a != b && !(motion && SameMotion(reinterpret_cast<const u32 *>(a.data()), reinterpret_cast<const u32 *>(b.data()), a.size() / 4)))) { ++bad; std::printf("  %s differs\n", e.path().string().c_str()); }
        }
    for (const char *d : {"fg_test_cpp", "fg_test_blood", "fg_test_dump", "up_test_cpp", "up_test_blood", "up_test_log"}) std::filesystem::remove_all(d);
    std::fflush(stdout);
    return bad;
}

// Nanoseconds for what comes with every frame, with FSR 3.1: a hundred times whether it is wanted, the upscaler's two
// calls, the picture before the UI, and the frame between. Blood's, then the original's. Blood's are called as in the
// game, without the test's copies of the settings.
REF void ref_fg_time(u64 *out) {
    Listen listen;
    for (u32 blood = 2; blood-- > 0;) {
        BbSettings::Get().~Settings();
        new (&BbSettings::Get()) Settings;
        With(GenFsr3)(0, BbSettings::Get());
        World w{1920, 1080};
        Pictures p{w, 1920, 1080};
        w.runtime.Transit(&w[w.ldr], vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
        w.runtime.Transit(&w[w.depth], vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eAllCommands, vk::AccessFlagBits2::eShaderRead);
        w.runtime.FlushBarriers();
        w.scheduler.Finish();
        const auto depth_view = DepthView(w);
        const vk::ImageView depth = *depth_view;
        Maker m{blood != 0};
        std::array<u64, 4> best;
        best.fill(~0ull);
        const FrameGenerator::Output output{vk::Image(p.out[0].image), *p.out[0].view};
        const vk::Image source = w[w.ldr].GetImage();
        const vk::Format format = w[w.ldr].info.pixel_format;
        const FrameGenCamera camera{};
        const std::array<float, 2> jitter{0.1f, 0.2f};
        const auto call = [](FgCall k, auto... a) { const u64 words[] = {u64(a)..., 0}; return fg_blood(k, words); };
        const auto now = [] { return u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); };
        for (u32 f = 0; f < 300; ++f) {
            auto cmd = m.Commands();
            const VkCommandBuffer c = cmd;
            Maker::What what{c, vk::Image(p.color.image), *p.color.view, vk::Image(p.hudless.image), *p.hudless.view, u32(Pictures::Usage), p.w, p.h, 1};
            std::array<u64, 5> t;
            volatile u64 sink = 0;
            t[0] = now();
            for (u32 i = 0; i < 100; ++i) sink = sink + (blood ? call(GenAsk, Maker::PwWanted, 0, 0) : m.g->Wanted());
            t[1] = now();
            if (blood) { call(GenBegin, m.bg, c, VkImageView(depth), 1920, 1080); call(GenEnd, m.bg, c, jitter.data(), 1, &camera); } else { m.g->BeginCapture(cmd, depth, 1920, 1080); m.g->EndCapture(cmd, jitter, true, camera); }
            t[2] = now();
            if (blood) call(GenPicture, m.bg, c, VkImage(source), u32(format), 1920, 1080); else m.g->CaptureHudless(cmd, source, format, 1920, 1080);
            t[3] = now();
            if (blood) call(GenAsk, Maker::PwGenerate, &what, &output); else m.g->Generate(cmd, vk::Image(p.color.image), *p.color.view, Pictures::Usage, vk::Image(p.hudless.image), *p.hudless.view, p.w, p.h, {&output, 1});
            t[4] = now();
            for (u32 i = 0; i < 4; ++i) best[i] = std::min(best[i], t[i + 1] - t[i]);
            m.Finish();
        }
        std::copy(best.begin(), best.end(), out + (blood ? 0 : 4));
    }
    listen.End();
}
