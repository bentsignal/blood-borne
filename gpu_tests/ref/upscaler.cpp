// A small game for gpu_tests/upscaler.blood: images, a camera, scene targets and frames of draws around an upscaler,
// which is the original or Blood's. Each case runs once with either; images (as hashes), answers, the state, the log
// lines, the commands recorded and the validation layer's complaints must be equal.
#include <any>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <regex>
#include <set>
#include <shared_mutex>
#include <span>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>
#include <fcntl.h>
#include <io.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>
#include <fmt/format.h>
#include <tsl/robin_map.h>
#include "video_core/renderer_vulkan/vk_common.h"
#define private public // the tests compare what is inside
#include <vk_mem_alloc.h>
#include "upscaler_doors.h"
#include "fsr411_support.h"
#include "video_core/renderer_vulkan/vk_dlss.h"
#include "video_core/renderer_vulkan/vk_object_motion.h"
#undef private
#define REF extern "C" __declspec(dllexport)
using namespace Vulkan;
using namespace VideoCore;
using Up = TemporalUpscaler;
using Settings = BbSettings::Values;

namespace {
Instance *instance;
u64 *blood_settings;
// Blood's functions, in the order of gpu.upscaler_ports().
enum Port { New, Free, SceneColor, BlendedDraw, Composite, Dispatch, FrameStart, Raster, MipBias, Draw, ColorTarget, RedirectC, RedirectD, RedirectS, ShowDisplay };
const u64 *ports;
template <typename R, typename... A> R Blood(Port p, A... a) { return reinterpret_cast<R (*)(A...)>(ports[p])(a...); }

struct Trace {
    std::vector<std::pair<std::string, u64>> values;
    std::string commands, made, log;
    std::vector<double> took; // microseconds of each frame's upscaling, to record it
};
Trace traces[2];
Trace *trace;

// ---- what is recorded

PFN_vkGetDeviceProcAddr device_proc; // the real one

std::mutex log_mutex;
bool logging;
std::unordered_map<u64, u32> named;
u32 names;
// By first use in the stream.
u32 Name(u64 handle) {
    if (!handle) return 0;
    const auto [at, is_new] = named.try_emplace(handle, names + 1);
    names += is_new;
    return at->second;
}
template <typename... T> void Note(std::string &to, fmt::format_string<T...> f, T &&...v) { to += fmt::format(f, std::forward<T>(v)...) + "\n"; }
#define HOOKED std::scoped_lock lock{log_mutex}; if (logging)

VkResult VKAPI_CALL OnView(VkDevice d, const VkImageViewCreateInfo *c, const VkAllocationCallbacks *a, VkImageView *out) {
    const auto result = device_proc(d, "vkCreateImageView");
    const VkResult r = PFN_vkCreateImageView(result)(d, c, a, out);
    std::scoped_lock lock{log_mutex};
    named.erase(u64(*out));
    if (logging) {
        const auto &s = c->subresourceRange;
        u32 usage = 0;
        for (auto *n = static_cast<const VkBaseInStructure *>(c->pNext); n; n = n->pNext)
            if (n->sType == VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO) usage = reinterpret_cast<const VkImageViewUsageCreateInfo *>(n)->usage;
        Note(trace->made, "view type {} format {} map {}{}{}{} aspect {} mips {}+{} layers {}+{} usage {:x}", u32(c->viewType),
             u32(c->format), u32(c->components.r), u32(c->components.g), u32(c->components.b), u32(c->components.a), s.aspectMask, s.baseMipLevel,
             s.levelCount, s.baseArrayLayer, s.layerCount, usage);
    }
    return r;
}
bool every_image; // with BB_TEST_AMD
// A new image may get the handle of one that is gone, sooner or later as the GPU was fast or slow.
VkResult VKAPI_CALL OnImage(VkDevice d, const VkImageCreateInfo *c, const VkAllocationCallbacks *a, VkImage *out) {
    const auto r = PFN_vkCreateImage(device_proc(d, "vkCreateImage"))(d, c, a, out);
    std::scoped_lock lock{log_mutex};
    named.erase(u64(*out));
    if (every_image && logging)
        Note(trace->made, "image {}x{} format {} usage {:x} flags {:x} mips {} layers {} tiling {}, next {}", c->extent.width, c->extent.height, u32(c->format), c->usage, c->flags, c->mipLevels, c->arrayLayers,
             u32(c->tiling), c->pNext != nullptr);
    return r;
}
// Images are made by the allocator, which has had its functions since the device was made: its own copy of this one
// is found by its value and that of the next in VmaVulkanFunctions.
void HookAllocator() {
    const auto device = VkDevice(instance->GetDevice());
    const auto of = [&](const char *name) { return u64(device_proc(device, name)); };
    const u64 make = of("vkCreateImage"), destroy = of("vkDestroyImage");
    auto *at = reinterpret_cast<u64 *>(instance->GetAllocator());
    MEMORY_BASIC_INFORMATION around;
    VirtualQuery(at, &around, sizeof(around));
    for (auto *end = reinterpret_cast<u64 *>(static_cast<u8 *>(around.BaseAddress) + around.RegionSize) - 1; at < end; ++at)
        if (at[0] == make && at[1] == destroy) { at[0] = u64(&OnImage); return; }
    std::printf("the allocator's vkCreateImage was not found\n");
}
template <typename F> F Real(const char *name) { return F(device_proc(instance->GetDevice(), name)); }
VkResult VKAPI_CALL OnSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo *c, const VkAllocationCallbacks *a, VkDescriptorSetLayout *out) {
    static const auto real = Real<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout");
    HOOKED {
        Note(trace->made, "set layout {:x}", c->flags);
        for (u32 i = 0; i < c->bindingCount; ++i) {
            const auto &b = c->pBindings[i];
            Note(trace->made, "  {} type {} x {} stages {:x}", b.binding, u32(b.descriptorType), b.descriptorCount, b.stageFlags);
        }
    }
    return real(d, c, a, out);
}
VkResult VKAPI_CALL OnLayout(VkDevice d, const VkPipelineLayoutCreateInfo *c, const VkAllocationCallbacks *a, VkPipelineLayout *out) {
    static const auto real = Real<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout");
    HOOKED {
        Note(trace->made, "pipeline layout {} sets", c->setLayoutCount);
        for (u32 i = 0; i < c->pushConstantRangeCount; ++i)
            Note(trace->made, "  push {:x} {}+{}", c->pPushConstantRanges[i].stageFlags, c->pPushConstantRanges[i].offset, c->pPushConstantRanges[i].size);
    }
    return real(d, c, a, out);
}
VkResult VKAPI_CALL OnSampler(VkDevice d, const VkSamplerCreateInfo *c, const VkAllocationCallbacks *a, VkSampler *out) {
    static const auto real = Real<PFN_vkCreateSampler>("vkCreateSampler");
    HOOKED Note(trace->made, "sampler {} {} {} {} {} {} {} {} {} {} {} {} {}", c->flags, u32(c->magFilter), u32(c->minFilter), u32(c->mipmapMode), u32(c->addressModeU),
        u32(c->addressModeV), u32(c->addressModeW), c->mipLodBias, c->anisotropyEnable, c->compareEnable, c->minLod, c->maxLod, u32(c->borderColor));
    return real(d, c, a, out);
}
void VKAPI_CALL OnBarrier(VkCommandBuffer cmd, const VkDependencyInfo *c) {
    static const auto real = Real<PFN_vkCmdPipelineBarrier2>("vkCmdPipelineBarrier2");
    {
        HOOKED {
            Note(trace->commands, "barriers {:x}", c->dependencyFlags);
            for (u32 i = 0; i < c->memoryBarrierCount; ++i) {
                const auto &b = c->pMemoryBarriers[i];
                Note(trace->commands, "  memory {:x} {:x} to {:x} {:x}", b.srcStageMask, b.srcAccessMask, b.dstStageMask, b.dstAccessMask);
            }
            for (u32 i = 0; i < c->bufferMemoryBarrierCount; ++i) Note(trace->commands, "  buffer");
            for (u32 i = 0; i < c->imageMemoryBarrierCount; ++i) {
                const auto &b = c->pImageMemoryBarriers[i];
                const auto &s = b.subresourceRange;
                Note(trace->commands, "  image {} {:x} {:x} to {:x} {:x}, layout {} to {}, queues {} {}, {:x} {}+{} {}+{}", Name(u64(b.image)), b.srcStageMask,
                     b.srcAccessMask, b.dstStageMask, b.dstAccessMask, u32(b.oldLayout), u32(b.newLayout), b.srcQueueFamilyIndex, b.dstQueueFamilyIndex,
                     s.aspectMask, s.baseMipLevel, s.levelCount, s.baseArrayLayer, s.layerCount);
            }
        }
    }
    real(cmd, c);
}
void VKAPI_CALL OnBind(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline p) {
    static const auto real = Real<PFN_vkCmdBindPipeline>("vkCmdBindPipeline");
    { HOOKED Note(trace->commands, "bind {} {}", u32(point), Name(u64(p))); }
    real(cmd, point, p);
}
void VKAPI_CALL OnPushSet(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipelineLayout l, u32 set, u32 n, const VkWriteDescriptorSet *w) {
    static const auto real = Real<PFN_vkCmdPushDescriptorSet>("vkCmdPushDescriptorSetKHR");
    {
        HOOKED {
            Note(trace->commands, "set {} of layout {}", set, Name(u64(l)));
            for (u32 i = 0; i < n; ++i) {
                Note(trace->commands, "  {} [{}] type {} x {}", w[i].dstBinding, w[i].dstArrayElement, u32(w[i].descriptorType), w[i].descriptorCount);
                for (u32 k = 0; w[i].pImageInfo && k < w[i].descriptorCount; ++k)
                    Note(trace->commands, "    view {} layout {} sampler {}", Name(u64(w[i].pImageInfo[k].imageView)), u32(w[i].pImageInfo[k].imageLayout),
                         w[i].pImageInfo[k].sampler != VK_NULL_HANDLE);
            }
        }
    }
    real(cmd, point, l, set, n, w);
}
void VKAPI_CALL OnPush(VkCommandBuffer cmd, VkPipelineLayout l, VkShaderStageFlags stages, u32 offset, u32 size, const void *data) {
    static const auto real = Real<PFN_vkCmdPushConstants>("vkCmdPushConstants");
    {
        HOOKED {
            std::string text;
            for (u32 i = 0; i < size / 4; ++i) text += fmt::format(" {:x}", static_cast<const u32 *>(data)[i]);
            Note(trace->commands, "push {:x} {}+{}:{}", stages, offset, size, text);
        }
    }
    real(cmd, l, stages, offset, size, data);
}
void VKAPI_CALL OnDispatch(VkCommandBuffer cmd, u32 x, u32 y, u32 z) {
    static const auto real = Real<PFN_vkCmdDispatch>("vkCmdDispatch");
    { HOOKED Note(trace->commands, "dispatch {} {} {}", x, y, z); }
    real(cmd, x, y, z);
}
std::string Text(const VkImageSubresourceLayers &s) { return fmt::format("{:x} mip {} layer {}+{}", s.aspectMask, s.mipLevel, s.baseArrayLayer, s.layerCount); }
std::string Text(const VkOffset3D &o) { return fmt::format("({} {} {})", o.x, o.y, o.z); }
void VKAPI_CALL OnBlit(VkCommandBuffer cmd, VkImage from, VkImageLayout fl, VkImage to, VkImageLayout tl, u32 n, const VkImageBlit *r, VkFilter filter) {
    static const auto real = Real<PFN_vkCmdBlitImage>("vkCmdBlitImage");
    {
        HOOKED for (u32 i = 0; i < n; ++i)
            Note(trace->commands, "blit {} in {} to {} in {} filter {}: {} {} {} to {} {} {}", Name(u64(from)), u32(fl), Name(u64(to)), u32(tl), u32(filter),
                 Text(r[i].srcSubresource), Text(r[i].srcOffsets[0]), Text(r[i].srcOffsets[1]), Text(r[i].dstSubresource), Text(r[i].dstOffsets[0]), Text(r[i].dstOffsets[1]));
    }
    real(cmd, from, fl, to, tl, n, r, filter);
}
void VKAPI_CALL OnCopy(VkCommandBuffer cmd, VkImage from, VkImageLayout fl, VkImage to, VkImageLayout tl, u32 n, const VkImageCopy *r) {
    static const auto real = Real<PFN_vkCmdCopyImage>("vkCmdCopyImage");
    {
        HOOKED for (u32 i = 0; i < n; ++i)
            Note(trace->commands, "copy {} in {} to {} in {}: {} {} to {} {}, {} {} {}", Name(u64(from)), u32(fl), Name(u64(to)), u32(tl), Text(r[i].srcSubresource),
                 Text(r[i].srcOffset), Text(r[i].dstSubresource), Text(r[i].dstOffset), r[i].extent.width, r[i].extent.height, r[i].extent.depth);
    }
    real(cmd, from, fl, to, tl, n, r);
}
void VKAPI_CALL OnToBuffer(VkCommandBuffer cmd, VkImage from, VkImageLayout fl, VkBuffer to, u32 n, const VkBufferImageCopy *r) {
    static const auto real = Real<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer");
    {
        HOOKED for (u32 i = 0; i < n; ++i)
            Note(trace->commands, "to buffer {} in {}: {} {} {} {} {}", Name(u64(from)), u32(fl), r[i].bufferOffset, Text(r[i].imageSubresource), Text(r[i].imageOffset),
                 r[i].imageExtent.width, r[i].imageExtent.height);
    }
    real(cmd, from, fl, to, n, r);
}
void VKAPI_CALL OnClear(VkCommandBuffer cmd, VkImage image, VkImageLayout l, const VkClearColorValue *v, u32 n, const VkImageSubresourceRange *r) {
    static const auto real = Real<PFN_vkCmdClearColorImage>("vkCmdClearColorImage");
    { HOOKED Note(trace->commands, "clear {} in {} to {} {} {} {}, aspect {:x}", Name(u64(image)), u32(l), v->float32[0], v->float32[1], v->float32[2], v->float32[3], r->aspectMask); }
    real(cmd, image, l, v, n, r);
}
void VKAPI_CALL OnClearDepth(VkCommandBuffer cmd, VkImage image, VkImageLayout l, const VkClearDepthStencilValue *v, u32 n, const VkImageSubresourceRange *r) {
    static const auto real = Real<PFN_vkCmdClearDepthStencilImage>("vkCmdClearDepthStencilImage");
    { HOOKED Note(trace->commands, "clear {} in {} to {} {}, aspect {:x}", Name(u64(image)), u32(l), v->depth, v->stencil, r->aspectMask); }
    real(cmd, image, l, v, n, r);
}

