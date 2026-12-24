// The images' values, views, samplers, barriers and tiling with a Vulkan device of their own, for gpu_tests/image.blood.
// The same file goes into out/ref/bbgpuref.dll with the original, and into a bbhost.dll for the tests, where the same
// calls reach Blood through its glue (how to build that: gpu_tests/image.blood).
#include <chrono>
#include <memory>
#include <new>
#include <fmt/format.h>
#include "core/libraries/videoout/buffer.h"
#include "shader_recompiler/resource.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/blit_helper.h"
#include "video_core/texture_cache/host_compatibility.h"
#include "video_core/texture_cache/image.h"
#include "video_core/texture_cache/sampler.h"
#include "video_core/texture_cache/tile_manager.h"
#define TEST extern "C" __declspec(dllexport)
using namespace VideoCore;
using Vulkan::Instance;
using Views = Common::SlotVector<ImageView>;

namespace {
struct World {
    explicit World(const Instance &i)
        : scheduler{i}, runtime{i, scheduler}, stream{i, scheduler, MemoryType::Stream, 4u << 20}, tiles{i, scheduler, runtime, stream},
          up{i, 0, Room, MemoryType::HostUncached}, down{i, 0, Room, MemoryType::HostCached} {}
    static constexpr u64 Room = 40u << 20;
    Vulkan::Scheduler scheduler;
    Vulkan::Runtime runtime;
    StreamBuffer stream;
    Views views;
    TileManager tiles;
    Buffer up, down;
};
Instance *instance;
World *world;
std::string said, shown;
u32 refuse;
struct { PFN_vkCreateSampler sampler; PFN_vkCreateImageView view; PFN_vkSetDebugUtilsObjectNameEXT name; PFN_vkGetPhysicalDeviceImageFormatProperties2 format; } real;

template <typename... T> void Say(fmt::format_string<T...> f, T &&...v) { said += fmt::format(f, std::forward<T>(v)...) + "\n"; }

// What the device is asked for goes into the log, and on to the driver.
VkResult VKAPI_CALL OnSampler(VkDevice d, const VkSamplerCreateInfo *c, const VkAllocationCallbacks *a, VkSampler *out) {
    Say("sampler {} filters {} {} {} modes {} {} {} bias {} anisotropy {} {} compare {} {} lod {} {} border {} {}", c->flags, u32(c->magFilter),
        u32(c->minFilter), u32(c->mipmapMode), u32(c->addressModeU), u32(c->addressModeV), u32(c->addressModeW), c->mipLodBias, c->anisotropyEnable,
        c->maxAnisotropy, c->compareEnable, u32(c->compareOp), c->minLod, c->maxLod, u32(c->borderColor), c->unnormalizedCoordinates);
    if (auto *b = static_cast<const VkSamplerCustomBorderColorCreateInfoEXT *>(c->pNext))
        Say("  border {} {} {:x} {:x} {:x} {:x} {}", u32(b->sType), b->pNext != nullptr, b->customBorderColor.uint32[0], b->customBorderColor.uint32[1],
            b->customBorderColor.uint32[2], b->customBorderColor.uint32[3], u32(b->format));
    return real.sampler(d, c, a, out);
}
VkResult VKAPI_CALL OnView(VkDevice d, const VkImageViewCreateInfo *c, const VkAllocationCallbacks *a, VkImageView *out) {
    const auto &r = c->subresourceRange;
    Say("view {} type {} format {} map {} {} {} {} aspect {} mips {} {} layers {} {}", c->flags, u32(c->viewType), u32(c->format), u32(c->components.r),
        u32(c->components.g), u32(c->components.b), u32(c->components.a), r.aspectMask, r.baseMipLevel, r.levelCount, r.baseArrayLayer, r.layerCount);
    for (auto *n = static_cast<const VkBaseInStructure *>(c->pNext); n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO) Say("  usage {:#x}", reinterpret_cast<const VkImageViewUsageCreateInfo *>(n)->usage);
        else Say("  {} min lod {}", u32(n->sType), reinterpret_cast<const VkImageViewMinLodCreateInfoEXT *>(n)->minLod);
    }
    return real.view(d, c, a, out);
}
VkResult VKAPI_CALL OnName(VkDevice d, const VkDebugUtilsObjectNameInfoEXT *n) {
    Say("name {} {}: {}", u32(n->objectType), n->objectHandle != 0, n->pObjectName);
    return real.name(d, n);
}
VkResult VKAPI_CALL OnFormat(VkPhysicalDevice d, const VkPhysicalDeviceImageFormatInfo2 *i, VkImageFormatProperties2 *p) {
    Say("format {} type {} tiling {} usage {:#x} flags {:#x} {}", u32(i->format), u32(i->type), u32(i->tiling), i->usage, i->flags, p->pNext != nullptr);
    if (refuse == 2 || refuse == 1 && i->usage & VK_IMAGE_USAGE_STORAGE_BIT) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    return real.format(d, i, p);
}

