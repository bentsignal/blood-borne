// The original's buffer cache and fault manager for gpu_tests/buffers.blood, on a stage: the scheduler, the texture
// cache, the game's memory and Vulkan are stand-ins that write down what they are asked. Blood's cache gets the same
// stand-ins through its table of functions. There is a world for each side, so that both see the same answers.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <windows.h>
#undef min
#undef max
#undef MemoryBarrier
#include <magic_enum/magic_enum.hpp>
#include <boost/container/small_vector.hpp>
#include <boost/icl/interval_map.hpp>
#include <boost/icl/split_interval_map.hpp>
#include <boost/icl/split_interval_set.hpp>
#include <boost/icl/discrete_interval.hpp>
#include <boost/pool/pool.hpp>
#include <boost/pool/pool_alloc.hpp>
#include <boost/pool/poolfwd.hpp>
#include "bbport_copy.h"
#include "bbport_toggles.h"
#include "common/adaptive_mutex.h"
#include "common/alignment.h"
#include "common/assert.h"
#include "common/debug.h"
#include "common/div_ceil.h"
#include "common/interval_set.h"
#include "common/logging/log.h"
#include "common/spin_lock.h"
#include "core/emulator_settings.h"
#include "core/memory.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/buffer_cache/region_definitions.h"
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_semaphore.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/texture_cache.h"
#include "video_core/host_shaders/fault_buffer_process_comp.h"
#include <vk_mem_alloc.h>
#include "../glue/buffers_outside.h"
#define REF extern "C" __declspec(dllexport)

// ---- the worlds ----

namespace VideoCore { struct StageBuffer; }
using VideoCore::MemoryType;
struct Setup {
    u64 max_buffer, alignment, heap, vram_slabs, system_slabs, integrated, readback_queue, coherent, maintenance6, readbacks, fail_submit;
};
static Setup setup;
struct World {
    std::vector<u64> log;
    u64 handles = 0x100, tick = 1, gpu = 0, images = 1, budget = 0, used = 0, random = 99, vram = 0, system = 0, submits = 0;
    std::deque<std::pair<u64, std::function<void()>>> later;
    std::unordered_map<u64, VideoCore::StageBuffer *> buffers;
    std::unordered_map<u64, u32> memories;
    u8 *staging = nullptr;
    u64 staging_at = 0;
    std::vector<vk::BufferImageCopy> copies;
    alignas(16) u8 image[sizeof(VideoCore::Image)]{};
    u64 lists = 0, lists_offset = 0;
    std::array<VideoCore::StageBuffer *, 2> staging_buffer{};
    u64 counters[8]{};
    u64 Random() { random ^= random << 13; random ^= random >> 7; random ^= random << 17; return random >> 16; }
};
static World worlds[2], *w = worlds;
static bool quiet;
static constexpr u64 StagingBytes = 64 << 20;
static void Say(auto... values) { if (!quiet) (w->log.push_back((u64)(values)), ...); }
static u64 Where(const void *p) { const u64 at = (u64)p, s = (u64)w->staging; return at >= s && at < s + (8ull << 30) ? at - s : at; }
static u64 Hash(const void *p, u64 n) { u64 h = 1469598103934665603ull; for (u64 i = 0; i < n; ++i) h = (h ^ ((const u8 *)p)[i]) * 1099511628211ull; return h; }
static u64 Text(const char *s) { return Hash(s, strlen(s)); }
static u64 Number(std::string_view s) { return Hash(s.data(), s.size()); }
static u64 Number(u64 v) { return v; }
static void Line(const char *format, auto... values) { Say(60, Text(format)); (Say(Number(values)), ...); }
template <typename T> static T Make() { return (T)++w->handles; }

struct StageSettings { u32 GetReadbacksMode() { return (u32)setup.readbacks; } };
static StageSettings stage_settings;

namespace StageCopy {
using Item = BbCopy::Item;
// In the timing they are only queued, as in the game.
static void QueueCopy(const Item &item) { if (quiet) return; Say(1, item.source, Where((void *)item.destination), item.size); item.run(item); }
static void Async(std::function<void()> task) { Say(2); task(); Say(3); }
static void ParallelFor(std::size_t n, const std::function<void(std::size_t)> &task) { Say(4, n); for (std::size_t i = 0; i < n; ++i) task(i); }
}