#include "upscaler_amd.h"

struct Hook { const char *name; PFN_vkVoidFunction own; };
const Hook hooks[] = {
    {"vkCreateImageView", PFN_vkVoidFunction(&OnView)}, {"vkCreateDescriptorSetLayout", PFN_vkVoidFunction(&OnSetLayout)},
    {"vkCreatePipelineLayout", PFN_vkVoidFunction(&OnLayout)}, {"vkCreateSampler", PFN_vkVoidFunction(&OnSampler)},
    {"vkCmdPipelineBarrier2", PFN_vkVoidFunction(&OnBarrier)}, {"vkCmdPipelineBarrier2KHR", PFN_vkVoidFunction(&OnBarrier)},
    {"vkCmdBindPipeline", PFN_vkVoidFunction(&OnBind)}, {"vkCmdPushDescriptorSet", PFN_vkVoidFunction(&OnPushSet)},
    {"vkCmdPushDescriptorSetKHR", PFN_vkVoidFunction(&OnPushSet)}, {"vkCmdPushConstants", PFN_vkVoidFunction(&OnPush)},
    {"vkCmdDispatch", PFN_vkVoidFunction(&OnDispatch)}, {"vkCmdBlitImage", PFN_vkVoidFunction(&OnBlit)}, {"vkCmdCopyImage", PFN_vkVoidFunction(&OnCopy)},
    {"vkCmdCopyImageToBuffer", PFN_vkVoidFunction(&OnToBuffer)}, {"vkCmdClearColorImage", PFN_vkVoidFunction(&OnClear)},
    {"vkCmdClearDepthStencilImage", PFN_vkVoidFunction(&OnClearDepth)},
};
const Hook amd_hooks[] = {
    {"vkCreateImage", PFN_vkVoidFunction(&OnImage)}, {"vkCreateBuffer", PFN_vkVoidFunction(&OnBuffer)}, {"vkAllocateMemory", PFN_vkVoidFunction(&OnMemory)},
    {"vkCreateSemaphore", PFN_vkVoidFunction(&OnSemaphore)}, {"vkImportSemaphoreWin32HandleKHR", PFN_vkVoidFunction(&OnImportSemaphore)},
    {"vkCreateShaderModule", PFN_vkVoidFunction(&OnShader)}, {"vkCreateQueryPool", PFN_vkVoidFunction(&OnQueryPool)}, {"vkCmdCopyBufferToImage", PFN_vkVoidFunction(&OnFromBuffer)},
    {"vkCmdCopyBuffer", PFN_vkVoidFunction(&OnCopyBuffer)}, {"vkCmdFillBuffer", PFN_vkVoidFunction(&OnFillBuffer)}, {"vkCmdPipelineBarrier", PFN_vkVoidFunction(&OnOldBarrier)},
    {"vkCmdBindDescriptorSets", PFN_vkVoidFunction(&OnBindSets)}, {"vkUpdateDescriptorSets", PFN_vkVoidFunction(&OnUpdateSets)}, {"vkCmdResetQueryPool", PFN_vkVoidFunction(&OnResetQueries)},
    {"vkCmdWriteTimestamp", PFN_vkVoidFunction(&OnTimestamp)},
};
PFN_vkVoidFunction VKAPI_CALL DeviceProc(VkDevice d, const char *name) {
    for (const auto &h : hooks) if (!std::strcmp(h.name, name)) return h.own;
    if (amd) for (const auto &h : amd_hooks) if (!std::strcmp(h.name, name)) return h.own;
    if (amd && !std::strcmp(name, "vkGetDeviceProcAddr")) return PFN_vkVoidFunction(&DeviceProc);
    return device_proc(d, name);
}
PFN_vkVoidFunction VKAPI_CALL InstanceProc(VkInstance i, const char *name) {
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return PFN_vkVoidFunction(&DeviceProc);
    if (amd && !std::strcmp(name, "vkGetPhysicalDeviceProperties2")) return PFN_vkVoidFunction(&OnProperties);
    return VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(i, name);
}

