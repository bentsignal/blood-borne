// Copies, clears, blits, resolves and barriers of the runtime with a Vulkan device of their own, for
// gpu_tests/vk_runtime.blood. The same file goes into out/ref/bbgpuref.dll with the original, and into a bbhost.dll for
// the tests, where the same calls reach Blood through its glue.
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <shared_mutex>
#include <span>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>
#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>
#include <fmt/format.h>
#include "bbport_toggles.h"
#include "video_core/renderer_vulkan/vk_common.h"
#define private public // to take VK_KHR_maintenance8 away
#include "video_core/renderer_vulkan/vk_instance.h"
#undef private
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/blit_helper.h"
#include "video_core/texture_cache/image.h"
#include <vulkan/vulkan_format_traits.hpp>
#define TEST extern "C" __declspec(dllexport)
extern "C" u64 *runtime_toggles();
using namespace VideoCore;
using Vulkan::Instance;
using Views = Common::SlotVector<ImageView>;
using F = vk::Format;
using T = AmdGpu::ImageType;
using Layout = vk::ImageLayout;
using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

namespace {
constexpr u64 Room = 8u << 20;
struct World {
    explicit World(const Instance &i)
        : scheduler{i, true}, runtime{i, scheduler}, up{i, 0, Room, MemoryType::HostUncached}, down{i, 0, 4 * Room, MemoryType::HostCached},
          one{i, 0, Room, MemoryType::DeviceLocal}, two{i, 0, Room, MemoryType::DeviceLocal} {}
    Vulkan::Scheduler scheduler;
    Vulkan::Runtime runtime;
    Views views;
    Buffer up, down, one, two;
};
Instance *instance;
World *world;
u64 hooks, complaints, gone, views_made;

// What the device is asked for goes into two logs, for the commands come from the recording thread; and on to the driver.
// Handles are numbers there, in the order they are first seen.
struct Log {
    std::string text;
    std::map<std::pair<char, u64>, size_t> seen;
    u64 named = 0;
    std::string Name(char kind, u64 handle) {
        if (!handle) return "none";
        const auto [it, first] = seen.try_emplace({kind, handle}, named);
        named += first;
        return fmt::format("{}{}", kind, it->second);
    }
    template <typename... A> void Say(fmt::format_string<A...> f, A &&...v) { text += fmt::format(f, std::forward<A>(v)...) + "\n"; }
};
Log commands, calls;
std::mutex lock; // of `commands`
std::atomic<bool> quiet;
std::string shown;
VkDebugUtilsMessengerEXT messenger;
#define COMMAND(...) if (!quiet) { std::scoped_lock lk{lock}; commands.Say(__VA_ARGS__); }

VKAPI_ATTR VkBool32 VKAPI_CALL Complain(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT *data, void *) {
    if (++complaints <= 5) std::printf("  validation: %s\n", data->pMessage);
    return VK_FALSE;
}

std::string Part(const VkImageSubresourceLayers &s) { return fmt::format("[{} {} {} {}]", s.aspectMask, s.mipLevel, s.baseArrayLayer, s.layerCount); }
std::string Part(const VkImageSubresourceRange &s) { return fmt::format("[{} {} {} {} {}]", s.aspectMask, s.baseMipLevel, s32(s.levelCount), s.baseArrayLayer, s32(s.layerCount)); }
std::string At(const VkOffset3D &o, const VkExtent3D &e) { return fmt::format("{},{},{} {}x{}x{}", o.x, o.y, o.z, e.width, e.height, e.depth); }

PFN_vkCmdPipelineBarrier2 real_barrier;
void VKAPI_CALL OnBarrier(VkCommandBuffer c, const VkDependencyInfo *d) {
    if (!quiet) {
        std::scoped_lock lk{lock};
        commands.Say("barrier {} {} {} {}", d->dependencyFlags, d->memoryBarrierCount, d->bufferMemoryBarrierCount, d->imageMemoryBarrierCount);
        for (u32 i = 0; i < d->memoryBarrierCount; ++i) {
            const auto &m = d->pMemoryBarriers[i];
            commands.Say("  memory {} {} {:#x} {:#x} to {:#x} {:#x}", u32(m.sType), m.pNext != nullptr, m.srcStageMask, m.srcAccessMask, m.dstStageMask, m.dstAccessMask);
        }
        for (u32 i = 0; i < d->imageMemoryBarrierCount; ++i) {
            const auto &m = d->pImageMemoryBarriers[i];
            commands.Say("  image {} {} {} {:#x} {:#x} to {:#x} {:#x} layout {} to {} queues {} {} {}", commands.Name('I', u64(m.image)), u32(m.sType), m.pNext != nullptr,
                         m.srcStageMask, m.srcAccessMask, m.dstStageMask, m.dstAccessMask, u32(m.oldLayout), u32(m.newLayout), m.srcQueueFamilyIndex, m.dstQueueFamilyIndex,
                         Part(m.subresourceRange));
        }
    }
    real_barrier(c, d);
}
PFN_vkCmdCopyBuffer real_copy_buffer;
void VKAPI_CALL OnCopyBuffer(VkCommandBuffer c, VkBuffer a, VkBuffer b, u32 n, const VkBufferCopy *r) {
    COMMAND("copy buffer {} {} {}", commands.Name('B', u64(a)), commands.Name('B', u64(b)), n)
    for (u32 i = 0; i < n; ++i) COMMAND("  {} {} {}", r[i].srcOffset, r[i].dstOffset, r[i].size)
    real_copy_buffer(c, a, b, n, r);
}
PFN_vkCmdFillBuffer real_fill;
void VKAPI_CALL OnFill(VkCommandBuffer c, VkBuffer b, VkDeviceSize at, VkDeviceSize n, u32 v) {
    COMMAND("fill {} {} {} {:#x}", commands.Name('B', u64(b)), at, n, v)
    real_fill(c, b, at, n, v);
}
void SayRegions(u32 n, const VkBufferImageCopy *r) {
    for (u32 i = 0; i < n; ++i)
        COMMAND("  {} {} {} {} {}", r[i].bufferOffset, r[i].bufferRowLength, r[i].bufferImageHeight, Part(r[i].imageSubresource), At(r[i].imageOffset, r[i].imageExtent))
}
PFN_vkCmdCopyBufferToImage real_up;
void VKAPI_CALL OnUp(VkCommandBuffer c, VkBuffer b, VkImage i, VkImageLayout l, u32 n, const VkBufferImageCopy *r) {
    COMMAND("up {} {} {}", commands.Name('B', u64(b)), commands.Name('I', u64(i)), u32(l))
    SayRegions(n, r);
    real_up(c, b, i, l, n, r);
}
PFN_vkCmdCopyImageToBuffer real_down;
void VKAPI_CALL OnDown(VkCommandBuffer c, VkImage i, VkImageLayout l, VkBuffer b, u32 n, const VkBufferImageCopy *r) {
    COMMAND("down {} {} {}", commands.Name('I', u64(i)), u32(l), commands.Name('B', u64(b)))
    SayRegions(n, r);
    real_down(c, i, l, b, n, r);
}
template <typename Region> void SayCopy(const char *what, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, u32 n, const Region *r) {
    COMMAND("{} {} {} {} {}", what, commands.Name('I', u64(a)), u32(la), commands.Name('I', u64(b)), u32(lb))
    for (u32 i = 0; i < n; ++i) COMMAND("  {} {} {} {}", Part(r[i].srcSubresource), Part(r[i].dstSubresource), At(r[i].srcOffset, r[i].extent), At(r[i].dstOffset, r[i].extent))
}
PFN_vkCmdCopyImage real_copy_image;
void VKAPI_CALL OnCopyImage(VkCommandBuffer c, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, u32 n, const VkImageCopy *r) {
    SayCopy("copy image", a, la, b, lb, n, r);
    real_copy_image(c, a, la, b, lb, n, r);
}
PFN_vkCmdResolveImage real_resolve;
void VKAPI_CALL OnResolve(VkCommandBuffer c, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, u32 n, const VkImageResolve *r) {
    SayCopy("resolve", a, la, b, lb, n, r);
    real_resolve(c, a, la, b, lb, n, r);
}
PFN_vkCmdClearColorImage real_clear;
void VKAPI_CALL OnClear(VkCommandBuffer c, VkImage i, VkImageLayout l, const VkClearColorValue *v, u32 n, const VkImageSubresourceRange *r) {
    COMMAND("clear {} {} {:x} {:x} {:x} {:x} {} {}", commands.Name('I', u64(i)), u32(l), v->uint32[0], v->uint32[1], v->uint32[2], v->uint32[3], n, Part(*r))
    real_clear(c, i, l, v, n, r);
}
PFN_vkCmdDraw real_draw;
void VKAPI_CALL OnDraw(VkCommandBuffer c, u32 a, u32 b, u32 d, u32 e) {
    COMMAND("draw {} {} {} {}", a, b, d, e)
    real_draw(c, a, b, d, e);
}
PFN_vkCmdPushDescriptorSet real_push;
void VKAPI_CALL OnPush(VkCommandBuffer c, VkPipelineBindPoint p, VkPipelineLayout l, u32 set, u32 n, const VkWriteDescriptorSet *w) {
    COMMAND("push {} {} {} {}: {} {} {} {} {} {} {} {}", u32(p), commands.Name('L', u64(l)), set, n, u64(w->dstSet), w->dstBinding, w->dstArrayElement, w->descriptorCount,
            u32(w->descriptorType), u64(w->pImageInfo->sampler), commands.Name('V', u64(w->pImageInfo->imageView)), u32(w->pImageInfo->imageLayout))
    real_push(c, p, l, set, n, w);
}
PFN_vkCmdBindPipeline real_bind;
void VKAPI_CALL OnBind(VkCommandBuffer c, VkPipelineBindPoint p, VkPipeline l) {
    COMMAND("bind {} {}", u32(p), commands.Name('P', u64(l)))
    real_bind(c, p, l);
}
PFN_vkCmdSetViewportWithCount real_viewport;
void VKAPI_CALL OnViewport(VkCommandBuffer c, u32 n, const VkViewport *v) {
    COMMAND("viewport {} {} {} {} {} {} {}", n, v->x, v->y, v->width, v->height, v->minDepth, v->maxDepth)
    real_viewport(c, n, v);
}
PFN_vkCmdSetScissorWithCount real_scissor;
void VKAPI_CALL OnScissor(VkCommandBuffer c, u32 n, const VkRect2D *v) {
    COMMAND("scissor {} {} {} {} {}", n, v->offset.x, v->offset.y, v->extent.width, v->extent.height)
    real_scissor(c, n, v);
}
PFN_vkCmdBeginRendering real_begin;
void VKAPI_CALL OnBegin(VkCommandBuffer c, const VkRenderingInfo *i) {
    const auto say = [](const char *what, const VkRenderingAttachmentInfo *a) {
        if (a) COMMAND("  {} {} {} load {} store {} clear {:x}", what, commands.Name('V', u64(a->imageView)), u32(a->imageLayout), u32(a->loadOp), u32(a->storeOp), a->clearValue.color.uint32[0])
    };
    COMMAND("begin {}x{} layers {}", i->renderArea.extent.width, i->renderArea.extent.height, i->layerCount)
    for (u32 k = 0; k < i->colorAttachmentCount; ++k) say("colour", &i->pColorAttachments[k]);
    say("depth", i->pDepthAttachment);
    say("stencil", i->pStencilAttachment);
    real_begin(c, i);
}
PFN_vkCmdWriteTimestamp2 real_stamp;
void VKAPI_CALL OnStamp(VkCommandBuffer c, VkPipelineStageFlags2 s, VkQueryPool p, u32 q) {
    COMMAND("timestamp {}", q)
    real_stamp(c, s, p, q);
}

PFN_vkCreateImageView real_view;
VkResult VKAPI_CALL OnView(VkDevice d, const VkImageViewCreateInfo *c, const VkAllocationCallbacks *a, VkImageView *out) {
    calls.Say("view {} of {} type {} format {} map {} {} {} {} {}", c->flags, calls.Name('I', u64(c->image)), u32(c->viewType), u32(c->format), u32(c->components.r), u32(c->components.g),
              u32(c->components.b), u32(c->components.a), Part(c->subresourceRange));
    for (auto *n = static_cast<const VkBaseInStructure *>(c->pNext); n; n = n->pNext)
        calls.Say("  {} usage {:#x}", u32(n->sType), n->sType == VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO ? reinterpret_cast<const VkImageViewUsageCreateInfo *>(n)->usage : 0);
    const auto result = real_view(d, c, a, out);
    // Views are numbered as they are made, for the driver may give a handle again that one before had.
    std::scoped_lock lk{lock};
    commands.seen[{'V', u64(*out)}] = 1000 + views_made++;
    return result;
}
PFN_vkDestroyImageView real_no_view;
void VKAPI_CALL OnNoView(VkDevice d, VkImageView v, const VkAllocationCallbacks *a) {
    ++gone;
    real_no_view(d, v, a);
}
PFN_vkCreateGraphicsPipelines real_pipelines;
VkResult VKAPI_CALL OnPipelines(VkDevice d, VkPipelineCache k, u32 n, const VkGraphicsPipelineCreateInfo *c, const VkAllocationCallbacks *a, VkPipeline *out) {
    calls.Say("pipeline {} cache {} flags {} pass {} {} base {} {}", n, k != nullptr, c->flags, c->renderPass != nullptr, c->subpass, c->basePipelineHandle != nullptr, c->basePipelineIndex);
    for (u32 i = 0; i < c->stageCount; ++i) {
        const auto &s = c->pStages[i];
        calls.Say("  stage {} {} {} {} {}", u32(s.stage), s.flags, calls.Name('S', u64(s.module)), s.pName, s.pSpecializationInfo != nullptr);
    }
    const auto &v = *c->pVertexInputState;
    const auto &i = *c->pInputAssemblyState;
    const auto &p = *c->pViewportState;
    const auto &r = *c->pRasterizationState;
    const auto &m = *c->pMultisampleState;
    const auto &z = *c->pDepthStencilState;
    const auto &b = *c->pColorBlendState;
    calls.Say("  vertices {} {} {} assembly {} {} {} viewport {} {} {} tessellation {}", u32(v.sType), v.vertexBindingDescriptionCount, v.vertexAttributeDescriptionCount, u32(i.sType),
              u32(i.topology), i.primitiveRestartEnable, u32(p.sType), p.viewportCount, p.scissorCount, c->pTessellationState != nullptr);
    calls.Say("  raster {} {} {} {} {} {} {} {} samples {} {} {} {} {}", u32(r.sType), r.depthClampEnable, r.rasterizerDiscardEnable, u32(r.polygonMode), r.cullMode, u32(r.frontFace),
              r.depthBiasEnable, r.lineWidth, u32(m.sType), u32(m.rasterizationSamples), m.sampleShadingEnable, m.pSampleMask != nullptr, m.alphaToCoverageEnable);
    calls.Say("  depth {} {} {} {} {} {} {} {}", u32(z.sType), z.depthTestEnable, z.depthWriteEnable, u32(z.depthCompareOp), z.depthBoundsTestEnable, z.stencilTestEnable, z.minDepthBounds,
              z.maxDepthBounds);
    calls.Say("  blend {} {} {} {}", u32(b.sType), b.logicOpEnable, u32(b.logicOp), b.attachmentCount);
    for (u32 q = 0; q < b.attachmentCount; ++q) calls.Say("    {} {:#x}", b.pAttachments[q].blendEnable, b.pAttachments[q].colorWriteMask);
    for (u32 q = 0; q < c->pDynamicState->dynamicStateCount; ++q) calls.Say("  dynamic {}", u32(c->pDynamicState->pDynamicStates[q]));
    for (auto *x = static_cast<const VkPipelineRenderingCreateInfo *>(c->pNext); x; x = static_cast<const VkPipelineRenderingCreateInfo *>(x->pNext))
        calls.Say("  rendering {} {} {} {} {} {}", u32(x->sType), x->viewMask, x->colorAttachmentCount, x->colorAttachmentCount ? u32(*x->pColorAttachmentFormats) : 0,
                  u32(x->depthAttachmentFormat), u32(x->stencilAttachmentFormat));
    return real_pipelines(d, k, n, c, a, out);
}
PFN_vkCreateDescriptorSetLayout real_sets;
VkResult VKAPI_CALL OnSets(VkDevice d, const VkDescriptorSetLayoutCreateInfo *c, const VkAllocationCallbacks *a, VkDescriptorSetLayout *out) {
    calls.Say("sets {} {}", c->flags, c->bindingCount);
    for (u32 i = 0; i < c->bindingCount; ++i) {
        const auto &b = c->pBindings[i];
        calls.Say("  {} {} {} {} {}", b.binding, u32(b.descriptorType), b.descriptorCount, b.stageFlags, b.pImmutableSamplers != nullptr);
    }
    return real_sets(d, c, a, out);
}
PFN_vkCreatePipelineLayout real_layout;
VkResult VKAPI_CALL OnLayout(VkDevice d, const VkPipelineLayoutCreateInfo *c, const VkAllocationCallbacks *a, VkPipelineLayout *out) {
    calls.Say("layout {} {} {}", c->flags, c->setLayoutCount, c->pushConstantRangeCount);
    return real_layout(d, c, a, out);
}
PFN_vkCreateShaderModule real_shader;
VkResult VKAPI_CALL OnShader(VkDevice d, const VkShaderModuleCreateInfo *c, const VkAllocationCallbacks *a, VkShaderModule *out) {
    u64 sum = 0;
    for (size_t i = 0; i < c->codeSize / 4; ++i) sum = sum * 31 + c->pCode[i];
    calls.Say("shader {} {:x}", c->codeSize, sum);
    return real_shader(d, c, a, out);
}
PFN_vkSetDebugUtilsObjectNameEXT real_name;
VkResult VKAPI_CALL OnName(VkDevice d, const VkDebugUtilsObjectNameInfoEXT *n) {
    calls.Say("name {} {}: {}", u32(n->objectType), n->objectHandle != 0, n->pObjectName);
    return real_name(d, n);
}

u32 rng;
u32 Next() { return rng = rng * 1664525u + 1013904223u, rng >> 8; }
u32 Below(u32 n) { return Next() % n; }
template <typename C> auto &Any(C &all) { return all[Below(u32(std::size(all)))]; }

struct Spec { F format; T type; u32 width, height, depth = 1, layers = 1, levels = 1, samples = 1; };
std::vector<Image *> images;
Image *Make(const Spec &s) {
    ImageInfo info;
    const bool block = s.format == F::eBc1RgbaUnormBlock || s.format == F::eBc3UnormBlock;
    info.pixel_format = s.format;
    info.type = s.type;
    info.resources = {s.levels, s.layers};
    info.size = {s.width, s.height, s.depth};
    info.num_bits = block ? vk::blockSize(s.format) / 2 : s.format == F::eD32SfloatS8Uint ? 32 : vk::blockSize(s.format) * 8;
    info.num_samples = s.samples;
    info.pitch = s.width;
    info.props.is_block = block;
    info.props.is_volume = s.type == T::Color3D;
    info.props.is_depth = s.format == F::eD32Sfloat || s.format == F::eD32SfloatS8Uint;
    info.props.has_stencil = s.format == F::eD32SfloatS8Uint;
    info.guest_address = 0x10000 * (images.size() + 1);
    u32 at = 0;
    for (u32 m = 0; m < s.levels; ++m) {
        const u32 w = std::max(s.width >> m, block ? 4u : 1u), h = std::max(s.height >> m, block ? 4u : 1u);
        const u32 bytes = w * h * info.num_bits / 8 * std::max(s.depth >> m, 1u) * s.layers;
        info.mips_layout[m] = {bytes, w, h, at};
        at = Common::AlignUp(at + bytes, 16);
    }
    info.guest_size = at;
    return images.emplace_back(new (std::calloc(1, sizeof(Image))) Image(*instance, world->runtime, world->views, info));
}
void Drop() {
    for (auto *i : images) {
        i->~Image();
        std::free(i);
    }
    images.clear();
}
std::vector<vk::BufferImageCopy> Copies(const Image &image, u64 from) {
    std::vector<vk::BufferImageCopy> copies;
    const auto &i = image.info;
    for (u32 m = 0; m < i.resources.levels; m++) {
        const auto &l = i.mips_layout[m];
        // With a row's length, as the texture cache gives them, or without.
        const bool rows = Below(2);
        copies.push_back({.bufferOffset = from + l.offset, .bufferRowLength = rows ? l.pitch : 0, .bufferImageHeight = rows ? l.height : 0,
                          .imageSubresource{.aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil, .mipLevel = m, .layerCount = i.resources.layers},
                          .imageExtent = {std::max(i.size.width >> m, 1u), std::max(i.size.height >> m, 1u), std::max(i.size.depth >> m, 1u)}});
    }
    return copies;
}
SubresourceRange Whole(const Image &i) { return {{0, 0}, i.info.resources}; }
SubresourceRange Some(const Image &i) {
    const auto &r = i.info.resources;
    const u32 level = Below(r.levels), layer = Below(r.layers);
    const u32 levels = 1 + Below(r.levels - level), layers = 1 + Below(r.layers - layer);
    return {{level, layer}, {levels, layers}};
}
vk::ClearValue Color() {
    vk::ClearValue v{vk::ClearColorValue{}};
    for (auto &f : v.color.float32) f = float(Below(256)) / 255.f;
    return v;
}
u64 Source(const Image &i) { return Below(u32((Room - i.info.guest_size) / 16)) * 16; }
void Load(Image *i) {
    const u64 from = Source(*i);
    world->runtime.UploadImage(i, &world->up, Copies(*i, from));
}

struct Use { Layout layout; Stage stage; vk::AccessFlags2 access; };
const Use uses[] = {
    {Layout::eShaderReadOnlyOptimal, Stage::eFragmentShader, Access::eShaderRead},
    {Layout::eGeneral, Stage::eComputeShader, Access::eShaderRead | Access::eShaderWrite},
    {Layout::eGeneral, Stage::eAllCommands, Access::eShaderRead},
    {Layout::eTransferSrcOptimal, Stage::eCopy, Access::eTransferRead},
};
struct Touch { Stage stage; vk::AccessFlags2 access; };
const Touch touches[] = {
    {Stage::eVertexShader, Access::eUniformRead}, {Stage::eIndexInput, Access::eIndexRead}, {Stage::eComputeShader, Access::eShaderRead}, {Stage::eComputeShader, Access::eShaderWrite},
    {Stage::eAllCommands, Access::eShaderRead | Access::eShaderWrite}, {Stage::eCopy, Access::eTransferWrite}, {Stage::eAllCommands, Access::eMemoryRead},
    {Stage::eVertexAttributeInput, Access::eVertexAttributeRead},
};

// A depth buffer with samples: the first one, the least and the most of each texel.
void DownSamples(Image *image, u64 to) {
    const auto device = instance->GetDevice();
    auto &s = world->scheduler;
    const u32 w = image->info.size.width, h = image->info.size.height;
    static constexpr vk::ResolveModeFlagBits modes[] = {vk::ResolveModeFlagBits::eSampleZero, vk::ResolveModeFlagBits::eMin, vk::ResolveModeFlagBits::eMax};
    const auto ready = [&](Image *i) {
        world->runtime.Transit(i, Layout::eDepthStencilAttachmentOptimal, Stage::eEarlyFragmentTests, Access::eDepthStencilAttachmentWrite);
        world->runtime.FlushBarriers();
        const vk::ImageViewCreateInfo ci{.image = i->GetImage(), .viewType = vk::ImageViewType::e2D, .format = i->info.pixel_format,
                                         .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eDepth, .levelCount = 1, .layerCount = 1}};
        return device.createImageView(ci).value;
    };
    for (u32 m = 0; m < 3; ++m) {
        auto *one = Make({image->info.pixel_format, T::Color2D, w, h});
        const auto many = ready(image), single = ready(one);
        s.EndRendering();
        s.Record([many, single, w, h, mode = modes[m]](vk::CommandBuffer c) {
            const vk::RenderingAttachmentInfo depth{.imageView = many, .imageLayout = Layout::eDepthStencilAttachmentOptimal, .resolveMode = mode, .resolveImageView = single,
                                                    .resolveImageLayout = Layout::eDepthStencilAttachmentOptimal, .loadOp = vk::AttachmentLoadOp::eLoad, .storeOp = vk::AttachmentStoreOp::eStore};
            const vk::RenderingInfo info{.renderArea = {.extent = {w, h}}, .layerCount = 1, .pDepthAttachment = &depth};
            c.beginRendering(info);
            c.endRendering();
            const vk::MemoryBarrier2 all{.srcStageMask = Stage::eAllCommands, .srcAccessMask = Access::eMemoryWrite, .dstStageMask = Stage::eAllCommands,
                                         .dstAccessMask = Access::eMemoryRead | Access::eMemoryWrite};
            c.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &all});
        });
        s.DeferOperation([device, many, single] { device.destroyImageView(many); device.destroyImageView(single); });
        world->runtime.DownloadImage(one, &world->down, Copies(*one, to + m * Common::AlignUp(w * h * 4, 256)));
    }
}
} // namespace