namespace Vulkan {
struct StageInstance {
    u64 GetMaxBufferSize() const { return setup.max_buffer; }
    vk::Device GetDevice() const { return vk::Device{(VkDevice)0x11}; }
    vk::PhysicalDeviceMemoryProperties GetMemoryProperties() const;
    bool IsIntegrated() const { return setup.integrated; }
    bool IsMaintenance6Supported() const { return setup.maintenance6; }
    vk::Queue GetGraphicsQueue() const { return vk::Queue{(VkQueue)0x21}; }
    vk::Queue GetReadbackQueue() const { return vk::Queue{(VkQueue)setup.readback_queue}; }
    u32 GetGraphicsQueueFamilyIndex() const { return 3; }
    void ReportDeviceLost(const char *where) const { Say(5, Text(where)); }
    u64 UniformMinAlignment() const { return 64; }
    u64 StorageMinAlignment() const { return 16; }
    bool CanReportMemoryUsage() const { return true; }
    u64 GetDeviceMemoryBudgetNow() const { return w->budget; }
    u64 GetDeviceMemoryUsage() const { return w->used; }
};
struct StageSemaphore { // the layout of Vulkan::Semaphore
    explicit StageSemaphore(const StageInstance &i) : instance{&i}, handle{Make<VkSemaphore>()} {}
    vk::Semaphore Handle() const { return handle; }
    u64 NextTick() { return current.fetch_add(1); }
    const void *instance;
    u64 owner[3]{};
    VkSemaphore handle;
    std::atomic<u64> gpu{0}, current{1};
};
static_assert(sizeof(StageSemaphore) == sizeof(Semaphore));
struct StageScheduler {
    u64 CurrentTick() const { return w->tick; }
    bool IsFree(u64 tick) { return w->gpu >= tick; }
    StageScheduler *GetWorkSemaphore() { return this; }
    vk::Semaphore Handle() { return vk::Semaphore{(VkSemaphore)0x31}; }
    bool IsRecordingDeferred() const { return false; }
    void RecordHostCopy(const BbCopy::Item &) {}
    void Run() { while (!w->later.empty() && w->later.front().first <= w->gpu) { auto f = std::move(w->later.front().second); w->later.pop_front(); f(); } }
    void Finish() { Say(6); w->gpu = w->tick++; Run(); }
    void Wait(u64 tick) { Say(7, tick); w->gpu = std::max(w->gpu, tick); if (w->tick <= tick) w->tick = tick + 1; }
    void PopPendingOperations() { Say(8); Run(); }
    void EndRendering() { Say(9); }
    vk::CommandBuffer CommandBuffer() { return vk::CommandBuffer{(VkCommandBuffer)0x41}; }
    void DeferOperation(std::function<void()> f) { w->later.emplace_back(w->tick, std::move(f)); }
};
} // namespace Vulkan

namespace VideoCore {
struct StageBuffer { // the layout of VideoCore::Buffer
    StageBuffer(const Vulkan::StageInstance &, VAddr address, u64 bytes, MemoryType type, std::string_view name = "")
        : cpu_addr{address}, size_bytes{bytes}, mem_type{type}, handle{Make<VkBuffer>()}, bda{(u64)handle << 42} {
        Say(10, address, bytes, (u64)type, Hash(name.data(), name.size()));
        w->buffers[(u64)handle] = this;
        is_coherent = setup.coherent;
        if (type == MemoryType::HostCached && bytes < (1 << 20)) mapped_data = {(u8 *)calloc(1, bytes), bytes};
        if (type == MemoryType::Stream) mapped_data = {(u8 *)0x100000000000ull, bytes};
    }
    StageBuffer(const StageBuffer &) = delete;
    StageBuffer(StageBuffer &&) = delete;
    u64 Offset(VAddr other) const { return other - cpu_addr; }
    vk::Buffer Handle() const { return handle; }
    u64 BufferDeviceAddress() const { return bda; }
    void Flush(u64 offset, u64 size) const { if (!is_coherent) Say(11, handle, offset, size); }
    void Invalidate(u64 offset, u64 size) const { if (!is_coherent) Say(12, handle, offset, size); }
    VAddr cpu_addr;
    size_t size_bytes;
    std::span<u8> mapped_data{};
    bool is_coherent{};
    MemoryType mem_type;
    u64 device{};
    VkBuffer handle;
    u64 bda;
    u64 allocation[2]{};
};
static_assert(sizeof(StageBuffer) == sizeof(Buffer) && offsetof(StageBuffer, mapped_data) == 16 && offsetof(StageBuffer, handle) == 48 && offsetof(StageBuffer, bda) == 56);
struct StageStreamBuffer : StageBuffer {
    StageStreamBuffer(const Vulkan::StageInstance &i, Vulkan::StageScheduler &, MemoryType type, u64 bytes) : StageBuffer{i, 0, bytes, type} {}
    std::optional<u64> Reserve(u64 size, u64 alignment) {
        at = Common::AlignUp(at, alignment);
        if (at + size > size_bytes) at = 0;
        Say(13, size, alignment);
        return std::exchange(at, at + size);
    }
    std::pair<u8 *, u64> Map(u64 size, u64 alignment) { const u64 o = *Reserve(size, alignment); return {mapped_data.data() + o, o}; }
    void Commit() { Say(14); }
    u64 at{};
};
} // namespace VideoCore

namespace Vulkan {
struct StageStagingRef {
    VideoCore::StageBuffer *buffer;
    u64 offset, size;
    u8 *mapped;
    MemoryType type;
    void Flush() const { buffer->Flush(offset, size); }
};
static_assert(sizeof(StageStagingRef) == sizeof(StagingBufferRef));
static StageInstance stage_instance;
struct StageStagingPool {
    StageStagingRef Request(u64 size, MemoryType type, u64 alignment = 0) {
        Say(15, size, (u64)type, alignment);
        if (w->staging_at + size > StagingBytes) w->staging_at = 0;
        const u64 offset = w->staging_at;
        w->staging_at += (size + 255) & ~255ull;
        auto &buffer = w->staging_buffer[type == MemoryType::HostCached];
        if (!buffer) buffer = new VideoCore::StageBuffer(stage_instance, 0, StagingBytes, MemoryType::HostUncached), buffer->mapped_data = {w->staging, StagingBytes};
        return {buffer, offset, size, w->staging + offset, type};
    }
};
struct StageRuntime {
    StageStagingPool pool;
    StageStagingPool &GetStagingPool() { return pool; }
    void CopyBuffer(const VideoCore::StageBuffer *from, const VideoCore::StageBuffer *to, std::span<const vk::BufferCopy> copies) {
        Say(16, from->Handle().operator VkBuffer(), to->Handle().operator VkBuffer(), copies.size());
        for (const auto &c : copies) Say(c.srcOffset, c.dstOffset, c.size);
        // The table for the shaders: what is written into it.
        if (to->mem_type == MemoryType::DeviceLocal && !quiet) for (const auto &c : copies) Say(Hash(w->staging + c.srcOffset, c.size));
    }
    void FillBuffer(const VideoCore::StageBuffer *b, u64 offset, u64 size, u32 value) { Say(17, b->Handle().operator VkBuffer(), offset, size, value); }
    void BeforeImageAccess() { Say(18); }
};
} // namespace Vulkan