void Wait(vk::PipelineStageFlags2 to) {
    world->scheduler.Record([to](vk::CommandBuffer c) {
        const vk::MemoryBarrier2 all{.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands, .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
                                     .dstStageMask = to, .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite};
        c.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &all});
    });
}
void Finish(void *to, u64 offset, u64 bytes) {
    Wait(vk::PipelineStageFlagBits2::eAllCommands | vk::PipelineStageFlagBits2::eHost);
    world->scheduler.Finish();
    world->down.Invalidate(0, World::Room);
    std::memcpy(to, world->down.mapped_data.data() + offset, bytes);
}
// Zeroes in the pool's video memory: rows have padding that no image fills, and the tiler takes it along.
void ClearStaging() {
    for (int i = 0; i < 2; ++i) {
        const auto all = world->runtime.GetStagingPool().Request(16u << 20, MemoryType::DeviceLocal);
        world->scheduler.Record([buffer = all.buffer->Handle(), offset = all.offset](vk::CommandBuffer c) { c.fillBuffer(buffer, offset, 16u << 20, 0); });
    }
    Wait(vk::PipelineStageFlagBits2::eAllCommands);
    world->scheduler.Finish();
}
// As TextureCache::RefreshImage makes them.
auto Copies(const Image &image) {
    std::vector<vk::BufferImageCopy> copies;
    const auto &i = image.info;
    for (u32 m = 0; m < i.resources.levels; m++) {
        const auto &l = i.mips_layout[m];
        copies.push_back({.bufferOffset = l.offset, .bufferRowLength = l.pitch, .bufferImageHeight = l.height,
                          .imageSubresource{.aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil, .mipLevel = m, .layerCount = i.resources.layers},
                          .imageExtent = {std::min(l.pitch, std::max(i.size.width >> m, 1u)), std::min(l.height, std::max(i.size.height >> m, 1u)),
                                          i.props.is_volume ? std::max(i.size.depth >> m, 1u) : 1u}});
    }
    return copies;
}
Shader::ImageResource Use(u64 bits) {
    Shader::ImageResource d{};
    d.is_depth = bits & 1, d.is_array = bits & 2, d.is_written = bits & 4;
    return d;
}
} // namespace

/// The device; its handles for Blood, then the recorders above.
TEST const void *image_t_open(u64 validation) {
    static void *all[9];
    _putenv_s("BB_STAGING_KEEP_VRAM_MB", "16");
    instance = new Instance(0, validation);
    auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
    real = {d.vkCreateSampler, d.vkCreateImageView, d.vkSetDebugUtilsObjectNameEXT, d.vkGetPhysicalDeviceImageFormatProperties2};
    d.vkCreateSampler = OnSampler, d.vkCreateImageView = OnView, d.vkSetDebugUtilsObjectNameEXT = OnName, d.vkGetPhysicalDeviceImageFormatProperties2 = OnFormat;
    all[0] = (void *)d.vkGetInstanceProcAddr, all[1] = VkInstance(instance->GetInstance()), all[2] = VkPhysicalDevice(instance->GetPhysicalDevice());
    all[3] = VkDevice(instance->GetDevice()), all[4] = instance->GetAllocator();
    all[5] = (void *)OnSampler, all[6] = (void *)OnView, all[7] = (void *)OnName, all[8] = (void *)OnFormat;
    return all;
}
TEST void image_t_ready() { world = new World(*instance); }
/// Everything goes, in the order the game's end has it.
TEST void image_t_close() { world->scheduler.Finish(); delete world; delete instance; }
/// The log since the last call.
TEST const char *image_t_said() { shown = std::move(said); said.clear(); return shown.c_str(); }
TEST void image_t_refuse(u64 how) { refuse = u32(how); }