/// The device; its handles for Blood, then the logs above in the order of the test's slots.
TEST const void *runtime_t_open(u64 validation) {
    static std::vector<void *> all;
    instance = new Instance(-1, validation != 0);
    auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
    all = {(void *)d.vkGetInstanceProcAddr, VkInstance(instance->GetInstance()), VkPhysicalDevice(instance->GetPhysicalDevice()), VkDevice(instance->GetDevice()), instance->GetAllocator()};
    const auto log = [](auto &slot, auto &real, auto with) { real = slot, slot = with, all.push_back((void *)with); };
    log(d.vkCmdPipelineBarrier2, real_barrier, OnBarrier);
    log(d.vkCmdCopyBuffer, real_copy_buffer, OnCopyBuffer);
    log(d.vkCmdFillBuffer, real_fill, OnFill);
    log(d.vkCmdCopyBufferToImage, real_up, OnUp);
    log(d.vkCmdCopyImageToBuffer, real_down, OnDown);
    log(d.vkCmdCopyImage, real_copy_image, OnCopyImage);
    log(d.vkCmdResolveImage, real_resolve, OnResolve);
    log(d.vkCmdClearColorImage, real_clear, OnClear);
    log(d.vkCmdDraw, real_draw, OnDraw);
    log(d.vkCmdPushDescriptorSetKHR, real_push, OnPush);
    log(d.vkCmdBindPipeline, real_bind, OnBind);
    log(d.vkCmdSetViewportWithCount, real_viewport, OnViewport);
    log(d.vkCmdSetScissorWithCount, real_scissor, OnScissor);
    log(d.vkCreateImageView, real_view, OnView);
    log(d.vkDestroyImageView, real_no_view, OnNoView);
    log(d.vkCreateGraphicsPipelines, real_pipelines, OnPipelines);
    log(d.vkCreateDescriptorSetLayout, real_sets, OnSets);
    log(d.vkCreatePipelineLayout, real_layout, OnLayout);
    log(d.vkCreateShaderModule, real_shader, OnShader);
    log(d.vkSetDebugUtilsObjectNameEXT, real_name, OnName);
    // Only the scheduler and the profiler use these.
    log(d.vkCmdBeginRendering, real_begin, OnBegin);
    log(d.vkCmdWriteTimestamp2, real_stamp, OnStamp);
    if (validation) {
        const VkDebugUtilsMessengerCreateInfoEXT info{.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
                                                      .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, .pfnUserCallback = Complain};
        const auto make = PFN_vkCreateDebugUtilsMessengerEXT(d.vkGetInstanceProcAddr(instance->GetInstance(), "vkCreateDebugUtilsMessengerEXT"));
        make(instance->GetInstance(), &info, nullptr, &messenger);
    }
    return all.data();
}
TEST void runtime_t_ready() {
    world = new World(*instance);
    Vulkan::GpuProfiler::Init(*instance, world->scheduler);
    world->runtime.SetImageAccessHook([](void *n) { ++*static_cast<u64 *>(n); }, &hooks);
    // Numbers from 0 to 1, which every format here takes.
    std::minstd_rand r{7};
    auto *f = reinterpret_cast<float *>(world->up.mapped_data.data());
    for (u64 i = 0; i < Room / 4; ++i) f[i] = float(r() % 65536) / 65535.f;
    world->up.Flush(0, Room);
}
/// Everything goes, in the order the game's end has it: what the validation layer had to say in all.
TEST u64 runtime_t_close() {
    world->scheduler.Finish();
    delete world;
    if (messenger) {
        const VkInstance handle = instance->GetInstance();
        PFN_vkDestroyDebugUtilsMessengerEXT(VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(handle, "vkDestroyDebugUtilsMessengerEXT"))(handle, messenger, nullptr);
    }
    return complaints;
}
TEST const char *runtime_t_said(u64 which) {
    std::scoped_lock lk{lock};
    auto &log = which ? commands : calls;
    shown = std::move(log.text);
    log = {};
    return shown.c_str();
}