namespace Core {
struct StageMemoryManager {
    void CopySparseMemory(VAddr address, u8 *to, u64 size) { Say(19, address, Where(to), size); }
    void TryWriteBacking(void *address, const void *from, u64 size) { Say(20, address, Where(from), size); }
};
static StageMemoryManager stage_memory;
// `Core::Memory::Instance()`, as the names below make it.
struct StageMemory { static StageMemoryManager *StageInstance() { return &stage_memory; } };
} // namespace Core

namespace AmdGpu {
struct StageLiverpool {
    template <bool> void SendCommand(auto &&f) { Say(21); f(); }
};
}

namespace VideoCore {
struct StagePageManager {
    template <bool track, bool is_read> void UpdatePageWatchersForRegion(VAddr base, RegionBits &mask) const { Say(22, base, Hash(&mask, 128), track, is_read); }
};
struct StageTileManager {
    void TileImage(Image &image, std::span<vk::BufferImageCopy> copies, const StageBuffer *buffer, u64 offset) {
        Say(23, buffer->Handle().operator VkBuffer(), offset, copies.size(), image.info.guest_address);
        for (const auto &c : copies) Say(Hash(&c, sizeof c));
    }
};
struct StageTextureCache {
    enum class MetaType { CMask, FMask, HTile };
    StageTileManager tiles;
    static u64 Kind(VAddr address, u32 bits) { return (address >> 6) * 0x9E3779B97F4A7C15ull >> (64 - bits); }
    std::optional<MetaType> IsMeta(VAddr address) const { if (Kind(address, 5) != 4) return {}; return MetaType(Kind(address, 12) % 3); }
    u64 RegistryGeneration() const { return w->images; }
    ImageId FindImageFromRange(VAddr address, u64 size) {
        Say(24, address, size);
        if (Kind(address, 3) != 3) return {};
        auto &info = GetImage(ImageId{0}).info;
        const u64 k = Kind(address, 32);
        info.guest_address = address;
        info.resources.levels = 1 + k % 9;
        info.resources.layers = 1 + (k >> 8) % 6;
        info.size = {u32(1 + (k >> 4) % 1024), u32(1 + (k >> 12) % 1024), u32(1 + (k >> 20) % 3)};
        u32 at = 0;
        for (u32 i = 0; i < 9; ++i) { info.mips_layout[i] = {u32(0x10000 >> i), u32(k % 512 + i), u32(k % 300 + i), at}; at += 0x10000 >> i; }
        GetImage(ImageId{0}).aspect_mask = k & 64 ? vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil : vk::ImageAspectFlags{vk::ImageAspectFlagBits::eColor};
        return ImageId{7};
    }
    Image &GetImage(ImageId id) { if (id.index) Say(25, id.index); return *reinterpret_cast<Image *>(w->image); }
    StageTileManager &GetTileManager() { return tiles; }
};
} // namespace VideoCore

// ---- Vulkan ----

static void Properties(VkPhysicalDeviceMemoryProperties *p) {
    memset(p, 0, sizeof *p);
    // Like a desktop card: system memory first.
    p->memoryTypeCount = 3;
    p->memoryTypes[0] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 1};
    p->memoryTypes[1] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
    p->memoryTypes[2] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 0};
    p->memoryHeapCount = 2;
    p->memoryHeaps[0] = {setup.heap, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    p->memoryHeaps[1] = {16ull << 30, 0};
}
vk::PhysicalDeviceMemoryProperties Vulkan::StageInstance::GetMemoryProperties() const { vk::PhysicalDeviceMemoryProperties p; Properties((VkPhysicalDeviceMemoryProperties *)&p); return p; }