u64 complaints;
VKAPI_ATTR VkBool32 VKAPI_CALL Complain(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT *data, void *) {
    std::scoped_lock lock{log_mutex};
    // The depth of the UI and the picture without it are not made to be read back, which only the test does.
    if (!logging && (std::strstr(data->pMessageIdName, "srcImage-00186") || std::strstr(data->pMessageIdName, "oldLayout-01212"))) return VK_FALSE;
    ++complaints;
    if (trace) Note(trace->log, "validation: {}", data->pMessage);
    return VK_FALSE;
}

// ---- the game

struct World {
    // Only its images are ever asked for.
    static TextureCache *NewCache() {
        auto *c = static_cast<TextureCache *>(std::calloc(1, sizeof(TextureCache)));
        new (&c->slot_images) Common::SlotVector<Image>;
        new (&c->slot_image_views) Common::SlotVector<ImageView>;
        c->gc_tick = ~0ull;
        return c;
    }
    explicit World(u32 w_, u32 h_) : w{w_}, h{h_}, cache{NewCache()} {
        const auto image = [&](vk::Format format, u32 bits, u64 address, bool depth = false, bool stencil = false) {
            ImageInfo i;
            i.size = {w, h, 1};
            i.resources = {1, 1};
            i.type = AmdGpu::ImageType::Color2D;
            i.pixel_format = format;
            i.num_bits = bits;
            i.guest_address = address;
            i.props.is_depth = depth;
            i.props.has_stencil = stencil;
            return cache->slot_images.insert(*instance, runtime, cache->slot_image_views, i);
        };
        hdr = image(vk::Format::eR16G16B16A16Sfloat, 64, 0x5000000);
        ldr = image(vk::Format::eR8G8B8A8Unorm, 32, 0x6000000);
        depth = image(vk::Format::eD32SfloatS8Uint, 32, 0x7000000, true, true);
        mask = image(vk::Format::eD32Sfloat, 32, 0x8000000, true);
        for (u32 i = 0; i < 2; ++i) {
            shown[i] = image(vk::Format::eB8G8R8A8Srgb, 32, 0x10000000 + i * 0x1000000);
            FrameCapture::AddDisplayBuffer(0x10000000 + i * 0x1000000);
        }
        buffer.emplace(*instance, 0, Room, MemoryType::HostCached);
        camera.SetObjectMotion(&objects);
        objects.enabled = false;
    }
    ~World() {
        scheduler.Finish();
        cache->slot_images.~SlotVector();
        cache->slot_image_views.~SlotVector();
        std::free(cache);
    }
    Image &operator[](ImageId id) { return cache->slot_images[id]; }

    static constexpr u64 Room = 3840ull * 2160 * 16;
    u32 w, h;
    Scheduler scheduler{*instance};
    Runtime runtime{*instance, scheduler};
    TextureCache *cache;
    CameraMotion camera{*instance, scheduler, *cache, runtime};
    ObjectMotion objects{*instance, scheduler};
    SceneTargets targets{*instance, scheduler, runtime, *cache};
    std::optional<FrameGenerator> generator;
    ImageId hdr, ldr, depth, mask, shown[2];
    std::optional<Buffer> buffer;
};

// The upscaler of one side.
struct Side {
    World &w;
    bool blood;
    Up *up;
    // In the game both sides read the same settings; here the original has its own.
    template <typename F> auto Synced(F f) {
        std::memcpy(static_cast<void *>(blood_settings), static_cast<void *>(&BbSettings::Get()), sizeof(Settings));
        auto r = f();
        std::memcpy(static_cast<void *>(&BbSettings::Get()), static_cast<void *>(blood_settings), sizeof(Settings));
        return r;
    }
    Side(World &w_, bool blood_) : w{w_}, blood{blood_} {
        if (blood) {
            up = static_cast<Up *>(std::calloc(1, sizeof(Up)));
            const void *const around[] = {instance, &w.scheduler, w.cache, &w.runtime, &w.camera, &w.targets};
            Synced([&] { Blood<void>(New, up, &around[0], UpscalerDoors::All()); return 0; });
        } else {
            up = new Up{*instance, w.scheduler, *w.cache, w.runtime, w.camera, w.targets};
        }
    }
    ~Side() {
        if (!blood) { delete up; return; }
        Synced([&] { Blood<void>(Free, up); return 0; });
        u64 left = 0;
        for (u64 at : {offsetof(Up, ui_image), offsetof(Up, motion_image), offsetof(Up, output_image), offsetof(Up, ui_views), offsetof(Up, context), offsetof(Up, fsr4)})
            left += *reinterpret_cast<u64 *>(reinterpret_cast<u8 *>(up) + at);
        if (left) std::printf("Blood's upscaler left something behind\n");
        std::free(up);
    }
    void Color(ImageId id) { blood ? Synced([&] { Blood<void>(SceneColor, up, id.index); return 0; }) : (up->OnSceneColor(id), 0); }
    void Blended() { blood ? Synced([&] { Blood<void>(BlendedDraw, up); return 0; }) : (up->OnBlendedSceneDraw(), 0); }
    void Composited() { blood ? Synced([&] { Blood<void>(Composite, up); return 0; }) : (up->OnSceneComposite(), 0); }
    void Compute(u64 hash) { blood ? Synced([&] { Blood<void>(Dispatch, up, hash); return 0; }) : (up->OnDispatch(hash), 0); }
    bool Start() { return blood ? Synced([&] { return Blood<u32>(FrameStart, up); }) != 0 : up->OnFrameStart(); }
    bool Scaling() { return blood ? Synced([&] { return Blood<u32>(Raster, up); }) != 0 : up->RasterScaling(); }
    float Bias() { return blood ? Synced([&] { return Blood<float>(MipBias, up); }) : up->SceneMipBias(); }
    void Drawn(u64 hash, ImageId c, ImageId d, bool native) {
        blood ? Synced([&] { Blood<void>(Draw, up, hash, c.index, d.index, u32(native)); return 0; }) : (up->OnDraw(hash, c, d, native), 0);
    }
    void Target(ImageId id) { blood ? Synced([&] { Blood<void>(ColorTarget, up, id.index); return 0; }) : (up->OnColorTarget(id), 0); }
    bool ColorTo(ImageId id, vk::Format format, Up::Target &t) {
        ImageViewInfo i;
        i.format = format;
        return blood ? Synced([&] { return Blood<u32>(RedirectC, up, id.index, u32(format), &t); }) != 0 : up->RedirectColor(id, i, t);
    }
    bool DepthTo(ImageId id, Up::Target &t) { return blood ? Synced([&] { return Blood<u32>(RedirectD, up, id.index, &t); }) != 0 : up->RedirectDepth(id, t); }
    bool Sampled(ImageId id, const ImageViewInfo &i, vk::ImageView &v, vk::ImageLayout &l) {
        return blood ? Synced([&] { return Blood<u32>(RedirectS, up, id.index, &i, &v, &l); }) != 0 : up->RedirectSampled(id, i, v, l);
    }
    bool Shown(u64 address, Up::Display &d) { return blood ? Synced([&] { return Blood<u32>(ShowDisplay, up, address, &d); }) != 0 : up->DisplayOverride(address, d); }
};

// What the test itself records is not compared.
struct Quiet {
    Scheduler &s;
    explicit Quiet(World &w) : s{w.scheduler} { s.EndRendering(); s.Finish(); logging = false; }
    ~Quiet() { s.Finish(); logging = true; }
};
void Say(std::string what, u64 value) { trace->values.emplace_back(std::move(what), value); }

