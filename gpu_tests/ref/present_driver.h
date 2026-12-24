// The made-up driver of ref/present.cpp: every call notes all it was given.
#pragma once
#include <map>
#include <windows.h>

namespace PresentSim {
namespace {
struct World {
    int formats, modes; // how many
    VkSurfaceFormatKHR format[8];
    VkPresentModeKHR mode[4];
    VkSurfaceCapabilitiesKHR can;
    u32 chosen_images, fail_images, trouble; // the last two: in a thousand
    bool own_extent, failed, slow, no_modes;
    std::map<u64, u64> sizes; // of images and buffers
} world;
bool Trouble() { return Below(1000) < world.trouble; }

std::string Range(const VkImageSubresourceRange &r) { return fmt::format("[{} {}+{} {}+{}]", r.aspectMask, r.baseMipLevel, r.levelCount, r.baseArrayLayer, r.layerCount); }
std::string Layers(const VkImageSubresourceLayers &r) { return fmt::format("[{} {} {}+{}]", r.aspectMask, r.mipLevel, r.baseArrayLayer, r.layerCount); }
std::string Chain(const void *p) {
    std::string s;
    for (const auto *i = static_cast<const VkBaseInStructure *>(p); i; i = i->pNext) {
        s += fmt::format(" next {}", int(i->sType));
        if (i->sType == VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO) {
            const auto &r = *reinterpret_cast<const VkPipelineRenderingCreateInfo *>(i);
            s += fmt::format(" ({} {} {} {} {})", r.viewMask, r.colorAttachmentCount, int(r.pColorAttachmentFormats[0]), int(r.depthAttachmentFormat), int(r.stencilAttachmentFormat));
        } else if (i->sType == VK_STRUCTURE_TYPE_PRESENT_ID_KHR) {
            const auto &r = *reinterpret_cast<const VkPresentIdKHR *>(i);
            s += fmt::format(" ({}: {})", r.swapchainCount, r.pPresentIds[0]);
        }
    }
    return s;
}
u64 Hash(const void *p, size_t n) {
    u64 h = 0xcbf29ce484222325;
    for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const u8 *>(p)[i]) * 0x100000001b3;
    return h;
}
#define VK(type) VKAPI_ATTR type VKAPI_CALL
using A = const VkAllocationCallbacks *;

// ---- the window
template <typename T> VkResult List(const char *name, const T *from, u32 n, uint32_t *count, T *out) {
    if (!out) {
        *count = n;
        NOTE("%s: how many", name);
        return Trouble() ? VK_ERROR_SURFACE_LOST_KHR : VK_SUCCESS;
    }
    // By now there is one more.
    if (*count >= 2 && Below(6) == 0) {
        *count -= 1;
        std::copy_n(from, *count, out);
        NOTE("%s: incomplete", name);
        return VK_INCOMPLETE;
    }
    *count = std::min(*count, n);
    std::copy_n(from, *count, out);
    NOTE("%s: %u", name, *count);
    return VK_SUCCESS;
}
/// Where the original ends the game when the driver fails.
template <typename F> VkResult Without(F f) {
    const u32 trouble = std::exchange(world.trouble, 0);
    const VkResult r = f();
    world.trouble = trouble;
    return r;
}
VK(VkResult) SurfaceFormats(VkPhysicalDevice d, VkSurfaceKHR s, uint32_t *n, VkSurfaceFormatKHR *out) {
    NOTE("formats of %llx %llx", u64(d), u64(s));
    return Without([&] { return List("formats", world.format, world.formats, n, out); });
}
VK(VkResult) SurfaceModes(VkPhysicalDevice d, VkSurfaceKHR s, uint32_t *n, VkPresentModeKHR *out) {
    NOTE("modes of %llx %llx", u64(d), u64(s));
    if (world.no_modes) return VK_ERROR_SURFACE_LOST_KHR;
    return List("modes", world.mode, world.modes, n, out);
}
VK(VkResult) SurfaceCan(VkPhysicalDevice d, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR *c) {
    NOTE("capabilities of %llx %llx", u64(d), u64(s));
    *c = world.can;
    c->currentExtent = {u32(std::max(state.width, 32)), u32(std::max(state.height, 24))};
    if (world.own_extent) c->currentExtent = {~0u, ~0u};
    return VK_SUCCESS;
}
VK(VkResult) CreateSwapchain(VkDevice, const VkSwapchainCreateInfoKHR *i, A a, VkSwapchainKHR *out) {
    *out = New<VkSwapchainKHR>();
    NOTE("swapchain %llx, %s: %d%s, %x %llx %u, %d %d, %u x %u, %u %x, %d %u: %u %u, %x %x %d %u %llx, %p", u64(*out), Held(), int(i->sType), Chain(i->pNext).c_str(), i->flags,
         u64(i->surface), i->minImageCount, int(i->imageFormat), int(i->imageColorSpace), i->imageExtent.width, i->imageExtent.height, i->imageArrayLayers,
         i->imageUsage, int(i->imageSharingMode), i->queueFamilyIndexCount, i->pQueueFamilyIndices[0], i->pQueueFamilyIndices[1], int(i->preTransform),
         int(i->compositeAlpha), int(i->presentMode), i->clipped, u64(i->oldSwapchain), a);
    // Never fewer than before: the original then waits with a semaphore that is gone, and Blood does not.
    world.chosen_images = std::max(world.chosen_images, i->minImageCount + (Below(4) == 0 ? 1 : 0));
    return VK_SUCCESS;
}
VK(VkResult) SwapchainImages(VkDevice d, VkSwapchainKHR s, uint32_t *n, VkImage *out) {
    VkImage images[16];
    for (u32 i = 0; i < 16; ++i) images[i] = VkImage(u64(s) << 8 | i);
    NOTE("images of %llx %llx", u64(d), u64(s));
    return Without([&] { return List("images", images, world.chosen_images, n, out); });
}
VK(VkResult) Acquire(VkDevice d, VkSwapchainKHR s, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t *image) {
    if (quiet) { *image = 0; return VK_SUCCESS; }
    *image = u32(Below(world.chosen_images));
    if (Below(100) == 0 && state.width) state.width += 16; // the user pulls at the window
    now += Below(400'000);
    const VkResult bad[] = {VK_SUBOPTIMAL_KHR, VK_ERROR_SURFACE_LOST_KHR, VK_ERROR_OUT_OF_DATE_KHR, VK_ERROR_UNKNOWN};
    const VkResult r = Below(1000) < world.trouble * 3 ? bad[Below(4)] : VK_SUCCESS;
    NOTE("acquire %llx %llx %llu %llx %llx: %d, image %u", u64(d), u64(s), timeout, u64(semaphore), u64(fence), int(r), *image);
    return r;
}
VK(VkResult) QueuePresent(VkQueue q, const VkPresentInfoKHR *i) {
    if (quiet) return VK_SUCCESS;
    now += Below(600'000) + (Below(200) == 0 ? 12'000'000 : 0) + (world.slow ? 25'000'000 : 0);
    const VkResult r = Trouble() ? (Below(2) ? VK_SUBOPTIMAL_KHR : VK_ERROR_OUT_OF_DATE_KHR) : VK_SUCCESS;
    NOTE("present on %llx, %s: %d%s, %u %llx, %u %llx %u %p: %d", u64(q), Held(), int(i->sType), Chain(i->pNext).c_str(), i->waitSemaphoreCount,
         u64(i->pWaitSemaphores[0]), i->swapchainCount, u64(i->pSwapchains[0]), i->pImageIndices[0], i->pResults, int(r));
    return r;
}
VK(VkResult) WaitIdle(VkDevice d) {
    NOTE("wait for %llx, %s", u64(d), Held());
    return Trouble() ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
}

// ---- making things
VK(VkResult) CreateImageView(VkDevice, const VkImageViewCreateInfo *i, A a, VkImageView *out) {
    *out = New<VkImageView>();
    NOTE("image view %llx: %d%s %x %llx %d %d, %d %d %d %d, %s %p", u64(*out), int(i->sType), Chain(i->pNext).c_str(), i->flags, u64(i->image), int(i->viewType), int(i->format),
         int(i->components.r), int(i->components.g), int(i->components.b), int(i->components.a), Range(i->subresourceRange).c_str(), a);
    return VK_SUCCESS;
}
VK(VkResult) CreateSemaphore(VkDevice, const VkSemaphoreCreateInfo *i, A a, VkSemaphore *out) {
    *out = New<VkSemaphore>();
    NOTE("semaphore %llx: %d%s %x %p", u64(*out), int(i->sType), Chain(i->pNext).c_str(), i->flags, a);
    return VK_SUCCESS;
}
VK(VkResult) CreateFence(VkDevice, const VkFenceCreateInfo *i, A a, VkFence *out) {
    *out = New<VkFence>();
    NOTE("fence %llx: %d%s %x %p", u64(*out), int(i->sType), Chain(i->pNext).c_str(), i->flags, a);
    return VK_SUCCESS;
}
VK(VkResult) CreateSampler(VkDevice, const VkSamplerCreateInfo *i, A a, VkSampler *out) {
    *out = New<VkSampler>();
    NOTE("sampler %llx: %d%s %x, %d %d %d, %d %d %d, %a %u %a, %u %d, %a %a, %d %u %p", u64(*out), int(i->sType), Chain(i->pNext).c_str(), i->flags, int(i->magFilter), int(i->minFilter),
         int(i->mipmapMode), int(i->addressModeU), int(i->addressModeV), int(i->addressModeW), i->mipLodBias, i->anisotropyEnable, i->maxAnisotropy,
         i->compareEnable, int(i->compareOp), i->minLod, i->maxLod, int(i->borderColor), i->unnormalizedCoordinates, a);
    return VK_SUCCESS;
}
VK(VkResult) CreateSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo *i, A, VkDescriptorSetLayout *out) {
    *out = New<VkDescriptorSetLayout>();
    std::string s;
    for (u32 n = 0; n < i->bindingCount; ++n) {
        const auto &b = i->pBindings[n];
        s += fmt::format(" ({} {} {} {} {:x})", b.binding, int(b.descriptorType), b.descriptorCount, b.stageFlags, b.pImmutableSamplers ? u64(b.pImmutableSamplers[0]) : 0);
    }
    NOTE("set layout %llx: %d%s %x%s", u64(*out), int(i->sType), Chain(i->pNext).c_str(), i->flags, s.c_str());
    return VK_SUCCESS;
}
VK(VkResult) CreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo *i, A, VkPipelineLayout *out) {
    *out = New<VkPipelineLayout>();
    const auto &c = i->pPushConstantRanges[0];
    NOTE("pipeline layout %llx: %d%s %x, %u %llx, %u (%u %u %u)", u64(*out), int(i->sType), Chain(i->pNext).c_str(), i->flags, i->setLayoutCount, u64(i->pSetLayouts[0]),
         i->pushConstantRangeCount, c.stageFlags, c.offset, c.size);
    return VK_SUCCESS;
}
VK(VkResult) CreateShaderModule(VkDevice, const VkShaderModuleCreateInfo *i, A, VkShaderModule *out) {
    *out = New<VkShaderModule>();
    NOTE("shader %llx: %d%s %x %llu %llx", u64(*out), int(i->sType), Chain(i->pNext).c_str(), i->flags, u64(i->codeSize), Hash(i->pCode, i->codeSize));
    return VK_SUCCESS;
}
std::string Stage(const VkPipelineShaderStageCreateInfo &s) {
    return fmt::format(" ({}{} {} {} {:x} {} {})", int(s.sType), Chain(s.pNext), s.flags, int(s.stage), u64(s.module), s.pName, s.pSpecializationInfo != nullptr);
}
VK(VkResult) CreateGraphicsPipelines(VkDevice, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *i, A, VkPipeline *out) {
    *out = New<VkPipeline>();
    const auto &v = *i->pVertexInputState;
    const auto &y = *i->pInputAssemblyState;
    const auto &w = *i->pViewportState;
    const auto &r = *i->pRasterizationState;
    const auto &m = *i->pMultisampleState;
    const auto &b = *i->pColorBlendState;
    const auto &t = *i->pDynamicState;
    const auto &p = b.pAttachments[0];
    const auto &port = w.pViewports[0];
    const auto &cut = w.pScissors[0];
    std::string s = fmt::format("pipeline {:x} of {:x} {}: {}{} {}, {}", u64(*out), u64(c), n, int(i->sType), Chain(i->pNext), i->flags, i->stageCount);
    for (u32 k = 0; k < i->stageCount; ++k) s += Stage(i->pStages[k]);
    s += fmt::format(" vertices {} {} {} {}, {} {} {}", int(v.sType), v.flags, v.vertexBindingDescriptionCount, v.vertexAttributeDescriptionCount, int(y.sType), int(y.topology), y.primitiveRestartEnable);
    s += fmt::format(", tessellation {}, viewports {} {} ({} {} {} {} {} {}) {} ({} {} {} {})", i->pTessellationState != nullptr, int(w.sType), w.viewportCount, port.x, port.y, port.width,
                     port.height, port.minDepth, port.maxDepth, w.scissorCount, cut.offset.x, cut.offset.y, cut.extent.width, cut.extent.height);
    s += fmt::format(", raster {} {} {} {} {} {} {} {} {} {} {}", int(r.sType), r.depthClampEnable, r.rasterizerDiscardEnable, int(r.polygonMode), r.cullMode, int(r.frontFace), r.depthBiasEnable,
                     r.depthBiasConstantFactor, r.depthBiasClamp, r.depthBiasSlopeFactor, r.lineWidth);
    s += fmt::format(", samples {} {} {} {} {} {} {}, depth {}", int(m.sType), int(m.rasterizationSamples), m.sampleShadingEnable, m.minSampleShading, m.pSampleMask != nullptr, m.alphaToCoverageEnable,
                     m.alphaToOneEnable, i->pDepthStencilState != nullptr);
    s += fmt::format(", blend {} {} {} {} ({} {} {} {} {} {} {} {}) {} {} {} {}", int(b.sType), b.logicOpEnable, int(b.logicOp), b.attachmentCount, p.blendEnable, int(p.srcColorBlendFactor),
                     int(p.dstColorBlendFactor), int(p.colorBlendOp), int(p.srcAlphaBlendFactor), int(p.dstAlphaBlendFactor), int(p.alphaBlendOp), p.colorWriteMask, b.blendConstants[0],
                     b.blendConstants[1], b.blendConstants[2], b.blendConstants[3]);
    s += fmt::format(", dynamic {} {} {} {}, {:x} {:x} {} {:x} {}", int(t.sType), t.dynamicStateCount, int(t.pDynamicStates[0]), int(t.pDynamicStates[1]), u64(i->layout), u64(i->renderPass),
                     i->subpass, u64(i->basePipelineHandle), i->basePipelineIndex);
    NOTE("%s", s.c_str());
    return VK_SUCCESS;
}
VK(VkResult) CreateComputePipelines(VkDevice, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo *i, A, VkPipeline *out) {
    *out = New<VkPipeline>();
    NOTE("pipeline %llx of %llx %u: %d%s %x%s %llx %llx %d", u64(*out), u64(c), n, int(i->sType), Chain(i->pNext).c_str(), i->flags, Stage(i->stage).c_str(), u64(i->layout),
         u64(i->basePipelineHandle), i->basePipelineIndex);
    return VK_SUCCESS;
}
VK(VkResult) SetName(VkDevice, const VkDebugUtilsObjectNameInfoEXT *i) {
    NOTE("%llx is %d %d%s %s", i->objectHandle, int(i->sType), int(i->objectType), Chain(i->pNext).c_str(), i->pObjectName);
    return VK_SUCCESS;
}
template <typename T, char K> VK(void) Destroy(VkDevice d, T handle, A a) { if (handle) NOTE("destroy %c %llx %llx %p", K, u64(d), u64(handle), a); }
VK(void) DestroySurface(VkInstance d, VkSurfaceKHR handle, A a) { NOTE("destroy surface %llx %llx %p", u64(d), u64(handle), a); }
VK(VkResult) WaitFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout) {
    if (quiet) return VK_SUCCESS;
    now += Below(300'000);
    const VkResult r = Below(50) == 0 ? VK_TIMEOUT : VK_SUCCESS;
    NOTE("wait for %llx %u %llx %u %llu: %d", u64(d), n, u64(f[0]), all, timeout, int(r));
    return r;
}
VK(VkResult) ResetFences(VkDevice d, uint32_t n, const VkFence *f) { NOTE("reset %llx %u %llx", u64(d), n, u64(f[0])); return VK_SUCCESS; }

// ---- commands
VK(VkResult) ResetCommands(VkCommandBuffer c, VkCommandBufferResetFlags f) { NOTE("%llx: reset %x", u64(c), f); return VK_SUCCESS; }
VK(void) Label(VkCommandBuffer c, const VkDebugUtilsLabelEXT *i) {
    NOTE("%llx: label %d %s %a %a %a %a", u64(c), int(i->sType), i->pLabelName, i->color[0], i->color[1], i->color[2], i->color[3]);
}
VK(void) LabelEnd(VkCommandBuffer c) { NOTE("%llx: label ends", u64(c)); }
VK(void) Barrier2(VkCommandBuffer c, const VkDependencyInfo *i) {
    if (quiet) return;
    std::string s = fmt::format("{:x}: barrier {}{} {}, {} {} {}", u64(c), int(i->sType), Chain(i->pNext), i->dependencyFlags, i->memoryBarrierCount, i->bufferMemoryBarrierCount,
                                i->imageMemoryBarrierCount);
    for (u32 n = 0; n < i->memoryBarrierCount; ++n) {
        const auto &b = i->pMemoryBarriers[n];
        s += fmt::format(" ({}{} {:x} {:x} {:x} {:x})", int(b.sType), Chain(b.pNext), b.srcStageMask, b.srcAccessMask, b.dstStageMask, b.dstAccessMask);
    }
    for (u32 n = 0; n < i->imageMemoryBarrierCount; ++n) {
        const auto &b = i->pImageMemoryBarriers[n];
        s += fmt::format(" ({}{} {:x} {:x} {:x} {:x}, {} {}, {} {} {:x} {})", int(b.sType), Chain(b.pNext), b.srcStageMask, b.srcAccessMask, b.dstStageMask, b.dstAccessMask, int(b.oldLayout),
                         int(b.newLayout), b.srcQueueFamilyIndex, b.dstQueueFamilyIndex, u64(b.image), Range(b.subresourceRange));
    }
    Note("%s", s.c_str());
}
VK(void) Barrier(VkCommandBuffer c, VkPipelineStageFlags from, VkPipelineStageFlags to, VkDependencyFlags f, uint32_t m, const VkMemoryBarrier *pm, uint32_t bn, const VkBufferMemoryBarrier *,
                 uint32_t in, const VkImageMemoryBarrier *pi) {
    if (quiet) return;
    std::string s = fmt::format("{:x}: old barrier {:x} {:x} {}, {} {} {}", u64(c), from, to, f, m, bn, in);
    for (u32 n = 0; n < m; ++n) s += fmt::format(" ({}{} {:x} {:x})", int(pm[n].sType), Chain(pm[n].pNext), pm[n].srcAccessMask, pm[n].dstAccessMask);
    for (u32 n = 0; n < in; ++n) {
        const auto &b = pi[n];
        s += fmt::format(" ({}{} {:x} {:x}, {} {}, {} {} {:x} {})", int(b.sType), Chain(b.pNext), b.srcAccessMask, b.dstAccessMask, int(b.oldLayout), int(b.newLayout), b.srcQueueFamilyIndex,
                         b.dstQueueFamilyIndex, u64(b.image), Range(b.subresourceRange));
    }
    Note("%s", s.c_str());
}
VK(void) Clear(VkCommandBuffer c, VkImage i, VkImageLayout l, const VkClearColorValue *v, uint32_t n, const VkImageSubresourceRange *r) {
    NOTE("%llx: clear %llx %d, %a %a %a %a, %u %s", u64(c), u64(i), int(l), v->float32[0], v->float32[1], v->float32[2], v->float32[3], n, Range(r[0]).c_str());
}
VK(void) Blit(VkCommandBuffer c, VkImage from, VkImageLayout l, VkImage to, VkImageLayout m, uint32_t n, const VkImageBlit *b, VkFilter f) {
    const auto &p = b->srcOffsets, &q = b->dstOffsets;
    NOTE("%llx: blit %llx %d to %llx %d, %u %s (%d %d %d, %d %d %d) %s (%d %d %d, %d %d %d) %d", u64(c), u64(from), int(l), u64(to), int(m), n, Layers(b->srcSubresource).c_str(), p[0].x, p[0].y,
         p[0].z, p[1].x, p[1].y, p[1].z, Layers(b->dstSubresource).c_str(), q[0].x, q[0].y, q[0].z, q[1].x, q[1].y, q[1].z, int(f));
}
VK(void) CopyToBuffer(VkCommandBuffer c, VkImage i, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy *r) {
    NOTE("%llx: copy %llx %d to %llx, %u: %llu %u %u %s %d %d %d, %u %u %u", u64(c), u64(i), int(l), u64(b), n, r->bufferOffset, r->bufferRowLength, r->bufferImageHeight,
         Layers(r->imageSubresource).c_str(), r->imageOffset.x, r->imageOffset.y, r->imageOffset.z, r->imageExtent.width, r->imageExtent.height, r->imageExtent.depth);
}
VK(void) Bind(VkCommandBuffer c, VkPipelineBindPoint p, VkPipeline x) { NOTE("%llx: bind %d %llx", u64(c), int(p), u64(x)); }
VK(void) Viewport(VkCommandBuffer c, uint32_t first, uint32_t n, const VkViewport *v) {
    NOTE("%llx: viewport %u %u, %a %a %a %a %a %a", u64(c), first, n, v->x, v->y, v->width, v->height, v->minDepth, v->maxDepth);
}
VK(void) Scissor(VkCommandBuffer c, uint32_t first, uint32_t n, const VkRect2D *r) {
    NOTE("%llx: scissor %u %u, %d %d %u %u", u64(c), first, n, r->offset.x, r->offset.y, r->extent.width, r->extent.height);
}
VK(void) Push(VkCommandBuffer c, VkPipelineLayout l, VkShaderStageFlags s, uint32_t at, uint32_t n, const void *v) {
    if (quiet) return;
    std::string t;
    for (u32 i = 0; i < n / 4; ++i) t += fmt::format(" {:x}", static_cast<const u32 *>(v)[i]);
    Note("%llx: constants %llx %x %u %u:%s", u64(c), u64(l), s, at, n, t.c_str());
}
VK(void) PushSet(VkCommandBuffer c, VkPipelineBindPoint p, VkPipelineLayout l, uint32_t set, uint32_t n, const VkWriteDescriptorSet *w) {
    if (quiet) return;
    std::string t;
    for (u32 i = 0; i < n; ++i)
        t += fmt::format(" ({}{} {:x} {} {} {} {}: {:x} {:x} {})", int(w[i].sType), Chain(w[i].pNext), u64(w[i].dstSet), w[i].dstBinding, w[i].dstArrayElement, w[i].descriptorCount,
                         int(w[i].descriptorType), u64(w[i].pImageInfo->sampler), u64(w[i].pImageInfo->imageView), int(w[i].pImageInfo->imageLayout));
    Note("%llx: set %d %llx %u%s", u64(c), int(p), u64(l), set, t.c_str());
}
VK(void) BeginRendering(VkCommandBuffer c, const VkRenderingInfo *i) {
    const auto &a = i->pColorAttachments[0];
    const auto &area = i->renderArea;
    const auto *clear = a.clearValue.color.float32;
    NOTE("%llx: render %d%s %x, %d %d %u %u, %u %x %u (%d%s %llx %d, %d %llx %d, %d %d, %a %a %a %a) %d %d", u64(c), int(i->sType), Chain(i->pNext).c_str(), i->flags, area.offset.x, area.offset.y,
         area.extent.width, area.extent.height, i->layerCount, i->viewMask, i->colorAttachmentCount, int(a.sType), Chain(a.pNext).c_str(), u64(a.imageView), int(a.imageLayout), int(a.resolveMode),
         u64(a.resolveImageView), int(a.resolveImageLayout), int(a.loadOp), int(a.storeOp), clear[0], clear[1], clear[2], clear[3], i->pDepthAttachment != nullptr, i->pStencilAttachment != nullptr);
}
VK(void) EndRendering(VkCommandBuffer c) { NOTE("%llx: rendering ends", u64(c)); }
VK(void) Draw(VkCommandBuffer c, uint32_t v, uint32_t i, uint32_t fv, uint32_t fi) { NOTE("%llx: draw %u %u %u %u", u64(c), v, i, fv, fi); }
VK(void) Dispatch(VkCommandBuffer c, uint32_t x, uint32_t y, uint32_t z) { NOTE("%llx: dispatch %u %u %u", u64(c), x, y, z); }

// ---- memory, for VMA: its allocations are not compared, the images and buffers are
VK(void) DeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties *p) {
    *p = {};
    p->apiVersion = VK_API_VERSION_1_3;
    p->limits.bufferImageGranularity = 1024;
    p->limits.nonCoherentAtomSize = 64;
    p->limits.maxMemoryAllocationCount = 4096;
}
VK(void) MemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *p) {
    *p = {};
    p->memoryTypeCount = 2;
    p->memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
    p->memoryTypes[1] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 1};
    p->memoryHeapCount = 2;
    p->memoryHeaps[0] = {64ull << 30, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    p->memoryHeaps[1] = {512ull << 20, 0};
}
VK(VkResult) Allocate(VkDevice, const VkMemoryAllocateInfo *i, A, VkDeviceMemory *m) {
    static u64 numbers = 1;
    *m = VkDeviceMemory(++numbers * 2 + 1); // odd: not the CPU's
    if (i->memoryTypeIndex == 1) {
        auto *at = static_cast<u32 *>(VirtualAlloc(nullptr, i->allocationSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        for (u64 n = 0; n < i->allocationSize / 4; n += 256) at[n] = u32(n * 0x9e3779b1);
        *m = VkDeviceMemory(at);
    }
    return VK_SUCCESS;
}
VK(void) Free(VkDevice, VkDeviceMemory m, A) { if (m && !(u64(m) & 1)) VirtualFree(reinterpret_cast<void *>(m), 0, MEM_RELEASE); }
VK(VkResult) Map(VkDevice, VkDeviceMemory m, VkDeviceSize at, VkDeviceSize, VkMemoryMapFlags, void **out) { *out = reinterpret_cast<u8 *>(m) + at; return VK_SUCCESS; }
VK(void) Unmap(VkDevice, VkDeviceMemory) {}
VK(VkResult) Ranges(VkDevice, uint32_t, const VkMappedMemoryRange *) { return VK_SUCCESS; }
VK(VkResult) BindBuffer(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
VK(VkResult) BindImage(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
VK(void) BufferNeeds(VkDevice, VkBuffer b, VkMemoryRequirements *r) { *r = {world.sizes[u64(b)], 256, 3}; }
VK(void) ImageNeeds(VkDevice, VkImage b, VkMemoryRequirements *r) { *r = {world.sizes[u64(b)], 1024, 1}; }
VK(VkResult) CreateBuffer(VkDevice, const VkBufferCreateInfo *i, A, VkBuffer *out) {
    *out = New<VkBuffer>();
    world.sizes[u64(*out)] = (i->size + 255) & ~255ull;
    NOTE("buffer %llx: %d%s %x %llu %x %d", u64(*out), int(i->sType), Chain(i->pNext).c_str(), i->flags, i->size, i->usage, int(i->sharingMode));
    return VK_SUCCESS;
}
VK(void) DestroyBuffer(VkDevice, VkBuffer b, A) { if (b) NOTE("destroy buffer %llx", u64(b)); }
VK(VkResult) CreateImage(VkDevice, const VkImageCreateInfo *i, A, VkImage *out) {
    // The presenter's: a frame's own is tried twice, one for generation once. The passes' must not fail.
    const bool fail = i->format == VK_FORMAT_R8G8B8A8_UNORM && !world.failed && Below(1000) < world.fail_images;
    world.failed = fail && !(i->usage & VK_IMAGE_USAGE_STORAGE_BIT);
    *out = fail ? VkImage{} : New<VkImage>();
    world.sizes[u64(*out)] = (u64(i->extent.width) * i->extent.height * 8 + 1024) & ~1023ull;
    NOTE("image %llx: %d%s %x %d %d %u %u %u, %u %u %d %d %x %d %u %d", u64(*out), int(i->sType), Chain(i->pNext).c_str(), i->flags, int(i->imageType), int(i->format), i->extent.width,
         i->extent.height, i->extent.depth, i->mipLevels, i->arrayLayers, int(i->samples), int(i->tiling), i->usage, int(i->sharingMode), i->queueFamilyIndexCount, int(i->initialLayout));
    return fail ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}
VK(void) DestroyImage(VkDevice, VkImage i, A) { if (i) NOTE("destroy image %llx", u64(i)); }
VK(void) CopyBuffer(VkCommandBuffer, VkBuffer, VkBuffer, uint32_t, const VkBufferCopy *) {}

// In the order of PRESENT_SLOTS in gpu_tests/present.blood.
#define DRIVER(X)                                                                                                                              \
    X(vkAcquireNextImageKHR, Acquire) X(vkCmdBeginDebugUtilsLabelEXT, Label) X(vkCmdBeginRendering, BeginRendering)                            \
    X(vkCmdBindPipeline, Bind) X(vkCmdBlitImage, Blit) X(vkCmdClearColorImage, Clear) X(vkCmdCopyImageToBuffer, CopyToBuffer)                  \
    X(vkCmdDispatch, Dispatch) X(vkCmdDraw, Draw) X(vkCmdEndDebugUtilsLabelEXT, LabelEnd) X(vkCmdEndRendering, EndRendering)                   \
    X(vkCmdPipelineBarrier, Barrier) X(vkCmdPipelineBarrier2, Barrier2) X(vkCmdPushConstants, Push)                                            \
    X(vkCmdPushDescriptorSetKHR, PushSet) X(vkCmdSetScissor, Scissor) X(vkCmdSetViewport, Viewport)                                            \
    X(vkCreateComputePipelines, CreateComputePipelines) X(vkCreateDescriptorSetLayout, CreateSetLayout) X(vkCreateFence, CreateFence)          \
    X(vkCreateGraphicsPipelines, CreateGraphicsPipelines) X(vkCreateImageView, CreateImageView) X(vkCreatePipelineLayout, CreatePipelineLayout) \
    X(vkCreateSampler, CreateSampler) X(vkCreateSemaphore, CreateSemaphore) X(vkCreateShaderModule, CreateShaderModule)                        \
    X(vkCreateSwapchainKHR, CreateSwapchain) X(vkDestroyDescriptorSetLayout, (Destroy<VkDescriptorSetLayout, 'd'>))                            \
    X(vkDestroyFence, (Destroy<VkFence, 'f'>)) X(vkDestroyImageView, (Destroy<VkImageView, 'v'>)) X(vkDestroyPipeline, (Destroy<VkPipeline, 'p'>)) \
    X(vkDestroyPipelineLayout, (Destroy<VkPipelineLayout, 'l'>)) X(vkDestroySampler, (Destroy<VkSampler, 's'>))                                \
    X(vkDestroySemaphore, (Destroy<VkSemaphore, 'x'>)) X(vkDestroyShaderModule, (Destroy<VkShaderModule, 'm'>))                                \
    X(vkDestroySurfaceKHR, DestroySurface) X(vkDestroySwapchainKHR, (Destroy<VkSwapchainKHR, 'w'>)) X(vkDeviceWaitIdle, WaitIdle)              \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR, SurfaceCan) X(vkGetPhysicalDeviceSurfaceFormatsKHR, SurfaceFormats)                           \
    X(vkGetPhysicalDeviceSurfacePresentModesKHR, SurfaceModes) X(vkGetPhysicalDeviceMemoryProperties, MemoryProperties) X(vkGetSwapchainImagesKHR, SwapchainImages)                                     \
    X(vkQueuePresentKHR, QueuePresent) X(vkResetCommandBuffer, ResetCommands) X(vkResetFences, ResetFences)                                    \
    X(vkSetDebugUtilsObjectNameEXT, SetName) X(vkWaitForFences, WaitFences)
#define X(name, function) reinterpret_cast<void *>(function),
void *const driver[] = {DRIVER(X)};
#undef X

VmaAllocator NewAllocator(decltype(&vmaCreateAllocator) create) {
    VmaVulkanFunctions f{};
    f.vkGetPhysicalDeviceProperties = DeviceProperties;
    f.vkGetPhysicalDeviceMemoryProperties = MemoryProperties;
    f.vkAllocateMemory = Allocate;
    f.vkFreeMemory = Free;
    f.vkMapMemory = Map;
    f.vkUnmapMemory = Unmap;
    f.vkFlushMappedMemoryRanges = Ranges;
    f.vkInvalidateMappedMemoryRanges = Ranges;
    f.vkBindBufferMemory = BindBuffer;
    f.vkBindImageMemory = BindImage;
    f.vkGetBufferMemoryRequirements = BufferNeeds;
    f.vkGetImageMemoryRequirements = ImageNeeds;
    f.vkCreateBuffer = CreateBuffer;
    f.vkDestroyBuffer = DestroyBuffer;
    f.vkCreateImage = CreateImage;
    f.vkDestroyImage = DestroyImage;
    f.vkCmdCopyBuffer = CopyBuffer;
    VmaAllocatorCreateInfo i{};
    i.physicalDevice = VkPhysicalDevice(0x152);
    i.device = VkDevice(0xde0);
    i.instance = VkInstance(0x151);
    i.pVulkanFunctions = &f;
    i.vulkanApiVersion = VK_API_VERSION_1_0;
    VmaAllocator out{};
    create(&i, &out);
    return out;
}
} // namespace
} // namespace PresentSim