/// The same for both sides: images, then `n` commands on them, then what they are now to `to`; its bytes.
TEST u64 runtime_t_round(u32 seed, u64 n, u8 *to) {
    rng = seed * 7919 + 1;
    auto &r = world->runtime;
    auto &s = world->scheduler;
    *runtime_toggles() = runtime_disabled_optimizations = seed % 4 == 1 ? BbToggle::ThreadedRecording : seed % 8 == 2 ? BbToggle::AccessMemo : seed % 8 == 6 ? BbToggle::CoarseReadTracking : 0;
    static const bool has8 = instance->maintenance_8;
    instance->maintenance_8 = has8 && seed % 3 != 0;
    std::memset(world->down.mapped_data.data(), 0, 4 * Room);
    world->down.Flush(0, 4 * Room);
    r.FillBuffer(&world->one, 0, Room, seed);
    r.FillBuffer(&world->two, 0, Room, ~seed);

    const u32 w = 8 + Below(80), h = 8 + Below(80), d = 1 + Below(8), levels = 1 + Below(4);
    const F colors[] = {F::eR8G8B8A8Unorm, F::eR16G16B16A16Sfloat, F::eR32Sfloat, F::eB8G8R8A8Unorm};
    const F color = Any(colors);
    const F other = color == F::eR16G16B16A16Sfloat ? F::eR32G32Uint : F::eR32Uint;
    Image *a = Make({color, T::Color2D, w, h}), *b = Make({color, T::Color2D, w, h}), *c = Make({other, T::Color2D, w, h});
    Image *arrays[] = {Make({color, T::Color2DArray, w, h, 1, 1 + Below(6), levels}), Make({color, T::Color2DArray, w, h, 1, 1 + Below(6), 1 + Below(4)})};
    Image *volumes[] = {Make({color, T::Color3D, w, h, d, 1, levels}), Make({other, T::Color3D, w, h, d, 1, levels})};
    Image *slices = Make({color, T::Color2DArray, w, h, 1, d, levels});
    Image *lines[] = {Make({color, T::Color1D, w, 1}), Make({color, T::Color1DArray, w, 1, 1, 1 + Below(4)})};
    Image *depth = Make({F::eD32Sfloat, T::Color2D, w, h}), *red = Make({F::eR32Sfloat, T::Color2D, w, h});
    const u32 deep = 1 + Below(3);
    Image *stencils[] = {Make({F::eD32SfloatS8Uint, T::Color2DArray, w, h, 1, deep}), Make({F::eD32SfloatS8Uint, T::Color2DArray, w, h, 1, deep})};
    Image *blocks = Make({Below(2) ? F::eBc1RgbaUnormBlock : F::eBc3UnormBlock, T::Color2DArray, (w + 31) & ~31u, (h + 31) & ~31u, 1, 1 + Below(4), levels});
    const u32 plain = u32(images.size());
    Image *many[] = {Make({color, T::Color2DMsaa, w, h, 1, 1, 1, 4}), Make({color, T::Color2DMsaa, w, h, 1, 1, 1, 4})};
    Image *samples = Make({F::eD32Sfloat, T::Color2DMsaa, w, h, 1, 1, 1, 4});
    for (u32 i = 0; i < plain; ++i) Load(images[i]);
    for (auto *i : many) r.ClearImage(i, Whole(*i), Color());
    r.CopyColorAndDepth(red, samples);

    const auto say = [&](const char *what, const Image *x, const Image *y = nullptr) {
        calls.Say("{} {}", what, hooks != 0);
        hooks = 0;
        for (auto *i : {x, y}) {
            if (!i) continue;
            const auto &back = *i->backing;
            calls.Say("  {}: flags {} samples {} of {} layout {} access {:#x} stage {:#x} apart {}", std::ranges::find(images, i) - images.begin(), u32(i->flags), back.num_samples,
                      i->backing_images.size(), u32(back.state.layout), VkAccessFlags2(back.state.access_mask), VkPipelineStageFlags2(back.state.pl_stage), back.subresource_states.size());
        }
    };
    Buffer *buffers[] = {&world->one, &world->two};
    for (u64 i = 0; i < n; ++i) {
        switch (Below(20)) {
        case 0: case 1: {
            // Regions apart from each other.
            std::vector<vk::BufferCopy> copies(1 + Below(8));
            for (u32 k = 0; k < copies.size(); ++k) {
                const u32 from = Below(0x2000) * 4, into = Below(0x2000) * 4, bytes = (1 + Below(0x1fff)) * 4;
                copies[k] = vk::BufferCopy{(7 - k) * 0x10000 + from, k * 0x20000 + into, bytes};
            }
            const u32 from = Below(3);
            r.CopyBuffer(from == 2 ? &world->up : buffers[from], buffers[from == 0], copies);
            say("copy buffer", nullptr);
            break;
        }
        case 2: {
            const u32 which = Below(2), at = Below(0x40000) * 4, bytes = (1 + Below(0x40000)) * 4;
            r.FillBuffer(buffers[which], at, bytes, Next());
            say("fill", nullptr);
            break;
        }
        case 3: {
            auto *x = images[Below(plain)];
            Load(x);
            say("up", x);
            break;
        }
        case 4: {
            const u32 layers = 1 + Below(3), mips = 1 + Below(4);
            auto *x = Make({color, T::Color2DArray, w, h, 1, layers, mips});
            const u64 from = Source(*x);
            r.UploadImageFront(x, &world->up, Copies(*x, from));
            say("up in front", x);
            auto *y = Any(arrays);
            r.CopyImage(x, y);
            say("copy it", x, y);
            break;
        }
        case 5: {
            auto *x = images[Below(plain)];
            const u64 at = Below(0x1000) * 16;
            r.DownloadImage(x, buffers[0], Copies(*x, at));
            say("down", x);
            break;
        }
        case 6: {
            Image *flat[] = {a, b, c, arrays[0], arrays[1]};
            auto *x = Any(flat);
            auto *y = Any(flat);
            if (x != y) r.CopyImage(x, y);
            say("copy", x, y);
            break;
        }
        case 7: {
            Image *pairs[][2] = {{volumes[0], volumes[1]}, {volumes[1], volumes[0]}, {volumes[0], slices}, {slices, volumes[1]}, {lines[0], lines[1]}, {lines[1], lines[0]}, {many[0], many[1]}};
            auto &p = Any(pairs);
            r.CopyImage(p[0], p[1]);
            say("copy another", p[0], p[1]);
            break;
        }
        case 8: {
            Image *pairs[][2] = {{red, depth}, {depth, red}, {c, a}, {arrays[0], nullptr}, {blocks, nullptr}, {volumes[0], volumes[1]}};
            auto &p = Any(pairs);
            if (!p[1]) {
                const auto &like = p[0]->info;
                p[1] = Make({like.pixel_format, like.type, like.size.width, like.size.height, 1, like.resources.layers, like.resources.levels});
                Load(p[1]);
            }
            const u32 which = Below(2), at = Below(0x1000) * 16;
            r.CopyImageWithBuffer(p[0], p[1], buffers[which], at);
            say("through a buffer", p[0], p[1]);
            break;
        }
        case 9: {
            Image *into[] = {arrays[0], volumes[0], blocks};
            auto *y = Any(into);
            const auto &like = y->info;
            const u32 mip = Below(like.resources.levels), slice = Below(like.resources.layers);
            auto *x = Make({like.pixel_format, like.type, std::max(like.size.width >> mip, 1u), std::max(like.size.height >> mip, 1u), std::max(like.size.depth >> mip, 1u)});
            Load(x);
            r.CopyMip(x, y, mip, slice);
            say("mip", x, y);
            break;
        }
        case 10: {
            Image *pairs[][2] = {{red, depth}, {depth, red}, {a, b}, {red, samples}, {a, samples}, {many[0], many[1]}};
            auto &p = Any(pairs);
            // Its shader takes a colour image with one sample a texel.
            if (p[0] == a && p[1] == samples) r.SetBackingSamples(a, 1);
            r.CopyColorAndDepth(p[0], p[1]);
            say("colour and depth", p[0], p[1]);
            break;
        }
        case 11: {
            const u32 k = Below(2);
            r.CopyDepthStencil(stencils[k], stencils[1 - k], Some(*stencils[0]));
            say("depth and stencil", stencils[k], stencils[1 - k]);
            break;
        }
        case 12: {
            Image *from[] = {many[0], many[1], a}, *into[] = {b, many[0], many[1]};
            auto *x = Any(from);
            auto *y = Any(into);
            if (x != y) r.ResolveImage(x, y, Whole(*x), Whole(*y));
            say("resolve", x, y);
            break;
        }
        case 13: case 14: {
            Image *all[] = {a, b, arrays[0], arrays[1], volumes[0], slices, lines[1], many[0]};
            auto *x = Any(all);
            const auto part = Some(*x);
            r.ClearImage(x, part, Color());
            say("clear", x);
            break;
        }
        case 15: {
            Image *all[] = {a, b, many[0], many[1]};
            auto *x = Any(all);
            r.SetBackingSamples(x, 1u << Below(4));
            say("samples", x);
            break;
        }
        case 16: case 17: {
            auto *x = images[Below(u32(images.size()))];
            const auto &use = Any(uses);
            const auto part = Some(*x);
            const bool some = Below(2);
            const bool needs = r.Transit(x, use.layout, use.stage, use.access, some ? std::optional{part} : std::nullopt);
            const bool again = r.Transit(x, use.layout, use.stage, use.access, some ? std::nullopt : std::optional{Whole(*x)});
            calls.Say("transit {} {}", needs, again);
            r.FlushBarriers();
            say("transit", x);
            break;
        }
        default: {
            for (u32 k = 0; k < 30; ++k) {
                auto *buffer = Any(buffers);
                const u64 at = Below(64) * 0x400, bytes = 1 + Below(0x1800);
                const auto &t = Any(touches);
                const bool one = r.IsBufferAccessed(buffer, at, bytes), two = r.IsBufferAccessed(buffer, at, bytes, true);
                calls.Say("accessed {} {}", one, two);
                if (one && Below(3) == 0) r.FlushBarriers();
                r.AccessBuffer(buffer, at, bytes, t.stage, t.access);
                if (Below(3) == 0) r.AccessBuffer(buffer, at, bytes, t.stage, t.access);
            }
            say("access", nullptr);
        }
        }
        if (Below(24) == 0) {
            s.Finish();
            r.TickFrame();
        }
    }

    u64 at = 0;
    const auto take = [&](Image *x) {
        r.DownloadImage(x, &world->down, Copies(*x, at));
        at = Common::AlignUp<u64>(at + x->info.guest_size, 256);
    };
    for (u32 i = 0; i < plain; ++i) take(images[i]);
    // Those with more samples, as they are and with others, through a new one without.
    for (auto *x : {many[0], many[1], a, b}) {
        for (const u32 k : {0u, 4u, 1u}) {
            if (k) r.SetBackingSamples(x, k);
            auto *y = Make({color, T::Color2D, w, h});
            r.ResolveImage(x, y, Whole(*x), Whole(*y));
            take(y);
        }
    }
    DownSamples(samples, at);
    at += 3 * Common::AlignUp(w * h * 4, 256);
    for (auto *buffer : buffers) {
        const vk::BufferCopy all{0, at, 0x200000};
        r.CopyBuffer(buffer, &world->down, {&all, 1});
        at += all.size;
    }
    r.FlushBarriers();
    s.Record([](vk::CommandBuffer cmd) {
        const vk::MemoryBarrier2 host{.srcStageMask = Stage::eAllCommands, .srcAccessMask = Access::eMemoryWrite, .dstStageMask = Stage::eHost, .dstAccessMask = Access::eHostRead};
        cmd.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &host});
    });
    if (auto *profiler = Vulkan::GpuProfiler::Get()) profiler->BeginFrame();
    s.Finish();
    s.PopPendingOperations();
    r.TickFrame();
    calls.Say("{} images, {} bytes, {} views gone", images.size(), at, gone);
    world->down.Invalidate(0, 4 * Room);
    std::memcpy(to, world->down.mapped_data.data(), at);
    Drop();
    *runtime_toggles() = runtime_disabled_optimizations = 0;
    return at;
}