void Barrier(vk::CommandBuffer cmd) {
    const vk::MemoryBarrier2 all{.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands, .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite | vk::AccessFlagBits2::eMemoryRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands, .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite};
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &all});
}
u64 Hash(const u8 *data, u64 bytes) {
    u64 h[4] = {1, 2, 3, 4};
    for (u64 i = 0; i + 32 <= bytes; i += 32) {
        u64 v[4];
        std::memcpy(v, data + i, 32);
        for (u32 k = 0; k < 4; ++k) { h[k] = (h[k] ^ v[k]) * 0x9e3779b97f4a7c15; h[k] ^= h[k] >> 29; }
    }
    for (u64 i = bytes & ~31ull; i < bytes; ++i) h[0] = (h[0] ^ data[i]) * 0x100000001b3;
    return (h[0] ^ h[1] * 3 ^ h[2] * 5 ^ h[3] * 7) * 0x9e3779b97f4a7c15;
}
std::string keep; // BB_TEST_KEEP: where the images themselves go
std::string where;
void Shot(World &w, const char *name, vk::Image image, u32 width, u32 height, u32 pixel, vk::ImageAspectFlags aspect, vk::ImageLayout layout) {
    if (!image) { Say(where + name + " missing", 0); return; }
    const auto cmd = w.scheduler.CommandBuffer();
    Barrier(cmd);
    cmd.copyImageToBuffer(image, layout, w.buffer->Handle(), vk::BufferImageCopy{.imageSubresource = {aspect, 0, 0, 1}, .imageExtent = {width, height, 1}});
    Barrier(cmd);
    w.scheduler.Finish();
    const u64 bytes = u64(width) * height * pixel;
    vmaInvalidateAllocation(instance->GetAllocator(), w.buffer->buffer.allocation, 0, VK_WHOLE_SIZE);
    const u8 *data = w.buffer->mapped_data.data();
    Say(where + name + fmt::format(" {}x{}", width, height), Hash(data, bytes));
    // An image of one color would prove nothing.
    bool flat = true;
    for (u64 i = 8; flat && i + 8 <= bytes; i += 8) flat = !std::memcmp(data, data + i, 8);
    Say(where + name + " is flat", flat);
    if (!keep.empty()) {
        std::string file = fmt::format("{}{}_{}x{}_{}.raw", where, name, width, height, pixel);
        for (auto &c : file) if (c == ' ' || c == ',' || c == ':') c = '_';
        file = fmt::format("{}/{}/{}", keep, trace == &traces[1] ? "blood" : "cpp", file);
        std::filesystem::create_directories(std::filesystem::path{file}.parent_path());
        std::ofstream{file, std::ios::binary}.write(reinterpret_cast<const char *>(data), std::streamsize(bytes));
    }
}
void NativeShot(World &w, const char *name, ImageId id, u32 pixel) {
    auto &image = w[id];
    w.runtime.Transit(&image, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
    w.runtime.FlushBarriers();
    Shot(w, name, image.GetImage(), w.w, w.h, pixel, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eTransferSrcOptimal);
}

// What a frame of the game has drawn: moving patterns.
void Fill(World &w, ImageId id, int frame, u32 kind, u32 top = 0, u32 rows = ~0u) {
    auto &image = w[id];
    rows = std::min(rows, w.h - top);
    u8 *data = w.buffer->mapped_data.data();
    const u32 block = 200 + u32(frame) * 12;
    for (u32 y = 0; y < rows; ++y) {
        for (u32 x = 0; x < w.w; ++x) {
            const u32 at = y * w.w + x, yy = y + top;
            const bool inside = x >= block && x < block + 180 && yy >= 300 && yy < 520;
            const u32 noise = ((x + u32(frame) * 2) * 0x9e37 ^ yy * 0x79b9) >> 4 & 0xff;
            if (kind == 0) {
                const u16 v[4] = {u16(0x3000 + ((x * 3 + noise) & 0x7ff) + inside * 0x800), u16(0x3200 + ((yy * 5 + noise) & 0x7ff)), u16(0x2c00 + ((x + yy) & 0xfff)), 0x3c00};
                std::memcpy(data + at * 8, v, 8);
            } else if (kind == 1) {
                const u32 v = ((x + u32(frame) * 2) * 255 / w.w & 255) | (yy * 255 / w.h & 255) << 8 | (inside ? 240 : noise) << 16 | 0xff000000;
                std::memcpy(data + at * 4, &v, 4);
            } else {
                const float v = inside ? 0.6f : 0.93f + float((x + yy * 2) & 4095) * 0.000015f;
                std::memcpy(data + at * 4, &v, 4);
            }
        }
    }
    vmaFlushAllocation(instance->GetAllocator(), w.buffer->buffer.allocation, 0, VK_WHOLE_SIZE);
    w.runtime.Transit(&image, vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
    w.runtime.FlushBarriers();
    const auto cmd = w.scheduler.CommandBuffer();
    Barrier(cmd);
    const auto aspect = kind == 2 ? vk::ImageAspectFlagBits::eDepth : vk::ImageAspectFlagBits::eColor;
    cmd.copyBufferToImage(w.buffer->Handle(), image.GetImage(), vk::ImageLayout::eTransferDstOptimal,
        vk::BufferImageCopy{.imageSubresource = {aspect, 0, 0, 1}, .imageOffset = {0, s32(top), 0}, .imageExtent = {w.w, rows, 1}});
    if (kind == 2 && image.info.props.has_stencil)
        cmd.clearDepthStencilImage(image.GetImage(), vk::ImageLayout::eTransferDstOptimal, vk::ClearDepthStencilValue{0, 7}, vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eStencil, 0, 1, 0, 1});
    w.scheduler.Finish();
}
// Draws a rectangle of one color into what the game's draw would go to.
void Rect(World &w, const Up::Target &c, const Up::Target *d, bool stencil, vk::Rect2D area, std::array<float, 4> color, bool whole = false) {
    const auto cmd = w.scheduler.CommandBuffer();
    Barrier(cmd);
    const vk::RenderingAttachmentInfo ca{.imageView = c.view, .imageLayout = c.layout, .loadOp = whole ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore, .clearValue = vk::ClearValue{.color = {.float32 = std::array{0.1f, 0.2f, 0.3f, 1.0f}}}};
    vk::RenderingAttachmentInfo da{};
    if (d) da = {.imageView = d->view, .imageLayout = d->layout, .loadOp = vk::AttachmentLoadOp::eLoad, .storeOp = vk::AttachmentStoreOp::eStore};
    cmd.beginRendering({.renderArea = {{0, 0}, {c.width, c.height}}, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca,
        .pDepthAttachment = d ? &da : nullptr, .pStencilAttachment = d && stencil ? &da : nullptr});
    std::array<vk::ClearAttachment, 2> what{{{vk::ImageAspectFlagBits::eColor, 0, vk::ClearValue{.color = {.float32 = color}}},
        {vk::ImageAspectFlagBits::eDepth | (stencil ? vk::ImageAspectFlagBits::eStencil : vk::ImageAspectFlags{}), 0, vk::ClearValue{.depthStencil = {0.25f, 3}}}}};
    const vk::ClearRect rect{.rect = area, .layerCount = 1};
    cmd.clearAttachments(d ? 2 : 1, what.data(), 1, &rect);
    cmd.endRendering();
    Barrier(cmd);
}

// The camera turns and walks a little in every frame.
void Look(CameraMotion::Camera &c, int frame) {
    const float a = float(frame) * 0.004f, s = std::sin(a), k = std::cos(a);
    c.inv_view = {k, 0, s, float(frame) * 0.02f, 0, 1, 0, 1.5f, -s, 0, k, float(frame) * 0.03f};
    const auto &i = c.inv_view;
    for (u32 r = 0; r < 3; ++r) {
        c.view[r * 4 + 3] = 0;
        for (u32 q = 0; q < 3; ++q) { c.view[r * 4 + q] = i[q * 4 + r]; c.view[r * 4 + 3] -= i[q * 4 + r] * i[q * 4 + 3]; }
    }
    c.proj = {1.35f, 2.4f, 1.0f, -0.1f};
    c.valid = true;
}

struct Case {
    const char *name;
    // A letter for each frame: w the world, m a menu, d a menu whose UI has no stencil at first, - nothing, W the world without images compared.
    std::string frames;
    std::function<void(int, Settings &, World &, Side &)> set;
    std::vector<std::pair<const char *, const char *>> env{};
    u32 w = 1920, h = 1080;
    bool objects = false, generate = false;
    const char *card = ""; // see Card
};

void Frame(World &w, Side &s, const Case &c, int f, char kind) {
    auto &v = BbSettings::Get();
    const auto mip = std::bit_cast<u32>(s.Bias());
    Say(where + "scene bias", mip);
    Say(where + "raster scaling", s.Scaling());
    const bool world = kind == 'w' || kind == 'W', compared = kind != 'W';
    const bool session = w.w != 1920;
    if (kind != '-') {
        Quiet quiet{w};
        Fill(w, w.hdr, f, 0);
        Fill(w, w.ldr, f, 1);
        Fill(w, w.depth, f, 2);
    }
    if (world) {
        Look(w.camera.current, f);
        Look(w.camera.previous, f - 1);
        w.camera.depth_id = w.depth;
        w.camera.render_size = {session ? w.w - 4 : w.w, w.h};
        if (c.objects) {
            Quiet quiet{w};
            const u32 ow = session ? w.w - 4 : w.targets.Size().width, oh = session ? w.h : w.targets.Size().height;
            w.objects.enabled = true;
            w.objects.EnsureImage(ow, oh);
            const auto cmd = w.scheduler.CommandBuffer();
            const vk::ImageMemoryBarrier2 b{.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands, .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands, .dstAccessMask = vk::AccessFlagBits2::eMemoryWrite, .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eGeneral, .image = vk::Image(w.objects.image), .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}};
            cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b});
            Rect(w, {*w.objects.view, vk::ImageLayout::eGeneral, ow, oh}, nullptr, false, {{100, 100}, {300, 200}}, {3.0f, -2.0f, 0.5f, 1.0f}, true);
            w.objects.image_layout = vk::ImageLayout::eGeneral;
            w.objects.written = true;
        }
    }
    if (c.set) c.set(f, v, w, s);
    // The time between frames is taken as 16.6 ms then.
    s.up->last_frame = {};
    if (world) {
        s.Target(w.ldr);
        s.Color(w.hdr);
        s.Blended();
        s.Blended();
        if (s.up->snapshot_taken) {
            Quiet quiet{w};
            if (s.up->RasterScaling()) {
                ImageViewInfo i;
                i.format = vk::Format::eR16G16B16A16Sfloat;
                const auto t = w.targets.Attachment(w.hdr, i);
                Rect(w, {t.view, t.layout, w.targets.Size().width, w.targets.Size().height}, nullptr, false, {{50 + f * 3, 60}, {260, 180}}, {1.5f, 0.7f, 0.2f, 1.0f});
            } else {
                Fill(w, w.hdr, f + 9, 0, 200, 300);
            }
        }
        s.Composited();
    }
    s.Compute(0x1234);
    const auto start = std::chrono::steady_clock::now();
    s.Compute(0x9a9cf8a9);
    if (world) trace->took.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
    s.Compute(0x9a9cf8a9);
    if (kind == '-') { Say(where + "changed", s.Start()); return; }
    s.Target(w.ldr);
    const u64 ui = 0x34e8a281;
    s.Drawn(0x77, w.ldr, w.depth, false);
    s.Drawn(ui, {}, w.depth, false);
    s.Drawn(f % 2 ? ui : 0xa334a845, w.ldr, kind == 'd' ? ImageId{} : w.depth, false);
    s.Drawn(ui, w.ldr, w.depth, true);
    s.Drawn(ui, {}, w.depth, true);
    Up::Target ct{}, dt{};
    const bool to = s.ColorTo(w.ldr, f % 3 == 1 ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm, ct);
    const bool dto = s.DepthTo(w.depth, dt);
    Say(where + "UI redirected", to | dto << 1 | s.DepthTo(w.mask, dt) << 2 | s.ColorTo(w.ldr, vk::Format::eR8G8B8A8Unorm, ct) << 3);
    if (to) {
        Say(where + "UI target", ct.width | u64(ct.height) << 20 | u64(ct.layout) << 40 | u64(ct.native_ui) << 60);
        Quiet quiet{w};
        Rect(w, ct, dto ? &dt : nullptr, true, {{40, 40 + f}, {400, 90}}, {0.9f, 0.8f, 0.1f, 1.0f});
    }
    if (f % 3 == 2) {
        // A mask of the UI in another depth image.
        s.Drawn(ui, {}, w.mask, false);
        s.Drawn(ui, w.ldr, w.mask, false);
        Say(where + "mask's depth redirected", s.DepthTo(w.mask, dt));
        if (s.DepthTo(w.mask, dt)) {
            Quiet quiet{w};
            Rect(w, ct, &dt, false, {{600, 40 + f}, {200, 90}}, {0.2f, 0.8f, 0.9f, 1.0f});
        }
    }
    auto &u = *s.up;
    if (compared) {
        Quiet quiet{w};
        const auto color = vk::ImageAspectFlagBits::eColor;
        const auto general = vk::ImageLayout::eGeneral;
        if (u.dispatched_last_frame) {
            Shot(w, "motion", vk::Image(u.motion_image), u.width, u.height, 4, color, general);
            // FSR 3.1 writes the UI image itself when scaled; FSR 4 may have an image of its own.
            // Without DLSS, FSR 3.1 takes its place and nothing writes this one.
            if (u.resources_taa || (u.context && u.context_hdr) || u.UseDlss())
                Shot(w, "output", vk::Image(u.output_image), u.out_width, u.out_height, 8, color, general);
            if (u.resources_taa) Shot(w, "history", vk::Image(u.taa_history[1 - u.taa_next]), u.out_width, u.out_height, 16, color, general);
            if (u.reported_sharpen_path == decltype(u.reported_sharpen_path)(4)) Shot(w, "sharpened", vk::Image(u.direct_sharpen_image), u.out_width, u.out_height, 8, color, general);
        }
        if (u.opaque_valid) Shot(w, "opaque", vk::Image(u.opaque_image), u.width, u.height, 8, color, general);
        if (u.mask_ready) Shot(w, "reactive", vk::Image(u.reactive_image), u.width, u.height, 1, color, general);
        if (u.ui_phase) {
            Shot(w, "UI", vk::Image(u.ui_image), u.ui_width, u.ui_height, 4, color, general);
            Shot(w, "UI depth", vk::Image(u.ui_depth_image), u.ui_width, u.ui_height, 4, vk::ImageAspectFlagBits::eDepth, general);
        }
        if (w.generator && w.generator->captured) {
            auto &g = *w.generator;
            Shot(w, "generation motion", vk::Image(g.motion_image), g.input_width, g.input_height, 4, color, general);
            Shot(w, "generation depth", vk::Image(g.depth_image), g.input_width, g.input_height, 4, color, general);
            const auto &k = g.capture_camera;
            u64 sum = Hash(reinterpret_cast<const u8 *>(&k.view_to_world), 60 * 4);
            Say(where + "generation camera", sum);
            Say(where + "generation planes", std::bit_cast<u32>(k.near_plane) | u64(std::bit_cast<u32>(k.far_plane)) << 32);
            Say(where + "generation view", std::bit_cast<u32>(k.vertical_fov) | u64(k.has_matrices) << 32 | u64(k.has_world_camera) << 33);
            Say(where + "generation jitter", std::bit_cast<u64>(g.capture_jitter));
        }
        if (w.generator && w.generator->hudless_captured) {
            auto &g = *w.generator;
            const auto turn = [&](vk::ImageLayout from, vk::ImageLayout to) {
                const vk::ImageMemoryBarrier2 b{.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands, .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
                    .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands, .dstAccessMask = vk::AccessFlagBits2::eMemoryRead, .oldLayout = from, .newLayout = to,
                    .image = vk::Image(g.hudless_image), .subresourceRange = {color, 0, 1, 0, 1}};
                w.scheduler.CommandBuffer().pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b});
            };
            turn(vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eTransferSrcOptimal);
            Shot(w, "without UI", vk::Image(g.hudless_image), g.hudless_width, g.hudless_height, 4, color, vk::ImageLayout::eTransferSrcOptimal);
            turn(vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::eShaderReadOnlyOptimal);
        }
        NativeShot(w, "scene", w.hdr, 8);
    }
    if (w.generator) w.generator->Skip();

    Say(where + "changed", s.Start());
    w.camera.SetJitter(u.Jitter());
    w.camera.depth_id = {};
    w.objects.written = false;
    // The game's last pass: the UI's picture into its display buffer.
    const u32 n = u32(f) & 1;
    ImageViewInfo i;
    i.format = vk::Format::eR8G8B8A8Srgb;
    if (f % 2) i.mapping = {vk::ComponentSwizzle::eB, vk::ComponentSwizzle::eG, vk::ComponentSwizzle::eR, vk::ComponentSwizzle::eOne};
    vk::ImageView view{};
    vk::ImageLayout layout{};
    const bool read = s.Sampled(w.ldr, i, view, layout);
    Say(where + "sampled", read | u64(layout) << 8 | u64(s.Sampled(w.hdr, i, view, layout)) << 1 | u64(s.Sampled(w.ldr, i, view, layout)) << 2 | u64(bool(view)) << 3);
    Up::Target t{};
    const bool display = s.ColorTo(w.shown[n], vk::Format::eB8G8R8A8Srgb, t);
    Say(where + "display redirected", display | u64(t.width) << 8 | u64(t.height) << 28 | u64(t.native_ui) << 48);
    if (display) {
        Quiet quiet{w};
        Rect(w, t, nullptr, false, {{10 + f, 20}, {500, 300}}, {0.3f, 0.6f, 0.9f, 1.0f}, true);
    }
    for (u32 k = 0; k < 2; ++k) {
        Up::Display d{};
        const bool found = s.Shown(0x10000000 + k * 0x1000000, d);
        Say(where + fmt::format("display {}", k), found | u64(d.format) << 1 | u64(d.width) << 16 | u64(d.height) << 36);
        if (found && k == n && compared) {
            Quiet quiet{w};
            Shot(w, "shown", d.image, d.width, d.height, 4, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eGeneral);
        }
    }
    s.ColorTo(w.hdr, vk::Format::eR16G16B16A16Sfloat, t);