static const struct { const char *name; PFN_vkVoidFunction f; } vulkan[] = {
#define FAKE(name, result, params, ...) {#name, (PFN_vkVoidFunction)+[] params -> result { __VA_ARGS__ }}
    FAKE(vkGetPhysicalDeviceProperties, void, (VkPhysicalDevice, VkPhysicalDeviceProperties *p), strcpy(p->deviceName, "a stage");),
    FAKE(vkGetPhysicalDeviceMemoryProperties, void, (VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *p), Properties(p);),
    FAKE(vkGetDeviceBufferMemoryRequirements, void, (VkDevice, const VkDeviceBufferMemoryRequirements *i, VkMemoryRequirements2 *o),
        Say(30, i->sType, i->pCreateInfo->sType, i->pCreateInfo->size, i->pCreateInfo->usage, i->pCreateInfo->flags, i->pCreateInfo->sharingMode, o->sType);
        o->memoryRequirements = {i->pCreateInfo->size, setup.alignment, setup.system_slabs ? 7u : 6u};),
    FAKE(vkAllocateMemory, VkResult, (VkDevice, const VkMemoryAllocateInfo *i, const VkAllocationCallbacks *, VkDeviceMemory *o),
        Say(31, i->allocationSize, i->memoryTypeIndex, i->pNext ? ((const VkMemoryAllocateFlagsInfo *)i->pNext)->flags : 0);
        if (!i->pNext) { u64 &used = i->memoryTypeIndex ? w->vram : w->system; if (used >= (i->memoryTypeIndex ? setup.vram_slabs : setup.system_slabs)) return VK_ERROR_OUT_OF_DEVICE_MEMORY; ++used; }
        *o = Make<VkDeviceMemory>(); w->memories[(u64)*o] = i->memoryTypeIndex; Say(*o); return VK_SUCCESS;),
    FAKE(vkFreeMemory, void, (VkDevice, VkDeviceMemory m, const VkAllocationCallbacks *), Say(32, m); --(w->memories[(u64)m] ? w->vram : w->system);),
    FAKE(vkQueueBindSparse, VkResult, (VkQueue q, uint32_t n, const VkBindSparseInfo *i, VkFence f),
        const auto *t = (const VkTimelineSemaphoreSubmitInfo *)i->pNext;
        Say(33, q, n, f, i->sType, i->waitSemaphoreCount, i->imageBindCount, i->imageOpaqueBindCount, i->signalSemaphoreCount, *i->pSignalSemaphores, t->sType, t->signalSemaphoreValueCount, *t->pSignalSemaphoreValues, t->waitSemaphoreValueCount, i->bufferBindCount);
        for (u32 b = 0; b < i->bufferBindCount; ++b) { const auto &x = i->pBufferBinds[b]; Say(x.buffer, x.bindCount);
            for (u32 k = 0; k < x.bindCount; ++k) { const auto &y = x.pBinds[k]; Say(y.resourceOffset, y.size, y.memory, y.memoryOffset, y.flags); } }
        return VK_SUCCESS;),
    FAKE(vkCreateCommandPool, VkResult, (VkDevice, const VkCommandPoolCreateInfo *i, const VkAllocationCallbacks *, VkCommandPool *o),
        Say(34, i->flags, i->queueFamilyIndex, i->sType); *o = Make<VkCommandPool>(); return VK_SUCCESS;),
    FAKE(vkAllocateCommandBuffers, VkResult, (VkDevice, const VkCommandBufferAllocateInfo *i, VkCommandBuffer *o),
        Say(35, i->sType, i->commandPool, i->level, i->commandBufferCount); *o = Make<VkCommandBuffer>(); return VK_SUCCESS;),
    FAKE(vkCreateFence, VkResult, (VkDevice, const VkFenceCreateInfo *i, const VkAllocationCallbacks *, VkFence *o), Say(36, i->sType, i->flags); *o = Make<VkFence>(); return VK_SUCCESS;),
    FAKE(vkBeginCommandBuffer, VkResult, (VkCommandBuffer c, const VkCommandBufferBeginInfo *i), Say(37, c, i->sType, i->flags); return VK_SUCCESS;),
    FAKE(vkEndCommandBuffer, VkResult, (VkCommandBuffer c), Say(38, c); return VK_SUCCESS;),
    FAKE(vkCmdCopyBuffer, void, (VkCommandBuffer c, VkBuffer a, VkBuffer b, uint32_t n, const VkBufferCopy *r), Say(39, c, a, b, n, Hash(r, n * sizeof *r));),
    FAKE(vkCmdPipelineBarrier2, void, (VkCommandBuffer c, const VkDependencyInfo *i),
        Say(40, c, i->sType, i->dependencyFlags, i->memoryBarrierCount, i->bufferMemoryBarrierCount, i->imageMemoryBarrierCount);
        for (u32 k = 0; k < i->memoryBarrierCount; ++k) { const auto &b = i->pMemoryBarriers[k]; Say(b.sType, b.srcStageMask, b.srcAccessMask, b.dstStageMask, b.dstAccessMask); }
        for (u32 k = 0; k < i->bufferMemoryBarrierCount; ++k) { const auto &b = i->pBufferMemoryBarriers[k]; Say(b.sType, b.srcStageMask, b.srcAccessMask, b.dstStageMask, b.dstAccessMask, b.buffer, b.offset, b.size, b.srcQueueFamilyIndex, b.dstQueueFamilyIndex); }),
    FAKE(vkQueueSubmit, VkResult, (VkQueue q, uint32_t n, const VkSubmitInfo *i, VkFence f),
        const auto *t = (const VkTimelineSemaphoreSubmitInfo *)i->pNext;
        Say(41, q, n, f, i->sType, i->waitSemaphoreCount, *i->pWaitSemaphores, *i->pWaitDstStageMask, i->commandBufferCount, *i->pCommandBuffers, i->signalSemaphoreCount, t->sType, t->waitSemaphoreValueCount, *t->pWaitSemaphoreValues, t->signalSemaphoreValueCount);
        if (++w->submits == setup.fail_submit) return VK_ERROR_OUT_OF_HOST_MEMORY;
        return VK_SUCCESS;),
    FAKE(vkWaitForFences, VkResult, (VkDevice, uint32_t n, const VkFence *f, VkBool32 all, uint64_t t), Say(42, n, *f, all, t); return VK_SUCCESS;),
    FAKE(vkResetFences, VkResult, (VkDevice, uint32_t n, const VkFence *f), Say(43, n, *f); return VK_SUCCESS;),
    FAKE(vkDestroyFence, void, (VkDevice, VkFence f, const VkAllocationCallbacks *), Say(44, f);),
    FAKE(vkDestroyCommandPool, void, (VkDevice, VkCommandPool p, const VkAllocationCallbacks *), Say(45, p);),
    FAKE(vkCreateDescriptorSetLayout, VkResult, (VkDevice, const VkDescriptorSetLayoutCreateInfo *i, const VkAllocationCallbacks *, VkDescriptorSetLayout *o),
        Say(46, i->sType, i->flags, i->bindingCount);
        for (u32 k = 0; k < i->bindingCount; ++k) { const auto &b = i->pBindings[k]; Say(b.binding, b.descriptorType, b.descriptorCount, b.stageFlags, b.pImmutableSamplers); }
        *o = Make<VkDescriptorSetLayout>(); return VK_SUCCESS;),
    FAKE(vkCreatePipelineLayout, VkResult, (VkDevice, const VkPipelineLayoutCreateInfo *i, const VkAllocationCallbacks *, VkPipelineLayout *o),
        Say(47, i->sType, i->flags, i->setLayoutCount, *i->pSetLayouts, i->pushConstantRangeCount); *o = Make<VkPipelineLayout>(); return VK_SUCCESS;),
    FAKE(vkCreateShaderModule, VkResult, (VkDevice, const VkShaderModuleCreateInfo *i, const VkAllocationCallbacks *, VkShaderModule *o),
        Say(48, i->sType, i->flags, i->codeSize, Hash(i->pCode, i->codeSize)); *o = Make<VkShaderModule>(); return VK_SUCCESS;),
    FAKE(vkDestroyShaderModule, void, (VkDevice, VkShaderModule m, const VkAllocationCallbacks *), Say(49, m);),
    FAKE(vkCreateComputePipelines, VkResult, (VkDevice, VkPipelineCache cache, uint32_t n, const VkComputePipelineCreateInfo *i, const VkAllocationCallbacks *, VkPipeline *o),
        const auto &s = i->stage; const auto *c = s.pSpecializationInfo;
        Say(50, cache, n, i->sType, i->flags, i->layout, i->basePipelineHandle, i->basePipelineIndex, s.sType, s.flags, s.stage, s.module, Text(s.pName), c->mapEntryCount, c->dataSize, Hash(c->pData, c->dataSize));
        for (u32 k = 0; k < c->mapEntryCount; ++k) Say(c->pMapEntries[k].constantID, c->pMapEntries[k].offset, c->pMapEntries[k].size);
        *o = Make<VkPipeline>(); return VK_SUCCESS;),
    FAKE(vkSetDebugUtilsObjectNameEXT, VkResult, (VkDevice, const VkDebugUtilsObjectNameInfoEXT *i), Say(51, i->sType, i->objectType, i->objectHandle, Text(i->pObjectName)); return VK_SUCCESS;),
    FAKE(vkCmdBindPipeline, void, (VkCommandBuffer c, VkPipelineBindPoint b, VkPipeline p), Say(52, c, b, p);),
    FAKE(vkCmdPushDescriptorSetKHR, void, (VkCommandBuffer c, VkPipelineBindPoint b, VkPipelineLayout l, uint32_t set, uint32_t n, const VkWriteDescriptorSet *x),
        Say(53, c, b, l, set, n);
        for (u32 k = 0; k < n; ++k) Say(x[k].sType, x[k].dstSet, x[k].dstBinding, x[k].dstArrayElement, x[k].descriptorCount, x[k].descriptorType, x[k].pBufferInfo->buffer, x[k].pBufferInfo->offset, x[k].pBufferInfo->range);
        w->lists = (u64)x[1].pBufferInfo->buffer; w->lists_offset = x[1].pBufferInfo->offset;),
    FAKE(vkCmdDispatch, void, (VkCommandBuffer c, uint32_t x, uint32_t y, uint32_t z),
        Say(54, c, x, y, z);
        // What the shader does: some pages, near each other.
        u64 *list = (u64 *)(w->buffers[w->lists]->mapped_data.data() + w->lists_offset);
        Say(Hash(list, 8192));
        const u64 page = std::max<u64>(setup.alignment, 0x4000);
        list[0] = w->Random() % 40;
        for (u64 i = 1; i <= list[0]; ++i) list[i] = 0x1040000000ull + w->Random() % (0x1000000 / page) * page;),
#undef FAKE
};
static PFN_vkVoidFunction Find(const char *name) {
    for (const auto &v : vulkan) if (!strcmp(v.name, name)) return v.f;
    return nullptr;
}
static PFN_vkVoidFunction FindInstance(VkInstance, const char *name) { return !strcmp(name, "vkGetDeviceProcAddr") ? (PFN_vkVoidFunction)+[](VkDevice, const char *n) { return Find(n); } : Find(name); }
REF void *ref_buffers_vulkan() { return (void *)FindInstance; }