/// The blocks of a format as Vulkan-Hpp has them, in one word.
TEST u64 runtime_t_block(u32 format) {
    const auto size = vk::blockExtent(F(format));
    return u64(size[0]) | u64(size[1]) << 8 | u64(vk::blockSize(F(format))) << 16;
}

/// Nanoseconds for `n` calls.
TEST u64 runtime_t_time(u64 what, u64 n) {
    quiet = true;
    auto &r = world->runtime;
    auto *image = Make({F::eR8G8B8A8Unorm, T::Color2D, 64, 64});
    auto *second = Make({F::eR8G8B8A8Unorm, T::Color2D, 64, 64});
    const vk::AccessFlags2 read = Access::eShaderRead, write = Access::eShaderWrite;
    for (auto *i : {image, second}) r.Transit(i, Layout::eGeneral, Stage::eAllCommands, read);
    r.FlushBarriers();
    // As in a frame: some ranges are known already.
    for (u64 i = 0; i < 64; ++i) r.AccessBuffer(i & 1 ? &world->one : &world->two, i * 0x3000, 0x800, Stage::eAllCommands, i % 9 == 0 ? write : read);
    u64 sum = 0;
    const vk::BufferCopy copy{0, 0, 64};
    const auto start = std::chrono::steady_clock::now();
    for (u64 i = 0; i < n; ++i) {
        auto *buffer = i & 1 ? &world->one : &world->two;
        const u64 at = (i & 63) * 0x3000;
        switch (what) {
        case 0: sum += r.IsBufferAccessed(buffer, at + 0x1000, 256); break;
        case 1: sum += r.IsBufferAccessed(buffer, at + 0x1000, 256, true); break;
        case 2: r.AccessBuffer(buffer, at + (i & 0x700), 256, Stage::eAllCommands, read); break;
        case 3:
            r.AccessBuffer(buffer, (i & 0xffff) * 64, 64, Stage::eAllCommands, write);
            if ((i & 63) == 63) r.FlushBarriers();
            break;
        case 4: sum += r.Transit(image, Layout::eGeneral, Stage::eAllCommands, read); break;
        case 5: r.SetBackingSamples(image, 1); break;
        case 6:
            for (auto *x : {image, second}) r.Transit(x, Layout::eGeneral, Stage::eAllCommands, i & 1 ? read : write);
            r.FlushBarriers();
            break;
        case 7: r.CopyBuffer(&world->one, &world->two, {&copy, 1}); break;
        case 8: r.FillBuffer(&world->one, 0, 64, 0); break;
        }
        asm volatile("" : : "r"(sum) : "memory");
    }
    const u64 took = u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
    r.FlushBarriers();
    world->scheduler.Finish();
    Drop();
    quiet = false;
    return took;
}