#define FIELD(x) Say(where + #x, u64(u.x))
    FIELD(applied_preset); FIELD(applied_upscaler); FIELD(applied_upscaler_request); FIELD(applied_fsr_backend); FIELD(applied_output); FIELD(dispatched_last_frame);
    FIELD(last_active); FIELD(last_jitter); FIELD(enabled); FIELD(failed); FIELD(frame_gen_captured); FIELD(hudless_pending); FIELD(trigger_hash); FIELD(scene_color.index);
    FIELD(done_this_frame); FIELD(preset_file_frames); FIELD(snapshot_taken); FIELD(opaque_valid); FIELD(mask_ready); FIELD(jitter_index); FIELD(reset); FIELD(frame_id);
    FIELD(width); FIELD(height); FIELD(out_width); FIELD(out_height); FIELD(context_hdr); FIELD(target_width); FIELD(target_height); FIELD(ui_trigger_vs);
    FIELD(ldr_target.index); FIELD(ui_color.index); FIELD(ui_depth.index); FIELD(ui_phase); FIELD(display_redirect); FIELD(ui_read_barrier); FIELD(depth_blit);
    FIELD(scaled_session); FIELD(ui_width); FIELD(ui_height); FIELD(render_width); FIELD(render_height); FIELD(ui_format); FIELD(ui_depth_format); FIELD(resources_ready);
    FIELD(resources_fsr4); FIELD(resources_taa); FIELD(resources_made); FIELD(scaled_prepared); FIELD(fsr4_failed); FIELD(dlss_failed); FIELD(taa_next); FIELD(view_uses);
    FIELD(reported_sharpen_path); FIELD(reported_sharpen_width); FIELD(reported_sharpen_height); FIELD(direct_sharpen_width); FIELD(direct_sharpen_height);
    FIELD(extra_sharpen_width); FIELD(extra_sharpen_height); FIELD(ui_views.size()); FIELD(ui_image.size_bytes); FIELD(output_image.size_bytes); FIELD(RedirectState());
    Say(where + "context", u.context != nullptr);
    Say(where + "jitter", std::bit_cast<u64>(u.jitter));
#undef FIELD
    // What the menu shows.
    Say(where + "upscaler", u64(v.upscaler.load()) | u64(v.preset.load()) << 8 | u64(v.output_res.load()) << 16 | u64(u32(v.fsr4_fallback_source.load())) << 32);
    Say(where + "active size", u64(v.active_render_width.load()) | u64(v.active_render_height.load()) << 32);
    for (const char *text : {v.fsr4_problem.load(), v.fsr411_problem.load(), v.dlss_problem.load()}) Note(trace->log, "problem: {}", text ? text : "-");
}