// ---- the original ----

#define private public // the tests compare what is inside
#define BufferCache StageBufferCache
#define FaultManager StageFaultManager
#define MemoryTracker StageMemoryTracker
#define RegionManager StageRegionManager
#define PageManager StagePageManager
#define RangeSet StageRangeSet
#define RangeMap StageRangeMap
#define Instance StageInstance
#define Scheduler StageScheduler
#define Runtime StageRuntime
#define StagingBufferPool StageStagingPool
#define TextureCache StageTextureCache
#define Liverpool StageLiverpool
#define MemoryManager StageMemoryManager
#define Memory StageMemory
#define Buffer StageBuffer
#define StreamBuffer StageStreamBuffer
#define FindMemoryType StageFindMemoryType
#define EmulatorSettings stage_settings
#define BbCopy StageCopy
#define Semaphore StageSemaphore
#include "video_core/buffer_cache/buffer_cache.h"
#undef Semaphore
#include "video_core/buffer_cache/memory_tracker.h"
#define printf(...) printf("")
#undef LOG_INFO
#undef LOG_WARNING
#define LOG_INFO(part, ...) Line(__VA_ARGS__)
#define LOG_WARNING(part, ...) Line(__VA_ARGS__)
#include "video_core/buffer_cache/buffer_cache.cpp"
#include "video_core/buffer_cache/fault_manager.cpp"
#undef printf
#undef private
#undef Memory
#undef Instance
#undef Buffer
#undef Scheduler
#undef Runtime
#undef TextureCache
#undef PageManager
#undef BbCopy
using namespace VideoCore;