TEST void image_t_info(u64 kind, void *to, const void *from, u64 a, u64 b) {
    if (kind == 0) new (to) ImageInfo(*static_cast<const Libraries::VideoOut::BufferAttributeGroup *>(from), a);
    if (kind == 1) new (to) ImageInfo(*static_cast<const AmdGpu::ColorBuffer *>(from), AmdGpu::CbDbExtent{.raw = u32(a)});
    if (kind == 2) new (to) ImageInfo(*static_cast<const AmdGpu::DepthBuffer *>(from), b & 0xffff, a, AmdGpu::CbDbExtent{.raw = u32(b >> 32)}, b >> 16 & 1);
    if (kind == 3) new (to) ImageInfo(*static_cast<const AmdGpu::Image *>(from), Use(a));
}
TEST void image_t_view(u64 kind, void *to, const void *from, u64 a, u64 b) {
    if (kind == 1) new (to) ImageViewInfo(*static_cast<const AmdGpu::ColorBuffer *>(from));
    if (kind == 2) new (to) ImageViewInfo(*static_cast<const AmdGpu::DepthBuffer *>(from), std::bit_cast<AmdGpu::DepthView>(u32(a)), AmdGpu::DepthControl{.depth_write_enable = u32(b)});
    if (kind == 3) new (to) ImageViewInfo(*static_cast<const AmdGpu::Image *>(from), Use(a));
}
TEST void image_t_update(ImageInfo *info) { info->UpdateSize(); }
TEST u64 image_t_compare(u64 what, const ImageInfo *a, const ImageInfo *b, u64 mip) {
    if (what == 0) return a->IsCompatible(*b);
    if (what == 1) return u32(a->MipOf(*b));
    if (what == 2) return u32(a->SliceOf(*b, s32(mip)));
    return IsVulkanFormatCompatible(vk::Format(u64(a)), vk::Format(u64(b)));
}
TEST void image_t_sampler(const AmdGpu::Sampler *s, u64 borders, u64 depth, u64 bias) {
    const Sampler made{*instance, *s, std::bit_cast<AmdGpu::BorderColorBuffer>(borders >> 8), depth != 0, std::bit_cast<float>(u32(bias))};
    Say("{}", bool(made.Handle()));
}

TEST Image *image_t_make(const ImageInfo *info) {
    auto *image = new (std::calloc(1, sizeof(Image))) Image(*instance, world->runtime, world->views, *info);
    if (image->backing) image->backing->num_samples = 1; // no blits for the views here
    return image;
}
TEST u64 image_t_retry(Image *i) { return i->RetryAllocation(); }
TEST void image_t_free(Image *i) {
    world->scheduler.Finish();
    if (i->backing) for (const auto id : i->backing->image_view_ids) world->views.erase(id);
    i->~Image();
    std::free(i);
}
TEST void image_t_state(const Image *i) {
    Say("image flags {:#x} failed {} from {:#x} to {:#x} aspect {} samples {} usage {:#x} features {:#x} uid {} hashes {}", u32(i->flags), i->allocation_failed,
        i->guest_begin, i->guest_end, u32(i->aspect_mask), u32(i->supported_samples), u32(i->usage_flags), VkFormatFeatureFlags2(i->format_features), i->image_uid,
        i->mip_hashes.size());
    if (!i->backing) return;
    const auto &b = *i->backing;
    const auto &c = b.image.image_ci;
    Say("  backing {} there {} bytes {} last view {} views {} {}", b.num_samples, bool(b.image.image), b.image.size_bytes, b.last_view, b.image_view_infos.size(), b.image_view_ids.size());
    Say("  ci {} {} {:#x} {} {} {}x{}x{} {} {} {} {} {:#x} {} {} {} {}", u32(c.sType), c.pNext != nullptr, u32(c.flags), u32(c.imageType), u32(c.format), c.extent.width,
        c.extent.height, c.extent.depth, c.mipLevels, c.arrayLayers, u32(c.samples), u32(c.tiling), u32(c.usage), u32(c.sharingMode), c.queueFamilyIndexCount,
        c.pQueueFamilyIndices != nullptr, u32(c.initialLayout));
    const auto state = [](const Image::State &s) { return fmt::format("{}/{:#x}/{:#x}", u32(s.layout), VkAccessFlags2(s.access_mask), VkPipelineStageFlags2(s.pl_stage)); };
    std::string all;
    for (const auto &s : b.subresource_states) all += " " + state(s);
    Say("  state {}, {} apart:{}", state(b.state), b.subresource_states.size(), all);
}
TEST void image_t_find(Image *i, const ImageViewInfo *view) {
    const auto &found = i->FindView(*view, false);
    const auto &b = *i->backing;
    size_t at = 0;
    while (at < b.image_view_ids.size() && &world->views[b.image_view_ids[at]] != &found) ++at;
    Say("found {} of {}, last {}, equal {} {}, handle {}", at, b.image_view_ids.size(), b.last_view, found.info == *view, b.image_view_infos[at] == *view, bool(*found.image_view));
}
TEST void image_t_barriers(Image *i, u64 layout, u64 access, u64 stage, const u32 *range) {
    Image::Barriers barriers;
    std::optional<SubresourceRange> some;
    if (range) some = SubresourceRange{{range[0], range[1]}, {range[2], range[3]}};
    i->GetBarriers(barriers, vk::ImageLayout(layout), vk::AccessFlags2(access), vk::PipelineStageFlags2(stage), some);
    for (const auto &b : barriers) {
        const auto &r = b.subresourceRange;
        Say("barrier {} {} {:#x} {:#x} to {:#x} {:#x} layout {} to {} queues {} {} own {} aspect {} mips {} {} layers {} {}", u32(b.sType), b.pNext != nullptr,
            VkPipelineStageFlags2(b.srcStageMask), VkAccessFlags2(b.srcAccessMask), VkPipelineStageFlags2(b.dstStageMask), VkAccessFlags2(b.dstAccessMask),
            u32(b.oldLayout), u32(b.newLayout), b.srcQueueFamilyIndex, b.dstQueueFamilyIndex, b.image == i->GetImage(), u32(r.aspectMask), r.baseMipLevel,
            r.levelCount, r.baseArrayLayer, r.layerCount);
    }
}