using S = BbSettings::Values;
std::function<void(int, S &, World &, Side &)> Choose(int upscaler, int preset, int output, float sharpness = 0.3f, bool sharpen = true, int view = 0, bool reactive = false) {
    return [=](int f, S &v, World &, Side &) {
        if (f != 0) return;
        v.upscaler = upscaler;
        v.preset = preset;
        v.output_res = output;
        v.sharpness = sharpness;
        v.sharpen = sharpen;
        v.debug_view = view;
        v.reactive = reactive;
    };
}
enum { Off, Fsr3, Fsr4, Fsr411, Taa, Dlss_, Fsr412 };
constexpr u64 Bit(u32 n) { return 1ull << n; }
const std::vector<std::pair<const char *, const char *>> Small{{"BB_RENDER_RES", "1284x720"}, {"BB_OUTPUT_RES", "2560x1440"}};

const std::vector<Case> cases = {
    {"off", "wwmwwd", Choose(Off, 0, 1)},
    {"off, 1440p", "mwwmw", Choose(Off, 0, 2)},
    {"off, 720p", "wmw", Choose(Off, 1, 0)},
    {"TAA", "wwwwmwww", Choose(Taa, 3, 1)},
    {"TAA, soft", "www", Choose(Taa, 0, 1, 0.3f, false)},
    {"TAA, very sharp, objects", "wwww", Choose(Taa, 0, 1, 1.7f), {}, 1920, 1080, true},
    {"TAA, 1440p", "mwwwdw", Choose(Taa, 0, 2)},
    {"TAA, 4K", "ww", Choose(Taa, 0, 3, 2.0f)},
    {"TAA, diagnosis", "www", Choose(Taa, 0, 1), {{"BB_TAA_DIAGNOSTICS", "2"}}},
    {"TAA, other ways", "wwwwwww", [](int f, S &v, World &w, Side &s) { Choose(Taa, 0, 1)(f, v, w, s); runtime_disabled_optimizations = f ? Bit(50 + f) : 0; }},
    {"FSR 3.1", "wwwmww", Choose(Fsr3, 0, 1)},
    {"FSR 3.1, quality, very sharp", "wwww", Choose(Fsr3, 1, 1, 1.6f)},
    {"FSR 3.1, performance, soft, objects", "wwww", Choose(Fsr3, 3, 1, 0.3f, false), {}, 1920, 1080, true},
    {"FSR 3.1, balanced, 1440p", "mwwwmw", Choose(Fsr3, 2, 2)},
    {"FSR 3.1, ultra performance, 4K, very sharp", "dwww", Choose(Fsr3, 4, 3, 1.4f)},
    {"FSR 3.1, reactive", "wwww", Choose(Fsr3, 0, 1, 0.3f, true, 0, true)},
    {"FSR 3.1, reactive, quality, mask shown", "wwww", Choose(Fsr3, 1, 1, 0.3f, true, 1, true)},
    {"FSR 3.1, reactive, 1440p", "wwww", Choose(Fsr3, 1, 2, 0.3f, true, 0, true)},
    {"FSR 3.1, motion shown", "www", Choose(Fsr3, 1, 1, 0.3f, true, 2)},
    {"FSR 3.1, motion shown, 1440p, objects", "wwww", Choose(Fsr3, 1, 2, 0.3f, true, 2), {}, 1920, 1080, true},
    {"FSR 3.1, startup size", "mwwwmww", Choose(Fsr3, 1, 2), Small, 1288, 720},
    {"off, startup size", "mww", Choose(Off, 0, 2), Small, 1288, 720},
    {"TAA, startup size", "mww", Choose(Taa, 0, 2), Small, 1288, 720},
    {"DLSS", "wwwmww", Choose(Dlss_, 0, 1)},
    {"DLSS, quality", "wwww", Choose(Dlss_, 1, 1, 1.3f)},
    {"DLSS, performance, 1440p", "mwwwmw", Choose(Dlss_, 3, 2)},
    {"DLSS, balanced, 4K, motion shown", "wwww", Choose(Dlss_, 2, 3, 0.3f, true, 2), {}, 1920, 1080, true},
    {"DLSS, startup size", "mwww", Choose(Dlss_, 1, 2), Small, 1288, 720},
    {"FSR 4", "wwwmw", Choose(Fsr4, 0, 1)},
    {"FSR 4, quality", "www", Choose(Fsr4, 1, 1, 1.5f)},
    {"FSR 4, balanced, 1440p", "mwwwmw", Choose(Fsr4, 2, 2)},
    {"FSR 4, performance, 4K", "www", Choose(Fsr4, 3, 3)},
    {"FSR 4.1.1", "wwwmw", Choose(Fsr411, 0, 1)},
    {"FSR 4.1.1, quality, 1440p", "mwwww", Choose(Fsr411, 1, 2)},
    {"FSR 4.1.1, performance, 4K, soft", "www", Choose(Fsr411, 3, 3, 0.3f, false)},
    {"FSR 4.1.2, quality, 1440p", "mwww", Choose(Fsr412, 1, 2, 1.2f)},
    {"another choice in every frame", "wwwwwmwwwwwwwwwwwmww", [](int f, S &v, World &, Side &) {
        static constexpr int all[][5] = {{Taa, 0, 1, 1, 0}, {Taa, 0, 1, 0, 0}, {Fsr3, 1, 1, 1, 0}, {Fsr3, 3, 1, 1, 0}, {Fsr3, 3, 2, 1, 0}, {Fsr3, 3, 2, 1, 0}, {Off, 3, 2, 1, 0},
            {Off, 0, 1, 1, 0}, {Dlss_, 1, 1, 1, 0}, {Dlss_, 1, 2, 1, 1}, {Dlss_, 1, 2, 1, 1}, {Fsr4, 1, 2, 1, 1}, {Fsr4, 1, 2, 1, 2}, {Taa, 1, 2, 1, 2}, {Taa, 1, 5, 1, 2},
            {Fsr3, 1, 5, 1, 2}, {Fsr3, 4, 4, 1, 2}, {Fsr3, 4, 0, 1, 2}, {Fsr411, 1, 1, 1, 3}, {Fsr412, 1, 1, 1, 3}};
        const auto &a = all[f];
        v.upscaler = a[0]; v.preset = a[1]; v.output_res = a[2]; v.jitter = a[3]; v.upscaler_request = unsigned(a[4]); v.fsr411_backend = f > 17;
    }},
    {"switches", "wwwwwww", [](int f, S &v, World &w, Side &s) {
        Choose(Fsr3, 1, 1, 0.3f, true, 0, true)(f, v, w, s);
        runtime_disabled_optimizations = f == 1 ? Bit(24) : f == 2 ? Bit(25) : f == 3 ? Bit(26) : f == 4 ? Bit(27) : f == 5 ? Bit(28) : 0;
    }},
    {"no upscaler at all", "wwm", Choose(Fsr3, 1, 1), {{"BB_UPSCALER", "none"}}},
    {"other shaders", "ww", Choose(Fsr3, 1, 1), {{"BB_UPSCALE_BEFORE_CS", "1234"}, {"BB_UI_TRIGGER_VS", "0x77"}}},
    {"frame generation", "wwmw", [](int f, S &v, World &w, Side &s) { Choose(Off, 0, 1)(f, v, w, s); v.frame_gen = 1; }, {}, 1920, 1080, true, true},
    {"frame generation, FSR 3.1", "wwmw", [](int f, S &v, World &w, Side &s) { Choose(Fsr3, 1, 1)(f, v, w, s); v.frame_gen = 1; }, {}, 1920, 1080, false, true},
    {"frame generation, DLSS, 1440p", "mwwm", [](int f, S &v, World &w, Side &s) { Choose(Dlss_, 1, 2)(f, v, w, s); v.frame_gen = 1; }, {}, 1920, 1080, false, true},
    {"frame generation, startup size", "mww", [](int f, S &v, World &w, Side &s) { Choose(Fsr3, 1, 2)(f, v, w, s); v.frame_gen = 1; }, Small, 1288, 720, false, true},
    {"presets of a file", std::string(66, '-') + "ww", [](int f, S &v, World &w, Side &s) {
        Choose(Off, 0, 1)(f, v, w, s);
        if (f == 0) std::ofstream{"up_test_presets"} << "1 2 1";
        if (f == 67) std::filesystem::remove("up_test_presets");
    }},
    {"pictures, TAA", std::string(34, 'W'), [](int f, S &v, World &w, Side &s) {
        Choose(Taa, 0, 1)(f, v, w, s);
        if (f == 0) { std::ofstream{"up_test_dump"} << 1; }
        if (f == 5) { std::ofstream{"up_test_present"} << 1; }
    }, {{"BB_TAA_DIAGNOSTICS", "1"}}, 1920, 1080, true},
    {"pictures, DLSS, 1440p", std::string(34, 'W'), [](int f, S &v, World &w, Side &s) {
        Choose(Dlss_, 1, 2)(f, v, w, s);
        if (f == 0) { std::ofstream{"up_test_dump"} << 1; std::ofstream{"up_test_present"} << 1; }
    }, {}, 1920, 1080, true},
};

#include "upscaler_amd_cases.h"
const std::vector<Case> &Cases() { return amd ? amd_cases : cases; }

void Env(const char *name, const char *value) { _putenv_s(name, value); }