static Vulkan::StageScheduler scheduler;
static Vulkan::StageRuntime runtime;
static StageTextureCache textures;
static StagePageManager pages;
static AmdGpu::StageLiverpool liverpool;
static StageBufferCache *cache;

// ---- doors ----

REF void ref_buffers_setup(const u64 *s) {
    memcpy(&setup, s, sizeof setup);
    auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
#define USE(name) d.name = (PFN_##name)Find(#name);
    USE(vkGetDeviceBufferMemoryRequirements) USE(vkAllocateMemory) USE(vkFreeMemory) USE(vkQueueBindSparse) USE(vkCreateCommandPool)
    USE(vkAllocateCommandBuffers) USE(vkCreateFence) USE(vkBeginCommandBuffer) USE(vkEndCommandBuffer) USE(vkCmdCopyBuffer)
    USE(vkCmdPipelineBarrier2) USE(vkQueueSubmit) USE(vkWaitForFences) USE(vkResetFences) USE(vkDestroyFence) USE(vkDestroyCommandPool)
    USE(vkCreateDescriptorSetLayout) USE(vkCreatePipelineLayout) USE(vkCreateShaderModule) USE(vkDestroyShaderModule) USE(vkCreateComputePipelines)
    USE(vkSetDebugUtilsObjectNameEXT) USE(vkCmdBindPipeline) USE(vkCmdPushDescriptorSetKHR) USE(vkCmdDispatch)
#undef USE
    d.vkGetDeviceBufferMemoryRequirementsKHR = d.vkGetDeviceBufferMemoryRequirements;
    d.vkCmdPipelineBarrier2KHR = d.vkCmdPipelineBarrier2;
    w = worlds;
    for (auto &x : worlds) {
        u8 *staging = x.staging ? x.staging : (u8 *)VirtualAlloc(nullptr, StagingBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        x.~World();
        new (&x) World;
        x.staging = staging;
    }
}
// The device's table of the piece before (ground) goes, so that this one can place its own.
REF void ref_buffers_free(void *table) { VirtualFree(table, 0, MEM_RELEASE); }
REF void ref_buffers_side(u64 side) { w = &worlds[side]; }
REF void ref_buffers_quiet(u64 on) { quiet = on; }
REF u32 *ref_buffers_new() {
    cache = new StageBufferCache(Vulkan::stage_instance, scheduler, runtime, &liverpool, textures, pages);
    return &cache->block_shift;
}
// What the glue makes for Blood, in the order of the original's constructors.
REF void *ref_buffers_make(u64 what, u64 bytes) {
    using namespace Vulkan;
    switch (what) {
    case 0: return new StageStreamBuffer(stage_instance, scheduler, MemoryType::Stream, 128_MB);
    case 1: return new StageBuffer(stage_instance, 0, 64_KB, MemoryType::Stream, "GDS Buffer");
    case 2: return new StageSemaphore(stage_instance);
    case 3: { auto *b = new StageBuffer(stage_instance, 0, bytes / 64, MemoryType::DeviceLocal); return b; }
    case 4: return new StageBuffer(stage_instance, 0, 8 * 8192, MemoryType::HostCached);
    case 5: return new StageBuffer(stage_instance, 0, bytes, MemoryType::DeviceLocal, "BDA Page Table Buffer");
    case 6: { auto *b = new StageBuffer(stage_instance, 0, 16, MemoryType::DeviceLocal, "Null Index Buffer"); runtime.FillBuffer(b, 0, 16, 0); return b; }
    case 7: Vulkan::SetObjectName(stage_instance.GetDevice(), vk::Buffer{((StageBuffer *)bytes)->handle}, "Fault Buffer"); return nullptr;
    }
    return nullptr;
}
REF const void *ref_buffers_shader(u64 *bytes) { *bytes = std::size(FAULT_BUFFER_PROCESS_COMP) * 4; return std::data(FAULT_BUFFER_PROCESS_COMP); }

static void Log(u32 line, u64 a, u64 b) {
    switch (line) { // as the original writes them
    case 0: Line("Buffer arenas of {} MiB (driver buffer limit {} MiB)", a, b); break;
    case 1: Line("Migrating arena"); break;
    case 2: Line("Making range start={}, end={} resident", a, b); break;
    case 3: Line("Unhandled metadata type {}", magic_enum::enum_name(StageTextureCache::MetaType(a))); break;
    case 4: Line("Accessed non-GPU cached memory at {:#x}", a); break;
    }
}
template <typename T> static T &At(void *p) { return *(T *)p; }
REF const BuffersOutside *ref_buffers_table() {
    using namespace Vulkan;
    static BuffersOutside t;
    t = BuffersOutside{
        .watch = [](void *, u64 base, u64 *mask, u32 track, u32 read) { Say(22, base, Hash(mask, 128), track, read); },
        .tick = [](void *) { return scheduler.CurrentTick(); },
        .is_free = [](void *, u64 tick) -> u32 { return scheduler.IsFree(tick); },
        .wait = [](void *, u64 tick, u32 run) { scheduler.Wait(tick); if (run) scheduler.PopPendingOperations(); },
        .finish = [](void *) { scheduler.Finish(); },
        .commands = [](void *) -> void * { scheduler.EndRendering(); return (VkCommandBuffer)scheduler.CommandBuffer(); },
        .later = [](void *, void (*run)(u64), u64 a) { scheduler.DeferOperation([=] { run(a); }); },
        .queue_copy = [](void *, const u64 *item) { StageCopy::QueueCopy(*(const BbCopy::Item *)item); },
        .start_copy = [](const u64 *p) { StageCopy::Async([item = *(const BbCopy::Item *)p] { item.run(item); }); },
        .parallel = [](u64 n, void (*run)(u64, u64), u64 a) { StageCopy::ParallelFor(n, [=](std::size_t i) { run(a, i); }); },
        .staging = [](void *, u64 *out, u64 size, u32 kind, u64 alignment) { *(StageStagingRef *)out = runtime.pool.Request(size, MemoryType(kind), alignment); },
        .reserve = [](void *s, u64 size, u64 alignment) -> u64 { return *At<StageStreamBuffer>(s).Reserve(size, alignment); },
        .map = [](void *s, u64 size, u64 alignment) -> u64 { return At<StageStreamBuffer>(s).Map(size, alignment).second; },
        .commit = [](void *s) { At<StageStreamBuffer>(s).Commit(); },
        .make = [](void *, void *at, u64 address, u64 size) { new (at) StageBuffer(stage_instance, address, size, MemoryType::Sparse); },
        .free = [](void *) {},
        .flush = [](void *b, u64 offset, u64 size) { At<StageBuffer>(b).Flush(offset, size); },
        .invalidate = [](void *b, u64 offset, u64 size) { At<StageBuffer>(b).Invalidate(offset, size); },
        .copy = [](void *, void *a, void *b, const void *copies, u64 n) { runtime.CopyBuffer((StageBuffer *)a, (StageBuffer *)b, {(const vk::BufferCopy *)copies, n}); },
        .fill = [](void *, void *b, u64 offset, u64 size, u32 value) { runtime.FillBuffer((StageBuffer *)b, offset, size, value); },
        .read_game = [](void *, u64 address, void *to, u64 size) { Core::stage_memory.CopySparseMemory(address, (u8 *)to, size); },
        .write_game = [](void *, u64 address, const void *from, u64 size) { Core::stage_memory.TryWriteBacking((void *)address, from, size); },
        .on_gpu_thread = [](void *, void (*run)(u64, u64, u64), u64 a, u64 b, u64 c) { liverpool.SendCommand<true>([=] { run(a, b, c); }); },
        .is_meta = [](void *, u64 address) -> u32 { const auto t = textures.IsMeta(address); return t ? 1 + (u32)*t : 0; },
        .images_at = [](void *) { return textures.RegistryGeneration(); },
        .find_image = [](void *, u64 address, u64 size) -> u32 { return textures.FindImageFromRange(address, size).index; },
        .image = [](void *, void *, u32 id) -> void * { runtime.BeforeImageAccess(); return &textures.GetImage(ImageId{id}); },
        .tile = [](void *, void *image, void *copies, u64 n, void *b, u64 offset) { textures.tiles.TileImage(*(Image *)image, {(vk::BufferImageCopy *)copies, n}, (StageBuffer *)b, offset); },
        .over_budget = [] {},
        .lost = [](void *, const char *where) { stage_instance.ReportDeviceLost(where); },
        .memory_use = [](void *, u64 *out) -> u32 { out[0] = w->used; out[1] = w->budget; return 1; },
        .log = Log,
    };
    t.queue = (void *)0x21;
    t.readback_queue = (void *)setup.readback_queue;
    t.queue_family = 3;
    t.timeline = (void *)0x31;
    t.max_bytes = setup.max_buffer;
    t.integrated = setup.integrated;
    t.uniform_step = 64;
    t.storage_step = 16;
    t.readbacks = setup.readbacks;
    t.off = &runtime_disabled_optimizations;
    void **c = &t.tracker_faults;
    for (int i = 0; i < 7; ++i) c[i] = &worlds[1].counters[i];
    return &t;
}

// What happens to a world by itself.
REF void ref_buffers_turn(u64 what, u64 a, u64 b) {
    switch (what) {
    case 0: w->gpu = std::max(w->gpu, a % 4 == 0 ? w->tick - 1 : std::min(w->tick - 1, w->gpu + a % 3)); scheduler.Run(); break;
    case 1: ++w->images; break;
    case 2: w->used = a; w->budget = b; break;
    case 3: ++w->tick; break;
    case 4: Say(100, a, b); break;
    }
}

REF void ref_buffers_submitted(const Vulkan::SubmitInfo *info, u64 first);
REF u64 ref_buffers_op(u64 what, u64 at, u64 size, u64 how, u64) {
    switch (what) {
    case 0: { const auto [b, o] = cache->ObtainBuffer(at, size, how & 1, how & 2); Say(101, b->Handle().operator VkBuffer(), o); return o; }
    case 1: { const auto [b, o] = cache->ObtainBufferForImage(at, size); Say(101, b->Handle().operator VkBuffer(), o); return o; }
    case 2: cache->CloseGpuWrites(); break;
    case 3: cache->InvalidateMemory(at, size, how & 1); break;
    case 4: cache->InvalidateWriteFault(at, size, how & 1); break;
    case 5: cache->ExtendWriteFault(at); break;
    case 6: cache->ReadMemory(at, size, how & 2, how & 1); break;
    case 7: {
        Vulkan::SubmitInfo info{};
        info.num_wait_semas = how & 1;
        cache->SubmitPendingArenaBinds(info);
        ref_buffers_submitted(&info, how & 1);
        break;
    }
    case 8: {
        const u64 now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        cache->arena_start_ns = now - at * 1'000'000'000 - 500'000'000;
        cache->arena_last_report = at;
        cache->RunArenaCollector();
        break;
    }
    case 9: cache->SynchronizeDmaBuffers(); break;
    case 10: cache->ProcessFaultBuffer(); break;
    case 11: return cache->IsRegionCpuModified(at, size) | cache->IsRegionGpuModified(at, size) << 1;
    }
    return 0;
}
REF void ref_buffers_said(u64 a, u64 b, u64 c) { Say(a, b, c); }
REF void ref_buffers_submitted(const Vulkan::SubmitInfo *info, u64 first) {
    Say(102, info->num_wait_semas);
    for (u32 i = first; i < info->num_wait_semas; ++i) Say((VkSemaphore)info->wait_semas[i], info->wait_ticks[i]);
}
REF u64 ref_buffers_run(u64 what, const u64 *ranges, u64 n, u64 how) {
    u64 sum = 0;
    for (u64 i = 0; i < n; ++i) {
        const auto [b, o] = cache->ObtainBuffer(ranges[(i & 1023) * 2], (u32)ranges[(i & 1023) * 2 + 1], what, false);
        sum += b->size_bytes;
        if (what && (i & 3) == how) cache->CloseGpuWrites();
    }
    return sum;
}

// 0 when both worlds wrote the same down; what differs is printed.
REF u64 ref_buffers_compare(u64 step, u64 *total) {
    auto &a = worlds[0].log, &b = worlds[1].log;
    *total += a.size();
    u64 bad = 0;
    if (a != b) {
        bad = 1;
        const u64 n = std::min(a.size(), b.size());
        u64 i = 0;
        while (i < n && a[i] == b[i]) ++i;
        printf("  step %llu: C++ wrote %zu numbers, Blood %zu; from number %llu on (C++, Blood):\n", (unsigned long long)step, a.size(), b.size(), (unsigned long long)i);
        for (u64 k = i > 24 ? i - 24 : 0; k < i + 16; ++k)
            printf("   %c %#llx, %#llx\n", k == i ? '>' : ' ', k < a.size() ? (unsigned long long)a[k] : 0, k < b.size() ? (unsigned long long)b[k] : 0);
        fflush(stdout);
    }
    a.clear();
    b.clear();
    return bad;
}

// Blood's sets (gpu/ranges.blood, rows.blood) against the original's. Returns the number of the first that differs, or 0.
struct Range { u64 start, end, value, offset; };
struct Ranges { Range *at; u64 count, room; };
REF u64 ref_buffers_state(const Ranges *resident, const Ranges *modified, const Ranges *stamps, u64 *const *open, const u64 *numbers) {
    u64 i = 0;
    bool same = true;
    for (const auto &r : cache->resident_ranges) {
        same = same && i < resident->count && resident->at[i].start == r.start && resident->at[i].end == r.end && resident->at[i].value == (u64)(VkDeviceMemory)r.memory && resident->at[i].offset == r.offset;
        ++i;
    }
    if (!same || i != resident->count) return 1;
    i = 0;
    cache->gpu_modified_ranges.ForEach([&](u64 a, u64 b) { same = same && i < modified->count && modified->at[i].start == a && modified->at[i].end == b; ++i; });
    if (!same || i != modified->count) return 2;
    i = 0;
    cache->gpu_write_ticks.ForEach([&](u64 a, u64 b, u64 v) { same = same && i < stamps->count && stamps->at[i].start == a && stamps->at[i].end == b && stamps->at[i].value == v; ++i; });
    if (!same || i != stamps->count) return 3;
    const u64 n = open[1] - open[0];
    if (n != cache->open_writes.size() * 2 || (n && memcmp(open[0], cache->open_writes.data(), n * 8))) return 4;
    if (numbers[0] != cache->arena_backed || numbers[1] != cache->reserve_used || numbers[2] != cache->reserve_size) return 5;
    return 0;
}
// How much of what was seen.
REF void ref_buffers_seen(u64 *out) {
    out[0] = cache->released_chunks; out[1] = cache->refetched_chunks; out[2] = cache->faulted_chunks; out[3] = cache->arenas.size();
    out[4] = cache->vram_slab_bytes >> 20; out[5] = cache->system_slab_bytes >> 20; out[6] = cache->reserve_used >> 20; out[7] = worlds[0].submits;
}