/// `from`, an image as the game has it, to rows at `to`. `how`: 1 = ahead of the command buffer.
TEST void image_t_detile(const ImageInfo *info, const void *from, void *to, u64 how) {
    std::memcpy(world->up.mapped_data.data(), from, info->guest_size);
    world->up.Flush(0, info->guest_size);
    const auto [buffer, offset] = world->tiles.DetileImage(&world->up, 0, *info, how & 1);
    Wait(vk::PipelineStageFlagBits2::eAllCommands);
    world->scheduler.Record([from = buffer->Handle(), to = world->down.Handle(), copy = vk::BufferCopy{offset, 0, info->guest_size}](vk::CommandBuffer c) {
        c.copyBuffer(from, to, 1, &copy);
    });
    Finish(to, 0, info->guest_size);
}
/// Rows at `from` into the image, and the image to `to` as the game has it.
TEST void image_t_tile(Image *image, const void *from, void *to, u64 offset) {
    const u64 bytes = image->info.guest_size;
    std::memcpy(world->up.mapped_data.data(), from, bytes);
    world->up.Flush(0, bytes);
    std::memset(world->down.mapped_data.data(), 0, bytes + offset);
    world->down.Flush(0, bytes + offset);
    auto copies = Copies(*image);
    ClearStaging();
    world->runtime.UploadImage(image, &world->up, copies);
    world->tiles.TileImage(*image, copies, &world->down, offset);
    for (const auto &c : copies) Say("copy {}", c.bufferOffset - copies[0].bufferOffset);
    world->runtime.FlushBarriers();
    Finish(to, offset, bytes);
}

/// Nanoseconds for `n` calls.
TEST u64 image_t_time(u64 what, void *a, const void *b, const void *c, u64 n) {
    const auto start = std::chrono::steady_clock::now();
    auto *image = static_cast<Image *>(a);
    Image::Barriers barriers;
    u64 sum = 0;
    const auto use = Use(0);
    for (u64 i = 0; i < n; ++i) {
        switch (what) {
        case 0: new (a) ImageInfo(*static_cast<const AmdGpu::Image *>(b), use); break;
        case 1: new (a) ImageViewInfo(*static_cast<const AmdGpu::Image *>(b), use); break;
        case 2: new (a) ImageInfo(*static_cast<const AmdGpu::ColorBuffer *>(b), AmdGpu::CbDbExtent{}); break;
        case 3: new (a) ImageViewInfo(*static_cast<const AmdGpu::ColorBuffer *>(b)); break;
        case 4: static_cast<ImageInfo *>(a)->UpdateSize(); break;
        case 5: sum += u64(&image->FindView(*static_cast<const ImageViewInfo *>(b), false)); break;
        case 6: image->GetBarriers(barriers, vk::ImageLayout::eGeneral, vk::AccessFlagBits2::eShaderRead, vk::PipelineStageFlagBits2::eAllCommands); break;
        case 7:
            image->GetBarriers(barriers, vk::ImageLayout::eGeneral, i & 1 ? vk::AccessFlagBits2::eShaderRead : vk::AccessFlagBits2::eColorAttachmentRead, vk::PipelineStageFlagBits2::eAllCommands);
            barriers.clear();
            break;
        case 8: sum += static_cast<const ImageInfo *>(b)->IsCompatible(*static_cast<const ImageInfo *>(c)); break;
        case 9: sum += u64(static_cast<const ImageInfo *>(b)->MipOf(*static_cast<const ImageInfo *>(c))); break;
        case 10: new (a) ImageInfo(*static_cast<const AmdGpu::DepthBuffer *>(b), 1, 0, AmdGpu::CbDbExtent{}); break;
        }
        asm volatile("" : : "r"(sum) : "memory");
    }
    return u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
}