// Everything on the standard output goes to a file while it lives.
struct Listen {
    int saved, file;
    static constexpr const char *Path = "up_test_log";
    Listen() {
        std::fflush(stdout);
        std::setvbuf(stdout, nullptr, _IONBF, 0); // in order with Blood's lines
        saved = _dup(1);
        file = _open(Path, _O_RDWR | _O_CREAT | _O_TRUNC | _O_BINARY, 0600);
        _dup2(file, 1);
        SetStdHandle(STD_OUTPUT_HANDLE, HANDLE(_get_osfhandle(1)));
    }
    std::string End() {
        std::fflush(stdout);
        _dup2(saved, 1);
        _close(saved);
        _close(file);
        SetStdHandle(STD_OUTPUT_HANDLE, HANDLE(_get_osfhandle(1))); // the first one is closed by now
        std::ifstream in{Path, std::ios::binary};
        std::string all{std::istreambuf_iterator<char>{in}, {}};
        all = std::regex_replace(all, std::regex{"\r"}, "");
        all = std::regex_replace(all, std::regex{"_ms=[0-9.]+"}, "_ms=T");
        return std::regex_replace(all, std::regex{"[0-9.]+ ms"}, "T ms");
    }
};
// The first lines that differ.
u64 Differ(const char *what, const std::string &a, const std::string &b) {
    if (a == b) return 0;
    std::istringstream x{a}, y{b};
    std::string p, q, before;
    for (u32 line = 1;; ++line) {
        const bool m = bool(std::getline(x, p)), n = bool(std::getline(y, q));
        if (m && n && p == q) { before = p; continue; }
        if (!m && !n) return 0;
        std::printf("  %s, line %u, after \"%s\":\n    Blood %s\n    C++   %s\n", what, line, before.c_str(), m ? p.c_str() : "(ends)", n ? q.c_str() : "(ends)");
        return 1;
    }
}
} // namespace

REF void ref_up_open(u64 *out, const u64 *blood_ports, u64 *settings, u64 settings_bytes) {
    ports = blood_ports;
    blood_settings = settings;
    if (settings_bytes != sizeof(Settings)) std::printf("the settings have another size\n");
    if (const char *k = std::getenv("BB_TEST_KEEP")) keep = k;
    Env("BB_DUMP_TRIGGER", "up_test_dump");
    Env("BB_DUMP_DIR", "up_test_cpp");
    Env("BB_DUMP_FRAMES", "2");
    Env("BB_PRESENT_DUMP_TRIGGER", "up_test_present");
    Env("BB_PRESENT_DUMP_COUNT", "2");
    Env("BB_PRESET_FILE", "up_test_presets");
    for (const char *f : {"up_test_dump", "up_test_present", "up_test_presets"}) std::filesystem::remove(f);
    for (const char *d : {"up_test_cpp", "up_test_blood"}) { std::filesystem::remove_all(d); std::filesystem::create_directories(d); }
    Env("VK_LAYER_DUPLICATE_MESSAGE_LIMIT", "0");
    Env("VK_LAYER_ENABLE_MESSAGE_LIMIT", "false");
    const auto validation = [] { const char *v = std::getenv("BB_TEST_VALIDATION"); return !v || v[0] != '0'; }();
    every_image = amd;
    if (amd) PatchImports([](const char *name) { return !std::strcmp(name, "vkGetPhysicalDeviceProperties2") ? reinterpret_cast<void *>(&OnProperties) : nullptr; });
    instance = new Instance(-1, validation);
    auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
    device_proc = d.vkGetDeviceProcAddr;
    if (validation) {
        const VkDebugUtilsMessengerCreateInfoEXT info{.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
            .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT, .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, .pfnUserCallback = Complain};
        VkDebugUtilsMessengerEXT messenger;
        PFN_vkCreateDebugUtilsMessengerEXT(d.vkGetInstanceProcAddr(instance->GetInstance(), "vkCreateDebugUtilsMessengerEXT"))(instance->GetInstance(), &info, nullptr, &messenger);
    }
#define OWN(name, f) d.name = PFN_##name(&f)
    OWN(vkCreateImageView, OnView); OWN(vkCreateDescriptorSetLayout, OnSetLayout); OWN(vkCreatePipelineLayout, OnLayout); OWN(vkCreateSampler, OnSampler);
    OWN(vkCmdPipelineBarrier2, OnBarrier); OWN(vkCmdPipelineBarrier2KHR, OnBarrier); OWN(vkCmdBindPipeline, OnBind); OWN(vkCmdPushDescriptorSet, OnPushSet);
    OWN(vkCmdPushDescriptorSetKHR, OnPushSet); OWN(vkCmdPushConstants, OnPush); OWN(vkCmdDispatch, OnDispatch); OWN(vkCmdBlitImage, OnBlit); OWN(vkCmdCopyImage, OnCopy);
    OWN(vkCmdCopyImageToBuffer, OnToBuffer); OWN(vkCmdClearColorImage, OnClear); OWN(vkCmdClearDepthStencilImage, OnClearDepth);
    HookAllocator();
    if (amd) {
        OWN(vkCreateImage, OnImage); OWN(vkCreateBuffer, OnBuffer); OWN(vkAllocateMemory, OnMemory); OWN(vkCreateSemaphore, OnSemaphore); OWN(vkCreateShaderModule, OnShader);
        OWN(vkImportSemaphoreWin32HandleKHR, OnImportSemaphore); OWN(vkCmdCopyBufferToImage, OnFromBuffer); OWN(vkCmdPipelineBarrier, OnOldBarrier); OWN(vkCmdCopyBuffer, OnCopyBuffer);
        OWN(vkCmdFillBuffer, OnFillBuffer); OWN(vkQueueSubmit2, OnSubmit); OWN(vkQueueSubmit2KHR, OnSubmit); OWN(vkGetDeviceProcAddr, DeviceProc);
        PatchImports([](const char *name) -> void * {
            for (const auto &h : hooks) if (!std::strcmp(h.name, name)) return reinterpret_cast<void *>(h.own);
            for (const auto &h : amd_hooks) if (!std::strcmp(h.name, name)) return reinterpret_cast<void *>(h.own);
            return !std::strcmp(name, "vkGetDeviceProcAddr") ? reinterpret_cast<void *>(&DeviceProc) : nullptr;
        });
        PatchDirectX();
    }
#undef OWN
    const u64 all[] = {u64(&InstanceProc), u64(VkInstance(instance->GetInstance())), u64(VkPhysicalDevice(instance->GetPhysicalDevice())),
        u64(VkDevice(instance->GetDevice())), u64(instance->GetAllocator()), Cases().size(), validation};
    std::memcpy(out, all, sizeof(all));
}
REF const char *ref_up_name(u64 n) { return Cases()[n].name; }

// `slot`: whose place in the comparison the run takes.
REF void ref_up_run(u64 n, u64 blood, u64 slot) {
    const Case &c = Cases()[n];
    traces[slot] = {};
    {
        std::scoped_lock lock{log_mutex};
        trace = &traces[slot];
        named.clear();
        names = 0;
    }
    BbSettings::Get().~Settings();
    new (&BbSettings::Get()) Settings;
    runtime_disabled_optimizations = 0;
    Env("BB_DUMP_DIR", slot ? "up_test_blood" : "up_test_cpp");
    std::vector<std::pair<const char *, std::string>> before;
    for (const auto &[name, value] : c.env) {
        const char *was = std::getenv(name);
        before.emplace_back(name, was ? was : "");
        Env(name, value);
    }
    const Card card{c.card};
    Listen listen;
    {
        World w{c.w, c.h};
        logging = true;
        if (c.set) {
            // Loaded before the upscaler is made.
            alignas(Side) static u8 none[sizeof(Side)];
            c.set(0, BbSettings::Get(), w, reinterpret_cast<Side &>(none));
        }
        Side s{w, blood != 0};
        if (c.generate) {
            w.generator.emplace(*instance, w.scheduler);
            s.up->SetFrameGenerator(&*w.generator);
        }
        for (int f = 0; f < int(c.frames.size()); ++f) {
            where = fmt::format("{}, frame {}: ", c.name, f);
            Frame(w, s, c, f, c.frames[u64(f)]);
        }
        w.scheduler.EndRendering();
        w.scheduler.Finish();
        logging = false;
        // Pictures are written on the scheduler's own thread, which leaves what it has not reached.
        std::promise<void> written;
        w.scheduler.DeferPriorityOperation([&] { written.set_value(); });
        w.scheduler.Finish();
        written.get_future().wait();
        if (w.generator) { w.generator->Release(); w.scheduler.Finish(); w.generator.reset(); }
        // The original leaves its cached views, which are the end of the game there.
        if (!blood) for (auto &e : s.up->view_cache) if (e.view) instance->GetDevice().destroyImageView(e.view);
    }
    // DLSS keeps its history for the whole process: the next side begins without one.
    if (auto *dlss = Dlss::Get()) dlss->ReleaseFeature();
    for (const auto &[name, value] : before) Env(name, value.c_str());
    runtime_disabled_optimizations = 0;
    std::string said = listen.End();
    std::scoped_lock lock{log_mutex};
    said = std::regex_replace(said, std::regex{"(Staging: |Object motion: storage path|Frame generation: the picture before)[^\n]*\n"}, ""); // once in the process
    trace->log += std::regex_replace(said, std::regex{"up_test_(cpp|blood)"}, "DIR");
    trace->log = std::regex_replace(trace->log, std::regex{"0x[0-9a-f]+"}, "HANDLE");
    trace = nullptr;
    if (std::getenv("BB_TEST_TALK")) std::printf("%s", traces[slot].log.c_str());
}

// Case `n` of whether AMD's DLLs can run: which question and for which adapter, then the original's answer; 0: no more.
// What makes it fail stays for Blood's question after it.
REF u64 ref_up_probe(u64 n, u64 *out) {
    static const struct { u64 which; const char *fake; u32 vendor; int adapter; } all[] = {
        {0, "", AmdVendor, 0}, {0, "", 0x10de, 0}, {1, "", AmdVendor, 0}, {1, "", 0x10de, 0}, {1, "", AmdVendor, 1}, {1, "", AmdVendor, 2}, {1, "names1=3", AmdVendor, 0}, {1, "names2=3", AmdVendor, 0},
        {1, "count=0", AmdVendor, 0}, {1, "count=65", AmdVendor, 0}, {1, "names=without", AmdVendor, 0}, {1, "", AmdVendor, 3}, {2, "", AmdVendor, 0}, {2, "", 0x10de, 0}, {2, "", AmdVendor, 1}, {2, "", AmdVendor, 2},
        {2, "names1=3", AmdVendor, 0}, {2, "names2=3", AmdVendor, 0}, {2, "count=0", AmdVendor, 0}, {2, "count=65", AmdVendor, 0}, {2, "more=1", AmdVendor, 0}, {2, "names=without", AmdVendor, 0}, {2, "names=added", AmdVendor, 0},
    };
    std::error_code e;
    std::filesystem::rename("gone.dll", "amd_fidelityfx_upscaler_dx12.dll", e);
    if (n >= std::size(all)) { Env("BB_FAKE_FSR", ""); return 0; }
    const auto &c = all[n];
    Env("BB_FAKE_FSR", c.fake);
    vendor = c.vendor;
    u8 luid[8]{};
    if (c.adapter == 0 || c.adapter == 3) std::memcpy(luid, adapter_luid, 8);
    if (c.adapter == 2) luid[5] = 0x77;
    if (c.adapter == 3) std::filesystem::rename("amd_fidelityfx_upscaler_dx12.dll", "gone.dll", e);
    const auto answer = c.which == 0 ? ProbeFsrDx12Interop(instance->GetPhysicalDevice()) : c.which == 1 ? ProbeFsr411Dx12(luid) : ProbeFsr412Dx12(luid);
    out[0] = c.which;
    std::memcpy(out + 1, luid, 8);
    out[2] = u32(FsrSupportCode(answer));
    std::snprintf(reinterpret_cast<char *>(out + 8), 500, "%s", answer.detail.c_str());
    return 1;
}

// Values compared, those that differ, pictures, lines of commands, the validation layer's complaints (Blood's and C++'s),
// and how many of those that differ are pictures.
REF void ref_up_compare(u64 n, u64 *out) {
    const auto &a = traces[1], &b = traces[0];
    u64 bad = 0, images = 0, pictures = 0;
    if (a.values.size() != b.values.size()) { std::printf("  %zu and %zu values\n", a.values.size(), b.values.size()); ++bad; }
    for (u64 i = 0; i < std::min(a.values.size(), b.values.size()); ++i) {
        images += a.values[i].first.ends_with(" is flat");
        if (a.values[i] == b.values[i]) continue;
        const auto flat = [&](u64 k) { return k < a.values.size() && a.values[k].first.ends_with(" is flat"); };
        pictures += flat(i) || flat(i + 1);
        if (++bad <= 12) std::printf("  %s: Blood %llx, C++ (%s) %llx\n", a.values[i].first.c_str(), a.values[i].second, b.values[i].first == a.values[i].first ? "same" : b.values[i].first.c_str(), b.values[i].second);
    }
    for (const auto &[what, value] : a.values) if (value && what.ends_with(" is flat")) std::printf("  %s\n", what.c_str());
    bad += Differ("commands", a.commands, b.commands);
    // Images and their views are made in another order.
    const auto sorted = [](const std::string &s) {
        std::multiset<std::string> all;
        std::istringstream in{s};
        for (std::string line; std::getline(in, line);) all.insert(line + "\n");
        std::string out;
        for (auto &line : all) out += line;
        return out;
    };
    bad += Differ("made", sorted(a.made), sorted(b.made));
    bad += Differ("log", a.log, b.log);
    if (std::getenv("BB_TEST_RECORD") && a.took.size() > 1) {
        // The first makes everything.
        const auto best = [](const Trace &t) { return *std::min_element(t.took.begin() + 1, t.took.end()); };
        std::printf("  recorded in %.1f us, C++ %.1f us; the first %.1f ms, C++ %.1f ms\n", best(a), best(b), a.took[0] / 1000, b.took[0] / 1000);
    }
    const auto lines = [](const std::string &s, const std::string &what) { u64 k = 0; for (u64 at = 0; (at = s.find(what, at)) != std::string::npos; ++at) ++k; return k; };
    out[0] = a.values.size(); out[1] = bad; out[2] = images; out[3] = lines(a.commands, "\n") + lines(a.made, "\n"); out[4] = lines(a.log, "validation: "); out[5] = lines(b.log, "validation: "); out[6] = pictures;
    if (out[4]) { const auto at = a.log.find("validation: "); std::printf("  %s\n", a.log.substr(at, 700).c_str()); }
    std::fflush(stdout);
}
// The files of the "pictures" cases.
REF u64 ref_up_files(u64 *count) {
    u64 bad = 0;
    *count = 0;
    const auto read = [](const std::filesystem::path &p) { std::ifstream in{p, std::ios::binary}; return std::string{std::istreambuf_iterator<char>{in}, {}}; };
    for (const auto &e : std::filesystem::directory_iterator{"up_test_cpp"}) {
        ++*count;
        if (read(e.path()) != read(std::filesystem::path{"up_test_blood"} / e.path().filename())) { ++bad; std::printf("  %s differs\n", e.path().filename().string().c_str()); }
    }
    for (const auto &e : std::filesystem::directory_iterator{"up_test_blood"})
        if (!std::filesystem::exists(std::filesystem::path{"up_test_cpp"} / e.path().filename())) { ++bad; std::printf("  only Blood wrote %s\n", e.path().filename().string().c_str()); }
    std::filesystem::remove_all("up_test_cpp");
    std::filesystem::remove_all("up_test_blood");
    std::filesystem::remove("up_test_log");
    return bad;
}

// Nanoseconds for each of the calls that come with every draw or pass, as the rasterizer makes them in the scene with
// TAA and then in the UI at 1440p: Blood's, then the original's.
REF void ref_up_time(u64 *out) {
    BbSettings::Get().upscaler = Taa;
    BbSettings::Get().output_res = 2;
    u64 at = 0;
    Listen listen;
    for (u32 blood = 2; blood-- > 0;) {
        World w{1920, 1080};
        Side s{w, blood != 0};
        // The settings stay as they are: both read them where they are.
        s.Synced([] { return 0; });
        s.Start();
        w.camera.depth_id = w.depth;
        at = blood ? 0 : 10;
        constexpr u64 N = 2'000'000;
        const auto time = [&](auto own, auto original) {
            u64 best = ~0ull;
            for (u32 round = 0; round < 5; ++round) {
                const auto t = std::chrono::steady_clock::now();
                if (blood) for (u64 i = 0; i < N; ++i) own(); else for (u64 i = 0; i < N; ++i) original();
                best = std::min(best, u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t).count()));
            }
            out[at++] = best * 100 / N;
        };
        volatile u64 sink = 0;
        Up::Target t{};
        ImageViewInfo i;
        i.format = vk::Format::eR8G8B8A8Unorm;
        time([&] { Blood<void>(ColorTarget, s.up, w.ldr.index); }, [&] { s.up->OnColorTarget(w.ldr); });
        time([&] { Blood<void>(Draw, s.up, u64(0x77), w.hdr.index, w.depth.index, 0u); }, [&] { s.up->OnDraw(0x77, w.hdr, w.depth, false); });
        time([&] { Blood<void>(BlendedDraw, s.up); }, [&] { s.up->OnBlendedSceneDraw(); });
        time([&] { sink = sink + Blood<u32>(Raster, s.up); }, [&] { sink = sink + s.up->RasterScaling(); });
        time([&] { sink = sink + u64(Blood<float>(MipBias, s.up)); }, [&] { sink = sink + u64(s.up->SceneMipBias()); });
        time([&] { sink = sink + Blood<u32>(RedirectC, s.up, w.hdr.index, u32(i.format), &t); }, [&] { sink = sink + s.up->RedirectColor(w.hdr, i, t); });
        s.Drawn(0x34e8a281, w.ldr, w.depth, false);
        time([&] { sink = sink + Blood<u32>(RedirectC, s.up, w.ldr.index, u32(i.format), &t); }, [&] { sink = sink + s.up->RedirectColor(w.ldr, i, t); });
        time([&] { sink = sink + Blood<u32>(RedirectD, s.up, w.depth.index, &t); }, [&] { sink = sink + s.up->RedirectDepth(w.depth, t); });
        s.up->display_redirect = true;
        vk::ImageView v{};
        vk::ImageLayout l{};
        time([&] { sink = sink + Blood<u32>(RedirectS, s.up, w.ldr.index, &i, &v, &l); }, [&] { sink = sink + s.up->RedirectSampled(w.ldr, i, v, l); });
        w.scheduler.EndRendering();
        w.scheduler.Finish();
    }
    listen.End();
}

#include "../ref/frame_gen.h"
