// The rasterizer's draw path with a whole Rasterizer on a Vulkan device of its own, for gpu_tests/rasterizer.blood. The
// same file goes into out/ref/bbgpuref.dll with the original, and into a bbhost.dll for the tests, where the same calls
// reach Blood through the glue. The images and buffers are real, the pipelines are made up: no command reaches the
// driver, each is written down instead. Both sides run one after the other on the same memory of the game.
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <shared_mutex>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>
#include <windows.h>
#undef min
#undef max
#undef MemoryBarrier
#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>
#include <boost/icl/interval_map.hpp>
#include <boost/icl/interval_set.hpp>
#include <fmt/format.h>
#include <magic_enum/magic_enum.hpp>
#include <tsl/robin_map.h>
#include <xxhash.h>
#include "bbport_settings.h"
#include "bbport_toggles.h"
#include "core/memory.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include <vk_mem_alloc.h>
#define private public
#define protected public
#include "video_core/amdgpu/liverpool.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/renderer_vulkan/vk_compute_pipeline.h"
#include "video_core/renderer_vulkan/vk_draw_prep.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#undef private
#undef protected
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_frame_capture.h"
#define TEST extern "C" __declspec(dllexport)
extern "C" u64 *runtime_toggles();
using namespace Vulkan;
using AmdGpu::DataFormat;
using AmdGpu::NumberFormat;
using AmdGpu::TileMode;
using Shader::SwStage;
using VideoCore::ImageId;

extern "C" {
u64 runtime_memory_clamp(uintptr_t, uint64_t);
int runtime_memory_region(uintptr_t, uintptr_t *, uintptr_t *, int *);
void runtime_memory_gpu_protect(uintptr_t, uint64_t, int, int);
void runtime_memory_read_backing(uintptr_t, void *, uint64_t);
int runtime_memory_write_backing(uintptr_t, const void *, uint64_t);
int runtime_memory_is_mapped(uintptr_t, uint64_t);
}

namespace {
// ---- the log ----

struct Written { u64 at, size; };
struct Log {
    std::string text;
    std::vector<Written> written; // the constants of its descriptors, in memory of the device: looked at when all copies are done
    std::map<std::pair<std::string, u64>, size_t> seen;
    std::map<std::string, size_t> named;
    std::string Name(const char *kind, u64 handle) {
        if (!handle) return "none";
        const auto [it, first] = seen.try_emplace({kind, handle}, 0);
        if (first) it->second = named[kind]++;
        return fmt::format("{}{}", kind, it->second);
    }
};
Log logs[2]; // the commands, from the recording thread; what this thread says
std::mutex lock;
std::atomic<bool> quiet;
std::string shown;
template <typename... A> void Say(fmt::format_string<A...> f, A &&...v) {
    if (!quiet) logs[1].text += fmt::format(f, std::forward<A>(v)...) + "\n";
}
u64 Hash(const void *p, size_t n) { return n ? XXH3_64bits(p, n) : 0; }

struct Mapped { u64 handle; const u8 *data; u64 size; };
std::vector<Mapped> mapped;

template <typename T> concept Complete = requires { sizeof(T); };
template <typename T> const char *Kind() {
    if constexpr (std::is_same_v<T, VkImage>) return "I";
    else if constexpr (std::is_same_v<T, VkImageView>) return "V";
    else if constexpr (std::is_same_v<T, VkBuffer>) return "B";
    else if constexpr (std::is_same_v<T, VkSampler>) return "S";
    else if constexpr (std::is_same_v<T, VkPipeline>) return "P";
    else if constexpr (std::is_same_v<T, VkPipelineLayout>) return "L";
    else if constexpr (std::is_same_v<T, VkDescriptorSet>) return "D";
    else return "x";
}
template <typename T> std::string One(T v, Log &log = logs[0]) {
    if constexpr (std::is_pointer_v<T>) {
        if constexpr (!Complete<std::remove_pointer_t<T>>) return log.Name(Kind<T>(), u64(v));
        else return v ? "a pointer" : "null";
    } else if constexpr (std::is_enum_v<T>) return fmt::format("{}", u32(v));
    else return fmt::format("{}", v);
}
/// `last` elements at `p`.
template <typename E> std::string Many(const E *p, u64 n) {
    if (!n) return "[]";
    if (!p) return "null";
    std::string s = "[";
    if constexpr (std::is_pointer_v<E> || std::is_same_v<E, u64>) for (u64 i = 0; i < n; ++i) s += One(p[i]) + " ";
    else if constexpr (std::is_same_v<E, VkBufferCopy>) for (u64 i = 0; i < n; ++i) s += fmt::format("{}>{}+{} ", p[i].srcOffset, p[i].dstOffset, p[i].size);
    else if constexpr (std::is_same_v<E, VkVertexInputBindingDescription2EXT>) for (u64 i = 0; i < n; ++i) s += fmt::format("{} {} {} {} {}, ", u32(p[i].sType), p[i].binding, p[i].stride, u32(p[i].inputRate), p[i].divisor);
    else if constexpr (std::is_same_v<E, VkVertexInputAttributeDescription2EXT>) for (u64 i = 0; i < n; ++i) s += fmt::format("{} {} {} {} {}, ", u32(p[i].sType), p[i].location, p[i].binding, u32(p[i].format), p[i].offset);
    else s += fmt::format("{} {:x}", n, Hash(p, n * sizeof(E)));
    return s + "]";
}

std::string Views(const VkDescriptorImageInfo *v, Log &log) {
    return v ? fmt::format("{} {} {}", One(v->sampler, log), One(v->imageView, log), u32(v->imageLayout)) : "null";
}
void SayWrites(u32 n, const VkWriteDescriptorSet *w, Log &log) {
    for (u32 i = 0; i < n; ++i) {
        auto &t = log.text;
        t += fmt::format("  write {} {}.{}+{} type {}", One(w[i].dstSet, log), w[i].dstBinding, w[i].dstArrayElement, w[i].descriptorCount, u32(w[i].descriptorType));
        const bool image = w[i].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || w[i].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE || w[i].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER ||
                           w[i].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        for (u32 k = 0; k < w[i].descriptorCount; ++k) {
            if (image) { t += " " + Views(w[i].pImageInfo ? w[i].pImageInfo + k : nullptr, log); continue; }
            if (!w[i].pBufferInfo) { t += " null"; continue; }
            const auto &b = w[i].pBufferInfo[k];
            t += fmt::format(" {}@{}+{}", One(b.buffer, log), b.offset, s64(b.range));
            for (const auto &m : mapped)
                if (m.handle == u64(b.buffer) && b.offset + b.range <= m.size) log.written.push_back({u64(m.data) + b.offset, b.range});
        }
        t += "\n";
    }
}

// Any command: its numbers, the names of its handles, and of an array what is in it. A pointer's length is the number before it.
template <typename F, int N> struct Hook;
template <typename... A, int N> struct Hook<void(VKAPI_PTR *)(VkCommandBuffer, A...), N> {
    static inline const char *name;
    static void VKAPI_CALL Run(VkCommandBuffer, A... a) {
        if (quiet) return;
        std::scoped_lock lk{lock};
        auto &t = logs[0].text;
        t += name;
        u64 before = 1;
        const auto add = [&]<typename T>(T v) {
            t += ' ';
            if constexpr (std::is_same_v<T, const VkDependencyInfo *>) {
                t += fmt::format("{} {} {} {}", v->dependencyFlags, v->memoryBarrierCount, v->bufferMemoryBarrierCount, v->imageMemoryBarrierCount);
                for (u32 i = 0; i < v->memoryBarrierCount; ++i) { const auto &m = v->pMemoryBarriers[i]; t += fmt::format(" [{:x} {:x} {:x} {:x}]", m.srcStageMask, m.srcAccessMask, m.dstStageMask, m.dstAccessMask); }
                for (u32 i = 0; i < v->bufferMemoryBarrierCount; ++i) {
                    const auto &m = v->pBufferMemoryBarriers[i];
                    t += fmt::format("\n  buffer {} {}+{} {:x} {:x} {:x} {:x}", One(m.buffer), m.offset, m.size, m.srcStageMask, m.srcAccessMask, m.dstStageMask, m.dstAccessMask);
                }
                for (u32 i = 0; i < v->imageMemoryBarrierCount; ++i) {
                    const auto &m = v->pImageMemoryBarriers[i];
                    t += fmt::format("\n  image {} {:x} {:x} {:x} {:x} layout {} to {} {:x}", One(m.image), m.srcStageMask, m.srcAccessMask, m.dstStageMask, m.dstAccessMask, u32(m.oldLayout),
                                     u32(m.newLayout), Hash(&m.subresourceRange, sizeof(m.subresourceRange)));
                }
            } else if constexpr (std::is_same_v<T, const VkRenderingInfo *>) {
                t += fmt::format("{},{} {}x{} layers {}", v->renderArea.offset.x, v->renderArea.offset.y, v->renderArea.extent.width, v->renderArea.extent.height, v->layerCount);
                const auto target = [&](const char *what, const VkRenderingAttachmentInfo *x) {
                    if (x) t += fmt::format("\n  {} {} layout {} load {} store {} clear {:x}", what, One(x->imageView), u32(x->imageLayout), u32(x->loadOp), u32(x->storeOp), x->imageView ? Hash(&x->clearValue, x->loadOp != VK_ATTACHMENT_LOAD_OP_CLEAR ? 0 : what[0] == 'c' ? 16 : 8) : 0);
                };
                for (u32 i = 0; i < v->colorAttachmentCount; ++i) target("color", v->pColorAttachments + i);
                target("depth", v->pDepthAttachment);
                target("stencil", v->pStencilAttachment);
            } else if constexpr (std::is_same_v<T, const VkWriteDescriptorSet *>) {
                t += "\n";
                SayWrites(u32(before), v, logs[0]);
            } else if constexpr (std::is_pointer_v<T> && Complete<std::remove_pointer_t<T>>) {
                using E = std::remove_cv_t<std::remove_pointer_t<T>>;
                if constexpr (std::is_void_v<E>) t += "data";
                else t += Many(v, before);
            } else {
                t += One(v);
            }
            if constexpr (std::is_integral_v<T>) before = u64(v);
        };
        (add(a), ...);
        t += "\n";
    }
};
template <int N> struct Hook<PFN_vkCmdPushConstants, N> {
    static inline const char *name;
    static void VKAPI_CALL Run(VkCommandBuffer, VkPipelineLayout l, VkShaderStageFlags stages, u32 at, u32 size, const void *p) {
        if (quiet) return;
        std::scoped_lock lk{lock};
        auto &t = logs[0].text;
        t += fmt::format("push {} {} {}+{}:", One(l), stages, at, size);
        for (u32 i = 0; i < size / 4; ++i) t += fmt::format(" {:x}", static_cast<const u32 *>(p)[i]);
        t += "\n";
    }
};
template <int N> struct Hook<PFN_vkCmdPushDescriptorSetKHR, N> {
    static inline const char *name;
    static void VKAPI_CALL Run(VkCommandBuffer, VkPipelineBindPoint point, VkPipelineLayout l, u32 set, u32 n, const VkWriteDescriptorSet *w) {
        if (quiet) return;
        std::scoped_lock lk{lock};
        logs[0].text += fmt::format("push set {} {} {} {}\n", u32(point), One(l), set, n);
        SayWrites(n, w, logs[0]);
    }
};
void VKAPI_CALL OnUpdateSets(VkDevice, u32 n, const VkWriteDescriptorSet *w, u32, const VkCopyDescriptorSet *) {
    if (quiet) return;
    // Called by another thread than the commands: with names of its own.
    std::scoped_lock lk{lock};
    logs[1].text += "update sets\n";
    SayWrites(n, w, logs[1]);
}

// A handle that is gone may come back as another object's.
template <typename F> struct Gone;
template <typename H> struct Gone<void(VKAPI_PTR *)(VkDevice, H, const VkAllocationCallbacks *)> {
    static inline PFN_vkVoidFunction real;
    static void VKAPI_CALL Run(VkDevice d, H h, const VkAllocationCallbacks *a) {
        { std::scoped_lock lk{lock}; for (auto &l : logs) l.seen.erase({Kind<H>(), u64(h)}); }
        reinterpret_cast<void(VKAPI_PTR *)(VkDevice, H, const VkAllocationCallbacks *)>(real)(d, h, a);
    }
};

std::map<std::string, PFN_vkVoidFunction> hooks;
/// A function has the same hook under each of its names.
std::string Bare(std::string name) { return name.ends_with("KHR") || name.ends_with("EXT") ? name.substr(0, name.size() - 3) : name; }
PFN_vkGetDeviceProcAddr real_device_proc;
PFN_vkVoidFunction VKAPI_CALL DeviceProc(VkDevice d, const char *name) {
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return PFN_vkVoidFunction(DeviceProc); // Blood's table is filled with what it has so far
    const auto it = hooks.find(Bare(name));
    return it != hooks.end() ? it->second : real_device_proc(d, name);
}
PFN_vkVoidFunction VKAPI_CALL InstanceProc(VkInstance i, const char *name) {
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return PFN_vkVoidFunction(DeviceProc);
    const auto it = hooks.find(Bare(name));
    return it != hooks.end() ? it->second : VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(i, name);
}

#define COMMANDS(X) \
    X(BeginRendering) X(EndRendering) X(BindDescriptorSets) X(BindIndexBuffer) X(BindIndexBuffer2KHR) X(BindPipeline) X(BindVertexBuffers) X(BindVertexBuffers2) X(BlitImage) \
    X(ClearColorImage) X(ClearDepthStencilImage) X(CopyBuffer) X(CopyBufferToImage) X(CopyImage) X(CopyImageToBuffer) X(Dispatch) X(DispatchIndirect) X(Draw) X(DrawIndexed) \
    X(DrawIndexedIndirect) X(DrawIndexedIndirectCount) X(DrawIndirect) X(DrawIndirectCount) X(FillBuffer) X(PipelineBarrier2) X(PushConstants) X(PushDescriptorSetKHR) X(ResolveImage) \
    X(SetAttachmentFeedbackLoopEnableEXT) X(SetBlendConstants) X(SetColorWriteMaskEXT) X(SetCullMode) X(SetDepthBias) X(SetDepthBiasEnable) X(SetDepthBounds) \
    X(SetDepthBoundsTestEnable) X(SetDepthCompareOp) X(SetDepthTestEnable) X(SetDepthWriteEnable) X(SetFrontFace) X(SetLineWidth) X(SetPrimitiveRestartEnable) \
    X(SetRasterizerDiscardEnable) X(SetScissorWithCount) X(SetStencilCompareMask) X(SetStencilOp) X(SetStencilReference) X(SetStencilTestEnable) X(SetStencilWriteMask) \
    X(SetVertexInputEXT) X(SetViewportWithCount) X(UpdateBuffer) X(SetScissor) X(SetViewport) X(SetLogicOpEXT)

void OpenHooks(VmaAllocator allocator) {
    auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
    real_device_proc = d.vkGetDeviceProcAddr;
#define HOOK(n) \
    if (d.vkCmd##n) { \
        using H = Hook<PFN_vkCmd##n, __COUNTER__>; \
        H::name = #n; d.vkCmd##n = H::Run; \
        hooks[Bare("vkCmd" #n)] = PFN_vkVoidFunction(H::Run); \
    }
    COMMANDS(HOOK)
    d.vkUpdateDescriptorSets = OnUpdateSets, hooks["vkUpdateDescriptorSets"] = PFN_vkVoidFunction(OnUpdateSets);
#define GONE(n) Gone<PFN_vkDestroy##n>::real = PFN_vkVoidFunction(d.vkDestroy##n), d.vkDestroy##n = Gone<PFN_vkDestroy##n>::Run, hooks["vkDestroy" #n] = PFN_vkVoidFunction(d.vkDestroy##n);
    GONE(ImageView) GONE(Buffer) GONE(Sampler)
    // Images and buffers go through VMA, which has its own list of the driver's functions.
    const auto vma = [&](auto real, auto mine) {
        auto *at = reinterpret_cast<PFN_vkVoidFunction *>(allocator);
        while (*at != PFN_vkVoidFunction(real)) ++at;
        *at = PFN_vkVoidFunction(mine);
    };
    Gone<PFN_vkDestroyImage>::real = PFN_vkVoidFunction(d.vkDestroyImage);
    vma(d.vkDestroyImage, Gone<PFN_vkDestroyImage>::Run);
    vma(PFN_vkDestroyBuffer(Gone<PFN_vkDestroyBuffer>::real), d.vkDestroyBuffer);
}

// ---- the game's memory ----

u64 guest, guest_bytes;
constexpr u64 Mega = 1u << 20;
constexpr u64 HoleAt = 50 * Mega, HoleEnd = 51 * Mega; // said to be unmapped
bool In(u64 at) { return at >= guest && at < guest + guest_bytes && !(at >= guest + HoleAt && at < guest + HoleEnd); }
u64 End(u64 at) { return at < guest + HoleAt ? guest + HoleAt : guest + guest_bytes; }
uint64_t MyClamp(uintptr_t at, uint64_t size) { return In(at) ? std::min<u64>(size, End(at) - at) : 0; }
int MyRegion(uintptr_t at, uintptr_t *start, uintptr_t *end, int *is) {
    if (at < guest || at >= guest + guest_bytes) return 0;
    *is = In(at);
    *start = at < guest + HoleAt ? guest : *is ? guest + HoleEnd : guest + HoleAt;
    *end = *is ? End(at) : guest + HoleEnd;
    return 1;
}
void MyProtect(uintptr_t, uint64_t, int, int) {}
void MyRead(uintptr_t at, void *to, uint64_t n) { std::memcpy(to, reinterpret_cast<const void *>(at), n); }
int MyWrite(uintptr_t, const void *, uint64_t) { return 1; } // the device has computed nothing
int MyMapped(uintptr_t at, uint64_t n) { return MyClamp(at, n) == n; }
/// The runtime's memory is the game's address space, which the two DLLs cannot both own.
template <typename F> void Instead(F *from, F *to) {
    u8 code[12] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0}; // mov rax, to; jmp rax
    std::memcpy(code + 2, &to, 8);
    DWORD old;
    VirtualProtect(reinterpret_cast<void *>(from), sizeof(code), PAGE_EXECUTE_READWRITE, &old);
    std::memcpy(reinterpret_cast<void *>(from), code, sizeof(code));
    VirtualProtect(reinterpret_cast<void *>(from), sizeof(code), old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(from), sizeof(code));
}

// ---- a made-up game ----

struct Rand {
    u64 x;
    u32 operator()() { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return u32(x >> 32); }
    u32 operator()(u32 n) { return (*this)() % n; }
    bool Once(u32 n) { return (*this)(n) == 0; }
};

// Where things are, from the start of the game's memory.
constexpr u64 TableAt = 0, IndirectAt = 1 * Mega, BufferAt = 2 * Mega, IndexAt = 34 * Mega, WrittenAt = 40 * Mega, TextureAt = 52 * Mega, TargetAt = 96 * Mega, MetaAt = 250 * Mega;

struct Color { AmdGpu::ColorBuffer regs; AmdGpu::CbDbExtent extent; u32 w, h; };
struct Depth { AmdGpu::DepthBuffer regs; AmdGpu::CbDbExtent extent; u32 w, h; };

AmdGpu::Image Texture(u64 at, u32 w, u32 h, u32 pitch, DataFormat d, NumberFormat n, TileMode tile, u32 levels = 1, AmdGpu::ImageType type = AmdGpu::ImageType::Color2D, u32 layers = 1) {
    AmdGpu::Image t{};
    t.base_address = at >> 8;
    t.data_format = u64(d), t.num_format = u64(n);
    t.width = w - 1, t.height = h - 1, t.pitch = pitch - 1;
    t.dst_sel_x = 4, t.dst_sel_y = 5, t.dst_sel_z = 6, t.dst_sel_w = 7;
    t.last_level = levels - 1;
    t.tiling_index = u64(tile);
    t.type = u64(type);
    t.depth = type == AmdGpu::ImageType::Cube ? layers / 6 - 1 : layers - 1;
    t.last_array = layers - 1;
    return t;
}

struct Shaders {
    std::unique_ptr<Program> program = std::make_unique<Program>();
    alignas(8) std::array<u32, 16> user{};
    Shader::Info &info = program->info;
};
struct Made {
    void *pipeline; // a GraphicsPipeline or ComputePipeline without its constructor
    std::vector<Shaders *> shaders;
    bool written;
};

struct World {
    Scheduler scheduler;
    Runtime runtime;
    AmdGpu::Liverpool *cp;
    std::unique_ptr<Rasterizer> r;
    std::vector<Color> colors;
    std::vector<Depth> depths;
    std::vector<AmdGpu::Image> textures, storage;
    std::vector<std::unique_ptr<Shaders>> shaders;
    std::vector<Made> draws, dispatches;
    vk::UniqueDescriptorSetLayout layout;
    u64 upload_checks = 0;
    // The draws a worker has prepared.
    std::deque<std::vector<u64>> kept;
    std::deque<PreparedDraw> prepared;

    explicit World(const Instance &i) : scheduler{i, true}, runtime{i, scheduler}, cp{static_cast<AmdGpu::Liverpool *>(std::calloc(1, sizeof(AmdGpu::Liverpool)))} {
        cp->gpu_tid = GetCurrentThreadId();
        cp->gpu_id = std::this_thread::get_id();
        cp->curr_qid = 0;
        cp->regs.SetDefaults();
        r = std::make_unique<Rasterizer>(i, scheduler, runtime, cp);
        const vk::DescriptorSetLayoutBinding one{.binding = 0, .descriptorType = vk::DescriptorType::eStorageBuffer, .descriptorCount = 1, .stageFlags = vk::ShaderStageFlagBits::eAll};
        layout = std::move(i.GetDevice().createDescriptorSetLayoutUnique({.bindingCount = 1, .pBindings = &one}).value);
        const auto &stream = r->buffer_cache.GetStreamBuffer();
        mapped.push_back({u64(VkBuffer(stream.Handle())), stream.mapped_data.data(), stream.mapped_data.size()});
        if (r->constant_ring) mapped.push_back({u64(VkBuffer(r->constant_ring->Handle())), r->constant_ring->Data(0), 1ull << 40});
    }

    template <typename T> T *Keep(const std::vector<T> &v) {
        auto &room = kept.emplace_back((v.size() * sizeof(T) + 15) / 8);
        std::memcpy(room.data(), v.data(), v.size() * sizeof(T));
        return reinterpret_cast<T *>(room.data());
    }

    void Places() {
        colors.clear(), depths.clear(), textures.clear(), storage.clear();
        u64 at = guest + TargetAt;
        const auto place = [&](u64 bytes) { const u64 a = at; at += Common::AlignUp(bytes, Mega); return a; };
        u32 meta = 0;
        const auto color = [&](u32 w, u32 h, DataFormat d, NumberFormat n, u32 bytes, bool tiled, u32 layers = 1) {
            Color c{};
            const u32 pitch = Common::AlignUp(w, 128u), rows = Common::AlignUp(h, 64u);
            const u64 a = place(u64(pitch) * rows * bytes * layers);
            c.regs.base_address = u32(a >> 8);
            c.regs.pitch.tile_max = pitch / 8 - 1;
            c.regs.slice.tile_max = pitch * rows / 64 - 1;
            c.regs.view.slice_max = layers - 1;
            c.regs.info.format = u32(d), c.regs.info.number_type = u32(n);
            const auto tile = tiled ? TileMode::Thin2DThin : TileMode::DisplayLinearAligned;
            c.regs.attrib.tile_mode_index = tile;
            if (meta % 3 == 0) c.regs.info.fast_clear = 1;
            c.regs.cmask_base_address = u32((guest + MetaAt + 0x10000 * meta++) >> 8);
            c.regs.clear_word0 = 0x3f800000, c.regs.clear_word1 = 0x12345678;
            c.extent.width = u16(w), c.extent.height = u16(h);
            c.w = w, c.h = h;
            colors.push_back(c);
            textures.push_back(Texture(a, w, h, pitch, d, n, tile, 1, layers > 1 ? AmdGpu::ImageType::Color2DArray : AmdGpu::ImageType::Color2D, layers));
        };
        const auto depth = [&](u32 w, u32 h, bool stencil, bool z16) {
            Depth z{};
            const u32 pitch = Common::AlignUp(w, 128u), rows = Common::AlignUp(h, 64u);
            const u64 a = place(u64(pitch) * rows * (z16 ? 2 : 4)), s = place(u64(pitch) * rows);
            z.regs.z_info.format = z16 ? AmdGpu::DepthBuffer::ZFormat::Z16 : AmdGpu::DepthBuffer::ZFormat::Z32Float;
            z.regs.z_info.tile_mode_index = u32(TileMode::Depth2DThin256);
            z.regs.z_info.tile_surface_enable = 1;
            z.regs.stencil_info.format = stencil ? AmdGpu::DepthBuffer::StencilFormat::Stencil8 : AmdGpu::DepthBuffer::StencilFormat::Invalid;
            z.regs.z_read_base = z.regs.z_write_base = u32(a >> 8);
            z.regs.stencil_read_base = z.regs.stencil_write_base = u32(s >> 8);
            z.regs.depth_size.pitch_tile_max = pitch / 8 - 1, z.regs.depth_size.height_tile_max = rows / 8 - 1;
            z.regs.depth_slice.tile_max = pitch * rows / 64 - 1;
            z.extent.width = u16(w), z.extent.height = u16(h);
            z.w = w, z.h = h;
            depths.push_back(z);
            textures.push_back(Texture(a, w, h, pitch, z16 ? DataFormat::Format16 : DataFormat::Format32, z16 ? NumberFormat::Unorm : NumberFormat::Float, TileMode::Depth2DThin256));
        };
        // As the game's: the scene, its G-buffer, halves, the picture that is shown.
        color(1920, 1080, DataFormat::Format16_16_16_16, NumberFormat::Float, 8, true);
        for (u32 i = 0; i < 5; ++i) color(1920, 1080, DataFormat::Format8_8_8_8, i & 1 ? NumberFormat::Srgb : NumberFormat::Unorm, 4, true);
        color(960, 540, DataFormat::Format16_16_16_16, NumberFormat::Float, 8, true);
        color(960, 540, DataFormat::Format8_8_8_8, NumberFormat::Unorm, 4, true);
        color(256, 256, DataFormat::Format32, NumberFormat::Float, 4, false);
        color(512, 512, DataFormat::Format8_8_8_8, NumberFormat::Unorm, 4, false, 3);
        color(1920, 1080, DataFormat::Format8_8_8_8, NumberFormat::Srgb, 4, false);
        FrameCapture::AddDisplayBuffer(colors.back().regs.Address());
        depth(1920, 1080, true, false);
        depth(1920, 1080, false, false);
        depth(960, 540, true, false);
        depth(1024, 1024, false, true);
        const size_t targets = textures.size();
        // Textures of the game's files: 64 of them, half a MiB for each.
        for (u32 i = 0; i < 64; ++i) {
            const u64 a = guest + TextureAt + i * Mega / 2;
            static const std::pair<DataFormat, NumberFormat> formats[] = {{DataFormat::FormatBc1, NumberFormat::Srgb}, {DataFormat::FormatBc3, NumberFormat::Unorm}, {DataFormat::FormatBc7, NumberFormat::Srgb},
                                                                           {DataFormat::FormatBc5, NumberFormat::Unorm}, {DataFormat::Format8_8_8_8, NumberFormat::Unorm}, {DataFormat::Format8, NumberFormat::Unorm},
                                                                           {DataFormat::Format16_16_16_16, NumberFormat::Float}};
            const auto [d, n] = formats[i % std::size(formats)];
            const u32 side = 64u << i % 3, levels = i % 4 ? std::bit_width(side) - 2 : 1;
            const auto tile = i % 5 == 4 ? TileMode::DisplayLinearAligned : i % 2 && i % 7 > 3 ? TileMode::Thin2DThin : TileMode::Thin1DThin;
            if (i % 11 == 10) textures.push_back(Texture(a, 64, 64, 64, DataFormat::FormatBc1, NumberFormat::Unorm, TileMode::Thin1DThin, 1, AmdGpu::ImageType::Cube, 6));
            else if (i % 11 == 9) textures.push_back(Texture(a, 64, 64, 64, d, n, TileMode::Thin1DThin, 1, AmdGpu::ImageType::Color2DArray, 4));
            else textures.push_back(Texture(a, side, side, side, d, n, tile, levels));
            if (i % 6 == 0) { auto t = textures.back(); t.min_lod = 0x100; t.base_level = t.last_level / 2; textures.push_back(t); }
            if (i % 9 == 0) { auto t = textures.back(); t.dst_sel_x = 6, t.dst_sel_z = 4; textures.push_back(t); }
        }
        // What does not lead anywhere.
        textures.push_back({});
        auto bad = textures[targets];
        bad.data_format = 0;
        textures.push_back(bad);
        bad = textures[targets], bad.base_address = 0;
        textures.push_back(bad);
        bad = textures[targets], bad.type = 0;
        textures.push_back(bad);
        bad = textures[targets], bad.data_format = 15;
        textures.push_back(bad);
        // What compute shaders write.
        storage = {textures[6], textures[7], textures[8]};
        storage.push_back(Texture(guest + TextureAt + 40 * Mega, 256, 256, 256, DataFormat::Format8_8_8_8, NumberFormat::Unorm, TileMode::Thin1DThin, 5));
        storage.push_back(Texture(guest + TextureAt + 41 * Mega, 128, 128, 128, DataFormat::Format32, NumberFormat::Float, TileMode::DisplayLinearAligned, 1));
        for (size_t i = 3; i < 5; ++i) textures.push_back(storage[i]);
    }

    bool plain = false; ///< Nothing that a draw complains about: a log line takes longer than the draw.
    AmdGpu::Buffer SomeBuffer(Rand &r, bool is_written) {
        AmdGpu::Buffer b{};
        b.dst_sel_x = 4, b.dst_sel_y = 5, b.dst_sel_z = 6, b.dst_sel_w = 7;
        b.data_format = u32(DataFormat::Format32_32_32_32), b.num_format = u32(NumberFormat::Float);
        if (is_written) {
            b.base_address = guest + WrittenAt + u64(r(64)) * 0x4000 + (r.Once(3) ? r(16) * 16 : 0);
            b.num_records = 16u << r(10);
        } else {
            b.base_address = guest + BufferAt + u64(r(2000)) * 0x1000 + r(64) * 16;
            b.num_records = r.Once(4) ? 0x4000 + r(0x8000) : 16 * (1 + r(256));
            if (r.Once(4)) b.stride = 16, b.num_records = 1 + r(1024);
            if (r.Once(8)) b.base_address = guest + WrittenAt + u64(r(64)) * 0x4000;
        }
        if (plain) return b;
        if (r.Once(25)) b.num_records = 0;
        else if (r.Once(30)) b.base_address = 0, b.num_records = 4096; // of the camera's size the original would read it
        else if (r.Once(30)) b.base_address = guest + HoleAt - r(8) * 256;
        else if (r.Once(60)) b.type = 1;
        else if (r.Once(10) && !is_written) b.num_records = 864, b.stride = 0; // the size of the camera's constants
        return b;
    }

    Shaders &NewShader(Rand &r, Shader::HwStage hw, SwStage sw, u32 room, bool compute) {
        auto &s = *shaders.emplace_back(std::make_unique<Shaders>());
        auto &i = s.info;
        i.pgm_hash = 0x1000 + shaders.size() * 77;
        i.hw_stage = hw, i.sw_stage = sw;
        i.pgm_base = guest + BufferAt;
        for (auto &w : s.user) w = r();
        i.user_data = s.user;
        for (u32 k = r(room + 1); k; --k) i.ud_mask.mask |= 1u << r(16);
        const u32 buffers = r.Once(8) ? 0 : r(compute ? 5 : 6), images = sw == SwStage::Vertex ? (r.Once(4) ? 1 : 0) : r.Once(6) ? 0 : r(compute ? 4 : 9), samplers = images ? 1 + r(4) : 0;
        u32 at = 16;
        const auto four = [&](auto &fetch, u32 n) {
            fetch.load_mask = u8((1u << n) - 1);
            for (u32 k = 0; k < fetch.N; ++k) fetch.offsets[k] = u16(at + k);
            at += n;
        };
        for (u32 k = 0; k < buffers; ++k) {
            Shader::BufferResource b{};
            four(b.sharp_fetch, 4);
            b.used_types = r.Once(2) ? Shader::IR::Type::F32 : Shader::IR::Type::U32;
            if (k == 0 && r.Once(3)) b.buffer_type = Shader::BufferType::Flatbuf;
            else if (r.Once(25)) b.buffer_type = Shader::BufferType::GdsBuffer;
            else if (r.Once(25)) b.buffer_type = r.Once(2) ? Shader::BufferType::BdaPagetable : Shader::BufferType::FaultBuffer;
            else if (compute && r.Once(25)) b.buffer_type = Shader::BufferType::SharedMemory, i.shared_memory_scratch_size = 0x1000;
            else {
                b.is_written = r.Once(compute ? 2 : 12);
                b.is_formatted = r.Once(3);
                if (r.Once(20)) b.post_op = Shader::SharpFetchPostOp::BitwiseOrDw1WithImm, b.post_op_dw1_mask = 0x00100000;
            }
            i.buffers.push_back(b);
        }
        for (u32 k = 0; k < images; ++k) {
            Shader::ImageResource m{};
            four(m.sharp_fetch, 8);
            m.is_written = compute && r.Once(3);
            m.is_atomic = m.is_written && r.Once(4);
            m.is_array = r.Once(6);
            m.is_depth = !m.is_written && r.Once(8);
            m.needs_native = r.Once(3);
            if (m.is_written && r.Once(3)) m.mip_fallback_mode = Shader::MipStorageFallbackMode::DynamicIndex;
            else if (m.is_written && r.Once(4)) m.mip_fallback_mode = Shader::MipStorageFallbackMode::ConstantIndex, m.constant_mip_index = u8(r(3));
            if (r.Once(20)) m.post_op = Shader::SharpFetchPostOp::ConvertCubeTo2DArray, m.is_array = true;
            i.has_storage_images |= m.is_written;
            i.images.push_back(m);
        }
        for (u32 k = 0; k < samplers; ++k) {
            Shader::SamplerResource m{};
            four(m.sharp_fetch, 4);
            m.is_depth = r.Once(8);
            if (r.Once(5)) m.post_op = Shader::SharpFetchPostOp(u32(Shader::SharpFetchPostOp::ForceRepeatXyzClamp) + r(3));
            else if (r.Once(8)) m.post_op = Shader::SharpFetchPostOp::DisableAnisoIfSingleLod, m.post_op_tsharp_dw3_off = 19;
            i.samplers.push_back(m);
        }
        i.uses_dma = r.Once(40);
        i.flattened_ud_buf.resize(at);
        for (auto &w : i.flattened_ud_buf) w = r();
        Feed(r, s, 1);
        return s;
    }

    /// Other resources for a draw: each slot with one chance in `some`.
    void Feed(Rand &r, Shaders &s, u32 some) {
        auto &i = s.info;
        u32 *flat = i.flattened_ud_buf.data();
        for (const auto &b : i.buffers)
            if (!b.IsSpecial() && r.Once(some)) {
                const auto v = SomeBuffer(r, b.is_written);
                std::memcpy(flat + b.sharp_fetch.offsets[0], &v, 16);
            }
        for (const auto &m : i.images)
            if (r.Once(some)) {
                auto t = m.is_written ? storage[r(u32(storage.size()))] : textures[plain || r.Once(3) ? r(15) : r(u32(textures.size()))];
                // A depth lookup into a color texture is what the game never does.
                if (m.is_depth) t = textures[11 + r(4)];
                if (m.is_written && m.mip_fallback_mode == Shader::MipStorageFallbackMode::ConstantIndex) t = storage[3];
                std::memcpy(flat + m.sharp_fetch.offsets[0], &t, 32);
            }
        for (const auto &m : i.samplers)
            if (r.Once(some)) {
                AmdGpu::Sampler v{};
                u64 raw[2] = {u64(r(3)) | u64(r(3)) << 3 | u64(r(3)) << 6 | u64(r(5)) << 9 | u64(r(8)) << 12, u64(r(2)) << 20 | u64(r(2)) << 22 | u64(r(3)) << 26};
                std::memcpy(&v, raw, 16);
                std::memcpy(flat + m.sharp_fetch.offsets[0], &v, 16);
            }
        if (r.Once(some)) for (u32 k = 0; k < 8; ++k) flat[k] = s.user[k] = r();
    }

    template <typename P> P *NewPipeline(const Instance &i, bool compute) {
        auto *p = static_cast<P *>(std::calloc(1, sizeof(P)));
        const void *refs[] = {&i, &scheduler, &r->pipeline_cache.desc_heap, &r->pipeline_cache.profile};
        std::memcpy(reinterpret_cast<u8 *>(p) + 8, refs, sizeof(refs));
        static u64 handle = 0x7000;
        const_cast<vk::Pipeline &>(p->pipeline.get()) = VkPipeline(++handle);
        const_cast<vk::PipelineLayout &>(p->pipeline_layout.get()) = VkPipelineLayout(++handle);
        const_cast<vk::DescriptorSetLayout &>(p->desc_layout.get()) = *layout;
        p->is_compute = compute;
        return p;
    }

    void Pipelines(Rand &r, const Instance &i, bool writes) {
        draws.clear(), dispatches.clear(), shaders.clear(); // the pipelines themselves stay: a few KiB
        u32 room;
        for (u32 n = 0; n < 24; ++n) {
            auto *p = NewPipeline<GraphicsPipeline>(i, false);
            Made m{p};
            auto &vs = NewShader(r, Shader::HwStage::Vertex, SwStage::Vertex, 8, false);
            p->stages[u32(SwStage::Vertex)] = &vs.info;
            m.shaders.push_back(&vs);
            room = 16 - vs.info.ud_mask.NumRegs();
            if (!r.Once(8)) {
                auto &fs = NewShader(r, Shader::HwStage::Fragment, SwStage::Fragment, room, false);
                p->stages[u32(SwStage::Fragment)] = &fs.info;
                m.shaders.push_back(&fs);
            }
            p->uses_push_descriptors = !r.Once(4);
            auto &key = *new (&p->key) GraphicsPipelineKey;
            static const u32 masks[] = {1, 1, 1, 1, 1, 0, 0, 3, 5, 31, 31, 63};
            key.mrt_mask = masks[r(std::size(masks))];
            key.num_color_attachments = u32(std::bit_width(key.mrt_mask));
            key.num_samples = 1, key.depth_samples = 1;
            key.color_samples.fill(1);
            for (auto &w : key.write_masks) w = vk::ColorComponentFlags{r.Once(4) ? r(16) : 15u};
            key.motion_vectors = std::popcount(key.mrt_mask) >= 5 && this->r->object_motion->Enabled() && r.Once(2);
            p->built.store(true);
            // Vertices: through a table that user data 8 and 9 point to, or straight from the user data.
            if (!r.Once(5)) {
                Shader::Gcn::FetchShaderData f;
                const u32 many = 1 + r(6);
                for (u32 k = 0; k < many; ++k) f.attributes.push_back({.semantic = u8(k), .dest_vgpr = u8(k * 4), .num_elements = 4, .sgpr_base = 8, .dword_offset = u8(k * 4), .instance_data = u8(r.Once(4) ? 1 + r(3) : 0), .inst_offset = u8(r.Once(9) ? 4 : 0)});
                if (r.Once(4)) f.vertex_offset_sgpr = 2;
                if (r.Once(4)) f.instance_offset_sgpr = 3;
                new (const_cast<std::optional<Shader::Gcn::FetchShaderData> *>(reinterpret_cast<const std::optional<Shader::Gcn::FetchShaderData> *>(&p->fetch_shader))) std::optional<Shader::Gcn::FetchShaderData>(std::move(f));
            }
            Look(r, m);
            for (const auto *s : m.shaders) for (const auto &b : s->info.buffers) m.written |= b.is_written;
            if (m.written && !writes) { for (auto *s : m.shaders) for (auto &b : s->info.buffers) b.is_written = false; m.written = false; for (auto *s : m.shaders) Feed(r, *s, 1); }
            draws.push_back(m);
        }
        for (u32 n = 0; n < 8; ++n) {
            auto *p = NewPipeline<ComputePipeline>(i, true);
            Made m{p};
            auto &cs = NewShader(r, Shader::HwStage::Compute, SwStage::Compute, 12, true);
            p->stages[u32(SwStage::Compute)] = &cs.info;
            p->uses_push_descriptors = !r.Once(3);
            m.shaders.push_back(&cs);
            dispatches.push_back(m);
        }
    }

    /// Points the vertex shader at one of the tables of vertex streams.
    void Look(Rand &r, Made &m) {
        const u64 at = r.Once(60) ? 0 : guest + TableAt + u64(r(256)) * 256;
        std::memcpy(&m.shaders[0]->user[8], &at, 8);
        std::memcpy(&m.shaders[0]->info.flattened_ud_buf[8], &at, 8);
    }
    void Tables(Rand &r) {
        for (u32 t = 0; t < 256; ++t) {
            // Streams of one object lie together; sometimes elsewhere.
            const u64 object = guest + BufferAt + u64(r(400)) * 0x8000;
            for (u32 k = 0; k < 8; ++k) {
                AmdGpu::Buffer b{};
                static const std::tuple<DataFormat, NumberFormat, u32> kinds[] = {{DataFormat::Format32_32_32, NumberFormat::Float, 12}, {DataFormat::Format8_8_8_8, NumberFormat::Unorm, 4},
                                                                                  {DataFormat::Format16_16, NumberFormat::Snorm, 4}, {DataFormat::Format32_32, NumberFormat::Float, 8}, {DataFormat::Format8_8_8_8, NumberFormat::Uint, 4}};
                const auto [d, n, size] = kinds[r(std::size(kinds))];
                const u32 stride = r.Once(3) ? 32 : size;
                b.base_address = (r.Once(6) ? guest + BufferAt + u64(r(3000)) * 0x1000 : object + k * (r.Once(2) ? 4 : 0x1000));
                b.stride = stride, b.num_records = 1 + r(600);
                b.data_format = u32(d), b.num_format = u32(n);
                b.dst_sel_x = 4, b.dst_sel_y = 5, b.dst_sel_z = 6, b.dst_sel_w = 7;
                if (r.Once(40)) b.base_address = 0;
                if (r.Once(40)) b.num_records = 0;
                if (r.Once(60)) b = {};
                std::memcpy(reinterpret_cast<u8 *>(guest + TableAt + t * 256 + k * 16), &b, 16);
            }
        }
        auto *args = reinterpret_cast<u32 *>(guest + IndirectAt);
        for (u32 k = 0; k < 0x4000; ++k) args[k] = r(9);
    }

    /// The registers that say into what is drawn.
    void Pass(Rand &r) {
        auto &g = cp->regs;
        const bool half = r.Once(4);
        for (u32 k = 0; k < 8; ++k) {
            const auto &c = colors[half ? 6 + r(2) : k == 0 ? (r.Once(3) ? 1 + r(5) : r.Once(9) ? 8 + r(3) : 0) : 1 + (k - 1) % 5];
            g.color_buffers[k] = c.regs;
            cp->last_cb_extent[k] = c.extent;
            if (k && r.Once(12)) g.color_buffers[k].base_address = 0;
        }
        if (r.Once(9) && g.color_buffers[0].Address() == colors[9].regs.Address()) { const u32 s = r(3); g.color_buffers[0].view.slice_start = s, g.color_buffers[0].view.slice_max = s; }
        const auto &z = depths[half ? 2 : r.Once(4) ? (r.Once(4) ? 3 : 1) : 0];
        g.depth_buffer = z.regs;
        cp->last_db_extent = z.extent;
        g.depth_control.depth_enable = !r.Once(5);
        g.depth_control.depth_write_enable = r.Once(2);
        g.depth_control.stencil_enable = z.regs.StencilValid() && r.Once(3);
        g.depth_render_control.depth_clear_enable = r.Once(15);
        g.depth_render_control.stencil_clear_enable = r.Once(20);
        g.depth_htile_data_base.address = u32((guest + MetaAt + 0x200000 + 0x10000 * (&z - depths.data())) >> 8);
        g.depth_clear = 1.f;
        g.color_control.mode = r.Once(20) ? AmdGpu::ColorControl::OperationMode::Disable : AmdGpu::ColorControl::OperationMode::Normal;
        g.color_target_mask.raw = r.Once(8) ? r() : ~0u;
        const float w = half ? 480.f : 960.f, h = half ? 270.f : 540.f;
        g.viewports[0] = {w, w, -h, h, 1, 0};
        g.viewport_control.xscale_enable = g.viewport_control.xoffset_enable = g.viewport_control.yscale_enable = g.viewport_control.yoffset_enable = 1;
        g.screen_scissor.bottom_right_x = g.window_scissor.bottom_right_x = g.generic_scissor.bottom_right_x = 1920;
        g.screen_scissor.bottom_right_y = g.window_scissor.bottom_right_y = g.generic_scissor.bottom_right_y = 1080;
        cp->pipe_dirty.reset = true;
        cp->pipe_dirty.blocks.set();
    }

    void Regs(Rand &r) {
        auto &g = cp->regs;
        g.primitive_type = r.Once(12) ? AmdGpu::PrimitiveType::RectList : AmdGpu::PrimitiveType::TriangleList;
        g.num_indices = r.Once(5) ? 3 + r(4) : 3 * (1 + r(700));
        *reinterpret_cast<u32 *>(&g.num_instances) = r.Once(6) ? r(20) : 1;
        g.index_offset = r.Once(5) ? r(100) : 0;
        g.index_buffer_type.index_type = r.Once(6) ? AmdGpu::IndexType::Index32 : AmdGpu::IndexType::Index16;
        const u64 at = r.Once(50) ? 0 : r.Once(60) ? guest + HoleAt - 512 : guest + IndexAt + u64(r(1000)) * 0x1000 + r(256) * 4;
        g.index_base_address.base_addr_lo = u32(at), g.index_base_address.base_addr_hi = u32(at >> 32);
        g.vgt_instance_step_rate_0 = 1 + r(3), g.vgt_instance_step_rate_1 = 1;
        g.blend_control[0].enable = r.Once(4);
        g.clipper_control.clip_disable = r.Once(9);
        if (r.Once(7)) g.viewports[0].xoffset += float(r(3));
        g.enable_primitive_restart = r.Once(5);
        g.primitive_restart_index = ~0u;
        cp->pipe_dirty.blocks.set();
    }

    const PreparedDraw *Prepare(Rand &r, const Made &m) {
        auto &d = prepared.emplace_back();
        const auto *p = static_cast<const GraphicsPipeline *>(m.pipeline);
        for (const auto *s : m.shaders) {
            const auto &info = s->info;
            std::vector<AmdGpu::Image> images;
            std::vector<u64> hashes;
            std::vector<AmdGpu::Sampler> samplers;
            std::vector<AmdGpu::Buffer> buffers;
            for (const auto &x : info.images) images.push_back(x.GetSharp(info)), hashes.push_back(ImageDescHash(images.back(), x));
            for (const auto &x : info.samplers) samplers.push_back(x.GetSharp(info));
            for (const auto &x : info.buffers) buffers.push_back(x.IsSpecial() ? AmdGpu::Buffer::Null() : x.GetSharp(info));
            auto &to = d.stages[d.num_stages++];
            to.program = s->program.get();
            to.image_sharps = Keep(images), to.image_hashes = Keep(hashes), to.sampler_sharps = Keep(samplers), to.buffer_sharps = Keep(buffers);
            to.num_images = u32(images.size()), to.num_samplers = u32(samplers.size()), to.num_buffers = u32(buffers.size());
        }
        if (!p->fetch_shader || r.Once(9)) return &d;
        std::vector<vk::VertexInputAttributeDescription2EXT> attributes;
        std::vector<vk::VertexInputBindingDescription2EXT> bindings;
        std::vector<AmdGpu::Buffer> buffers;
        std::vector<PreparedVertexInputs::Range> ranges, merged;
        std::vector<u8> index;
        const auto &regs = cp->regs;
        for (const auto &a : p->fetch_shader->attributes) {
            using I = Shader::Gcn::VertexAttribute::InstanceIdType;
            const auto rate = a.GetStepRate();
            const auto b = a.GetSharp(m.shaders[0]->info);
            attributes.push_back({.location = a.semantic, .binding = a.semantic, .format = LiverpoolToVK::VertexInputFormat(b), .offset = 0});
            bindings.push_back({.binding = a.semantic, .stride = LiverpoolToVK::VertexInputStride(b), .inputRate = rate == I::None ? vk::VertexInputRate::eVertex : vk::VertexInputRate::eInstance,
                                .divisor = rate == I::OverStepRate0 ? regs.vgt_instance_step_rate_0 : rate == I::OverStepRate1 ? regs.vgt_instance_step_rate_1 : 1u});
            buffers.push_back(b);
            if (b.base_address != 0 && b.GetSize() > 0) ranges.push_back({b.base_address, b.base_address + b.GetSize()});
        }
        std::ranges::sort(ranges, {}, &PreparedVertexInputs::Range::base);
        for (const auto &x : ranges)
            if (merged.empty() || merged.back().end < x.base) merged.push_back(x);
            else merged.back().end = std::max(merged.back().end, x.end);
        for (const auto &b : buffers)
            if (b.base_address != 0 && b.GetSize() > 0) index.push_back(u8(std::ranges::find_if(merged, [&](const auto &x) { return b.base_address >= x.base && b.base_address < x.end; }) - merged.begin()));
        if (r.Once(15)) buffers[0].num_records ^= 1; // the game has written since
        d.vertex = {Keep(attributes), Keep(bindings), Keep(buffers), Keep(index), Keep(ranges.empty() ? ranges : merged), u32(attributes.size()), u32(merged.size()), Hash(buffers.data(), buffers.size() * 16), true};
        return &d;
    }
};

/// BB_RASTERIZER_STACK=1: where a crash came from, as module+offset for llvm-symbolizer (the DLLs in out/quick have the names).
LONG CALLBACK OnCrash(EXCEPTION_POINTERS *e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    const auto *at = reinterpret_cast<const u64 *>(e->ContextRecord->Rsp);
    std::printf("crash at %llx, address %llx\n", (unsigned long long)e->ContextRecord->Rip, (unsigned long long)e->ExceptionRecord->ExceptionInformation[1]);
    const auto say = [](u64 v) {
        HMODULE m;
        char name[MAX_PATH];
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const char *>(v), &m) || !GetModuleFileNameA(m, name, MAX_PATH)) return;
        std::printf("  stack %s %llx\n", std::strrchr(name, '\\') + 1, (unsigned long long)(v - u64(m)));
    };
    say(e->ContextRecord->Rip);
    for (int i = 0; i < 200; ++i) say(at[i]);
    std::fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}

Instance *instance;
World *world;

void State(World &w, u32 step) {
    if (quiet) return;
    auto &r = *w.r;
    // How many of the sets were found is not said: two at the same place is up to the hash of the key, and Blood has its own.
    Say("after {}: memo {} {} sets {} barrier {} dirty {} bias {} scale {} {} started {} motion {} {:x} gbuffer {} loop {} jitter {} {} serial {}", step, r.begin_memo_hits, r.begin_memo_misses,
        r.texture_set_hits + r.texture_set_misses, r.needs_barrier, r.fault_process_pending, r.sampler_lod_bias, r.target_scale[0],
        r.target_scale[1], r.scene_started, r.motion_draw, r.motion_geometry, r.gbuffer_draw, r.attachment_feedback_loop, r.draw_jitter[0], r.draw_jitter[1], r.helper_serial);
    Say("  bound {} {} {} {} ids {} {} {} push {:x} images {}", r.bound_images.size(), r.bound_buffers.size(), r.image_infos.size(), r.buffer_infos.size(), r.cb_descs[0].first.index, r.cb_descs[1].first.index,
        r.db_desc.first.index, Hash(&r.push_data, sizeof(r.push_data)), r.texture_cache.RegistryGeneration());
}

/// Nothing of the game's memory is known to this side any more, and what the other side left guarded is not.
void Forget(World &w) {
    w.r->InvalidateMemory(guest, guest_bytes, true);
    DWORD old;
    VirtualProtect(reinterpret_cast<void *>(guest), HoleAt, PAGE_READWRITE, &old);
    VirtualProtect(reinterpret_cast<void *>(guest + HoleEnd), guest_bytes - HoleEnd, PAGE_READWRITE, &old);
}

void Settle(World &w) {
    w.r->DrainDrawPipe();
    w.scheduler.EndRendering();
    w.scheduler.Finish();
    w.scheduler.WaitHostCopies();
    std::scoped_lock lk{lock};
    for (auto &log : logs) {
        for (const auto &x : log.written) logs[1].text += fmt::format("constants {} {:x}\n", x.size, Hash(reinterpret_cast<const void *>(x.at), x.size));
        log.written.clear();
    }
}
} // namespace

/// The device: for Blood its handles and how to get its functions. `base` and `bytes`: the game's memory.
TEST const void *rasterizer_t_open(u64 base, u64 bytes) {
    static std::vector<void *> all;
    guest = base, guest_bytes = bytes;
    _putenv_s("BB_PIPELINE_CACHE", "0"); // nobody's pipelines
    Instead(&runtime_memory_clamp, &MyClamp);
    Instead(&runtime_memory_region, &MyRegion);
    Instead(&runtime_memory_gpu_protect, &MyProtect);
    Instead(&runtime_memory_read_backing, &MyRead);
    Instead(&runtime_memory_write_backing, &MyWrite);
    Instead(&runtime_memory_is_mapped, &MyMapped);
    if (std::getenv("BB_RASTERIZER_STACK")) AddVectoredExceptionHandler(1, OnCrash);
    instance = new Instance(-1, false);
    OpenHooks(instance->GetAllocator());
    all = {(void *)InstanceProc, VkInstance(instance->GetInstance()), VkPhysicalDevice(instance->GetPhysicalDevice()), VkDevice(instance->GetDevice()), instance->GetAllocator()};
    return all.data();
}
TEST void rasterizer_t_ready() {
    world = new World(*instance);
    world->r->MapMemory(guest, guest_bytes);
    world->Places();
    quiet = true;
    Settle(*world);
    quiet = false;
}
/// What was said since the last time.
TEST const char *rasterizer_t_said(u64 which) {
    std::scoped_lock lk{lock};
    shown = std::move(logs[which].text);
    logs[which].text.clear();
    if (const char *keep = std::getenv("BB_RASTERIZER_KEEP")) { // both sides' lines, to look at: a name for the files
        char module[MAX_PATH];
        HMODULE me;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const char *>(&rasterizer_t_said), &me);
        GetModuleFileNameA(me, module, MAX_PATH);
        if (auto *f = std::fopen(fmt::format("{}-{}-{}.txt", keep, std::strstr(module, "bbglue") ? "blood" : "cpp", which).c_str(), "ab")) std::fwrite(shown.data(), 1, shown.size(), f), std::fclose(f);
    }
    return shown.c_str();
}

/// A scene with its shaders, and `steps` draws and dispatches: `how` 0 at once, 1 through the pipe and waited for each
/// time, 2 through the pipe.
TEST u64 rasterizer_t_round(u64 seed, u64 steps, u64 how) {
    auto &w = *world;
    Rand r{(seed + 1) * 0x9e3779b97f4a7c15ull};
    Forget(w);
    auto *words = reinterpret_cast<u32 *>(guest);
    std::memset(words, 7, HoleAt);
    std::memset(words + HoleEnd / 4, 7, TextureAt - HoleEnd);
    for (u64 i = 0; i < TextureAt / 4; i += 16)
        if (const u32 x = r(); i < HoleAt / 4 || i >= HoleEnd / 4) words[i] = x;
    // Indices that name few vertices.
    auto *indices = reinterpret_cast<u16 *>(guest + IndexAt);
    for (u64 i = 0; i < 2 * Mega; ++i) indices[i] = u16(i * 7 % 500);
    w.Tables(r);
    static const u64 off[] = {0, 0, 0, BbToggle::TextureBindingMemo, BbToggle::RenderStateMemo, BbToggle::TextureSetMemo, BbToggle::PreparedResources, BbToggle::ConstantRing, BbToggle::TextureViewMemo,
                              BbToggle::UpdateImageFastPath, BbToggle::SceneAttachmentsOnly, BbToggle::IndirectDispatchCheck};
    *runtime_toggles() = runtime_disabled_optimizations = off[seed % std::size(off)];
    // The scene at a lower resolution, as an upscaler wants it, in two of five rounds.
    if (w.r->scene_targets) w.r->scene_targets->SetSize(seed % 5 < 3 ? SceneResolution::Size{} : SceneResolution::Size{1280, 720});
    w.Pipelines(r, *instance, how != 2);
    w.prepared.clear(), w.kept.clear();
    w.Pass(r);
    w.Regs(r);
    const GraphicsPipeline *last = nullptr;
    size_t chosen = 0;
    for (u32 step = 0; step < steps; ++step) {
        if (r.Once(9)) w.Pass(r);
        if (r.Once(3) || !last) chosen = r(u32(w.draws.size()));
        const u32 kind = r(100);
        // The CPU writes, now and then.
        if (r.Once(7)) {
            const u64 at = guest + BufferAt + u64(r(4000)) * 0x1000;
            if (how == 2) w.r->DrainDrawPipe();
            w.r->InvalidateMemory(at, 256, true);
            *reinterpret_cast<u32 *>(at) = r();
        }
        if (kind < 85) {
            auto &m = w.draws[chosen];
            const auto *p = static_cast<const GraphicsPipeline *>(m.pipeline);
            last = p;
            if (r.Once(2)) for (auto *s : m.shaders) w.Feed(r, *s, 5);
            if (r.Once(2)) w.Look(r, m);
            w.Regs(r);
            const bool indexed = !r.Once(4);
            const u32 first = r.Once(4) ? r(300) : 0;
            if (kind < 6) {
                const u32 many = 1 + r(8), stride = indexed ? 20 : 16;
                const Rasterizer::IndirectDraw i{guest + IndirectAt + r(1000) * 16, r.Once(3) ? guest + IndirectAt + 0x8000 + r(100) * 4 : 0, stride, many};
                how ? w.r->PostDraw(p, nullptr, indexed, 0, nullptr, &i) : w.r->DrawIndirectRecord(p, indexed, i);
            } else {
                const PreparedDraw *d = r.Once(2) ? w.Prepare(r, m) : nullptr;
                how ? w.r->PostDraw(p, d, indexed, first) : w.r->DrawRecord(p, d, indexed, first);
            }
        } else if (how != 2) {
            auto &m = w.dispatches[r(u32(w.dispatches.size()))];
            const auto *p = static_cast<const ComputePipeline *>(m.pipeline);
            if (r.Once(2)) w.Feed(r, *m.shaders[0], 3);
            auto &cs = w.cp->GetCsRegs();
            cs.dim_x = 1 + r(40), cs.dim_y = 1 + r(20), cs.dim_z = 1;
            cs.num_thread_x.full = cs.num_thread_y.full = 8, cs.num_thread_z.full = 1;
            cs.settings.lds_dwords = 1;
            if (kind < 90) {
                const u64 at = guest + IndirectAt + r(1000) * 16;
                const Rasterizer::IndirectDraw i{at, 0, 12, 1};
                how ? w.r->PostDraw(p, nullptr, false, 0, &cs, &i) : w.r->DispatchIndirectRecord(p, at, 12);
            } else {
                how ? w.r->PostDraw(p, nullptr, false, 0, &cs) : w.r->DispatchRecord(p);
            }
        }
        if (how == 1) w.r->DrainDrawPipe();
        if (how != 2) State(w, step);
    }
    w.r->DrainDrawPipe();
    State(w, u32(steps));
    Settle(w);
    *runtime_toggles() = runtime_disabled_optimizations = 0;
    return logs[0].named.size();
}

/// Nanoseconds for `n` draws of one kind, nothing said: 0 the same draw again, 1 other resources each time, 2 as 1 and
/// prepared by a worker, 3 another pass each time, 4 dispatches, 5 the first half of a draw for the recording thread.
TEST u64 rasterizer_t_time(u64 what, u64 n) {
    auto &w = *world;
    quiet = true;
    Rand r{77};
    Forget(w);
    w.Tables(r);
    *runtime_toggles() = runtime_disabled_optimizations = 0;
    w.plain = true;
    w.Pipelines(r, *instance, false);
    w.prepared.clear(), w.kept.clear();
    w.Pass(r);
    auto &g = w.cp->regs;
    g.color_control.mode = AmdGpu::ColorControl::OperationMode::Normal;
    g.color_target_mask.raw = ~0u;
    w.Regs(r);
    g.num_indices = 300;
    std::vector<Made *> some;
    for (auto &m : w.draws) {
        const auto *p = static_cast<const GraphicsPipeline *>(m.pipeline);
        bool plain = m.shaders.size() == 2 && p->key.mrt_mask == 1 && p->fetch_shader && p->uses_push_descriptors;
        for (const auto *s : m.shaders) plain &= !s->info.uses_dma;
        if (plain) some.push_back(&m);
    }
    if (some.empty()) return 0;
    // 64 draws, with what they need, made before the clock starts.
    struct Ready { Made *m; std::vector<std::vector<u32>> flat; std::array<u32, 16> user; const PreparedDraw *d; };
    std::vector<Ready> ready;
    for (u32 i = 0; i < 64; ++i) {
        auto &m = *some[what == 0 ? 0 : i / 4 % some.size()];
        if (what) { for (auto *s : m.shaders) w.Feed(r, *s, 2); w.Look(r, m); }
        Ready x{&m};
        for (auto *s : m.shaders) x.flat.push_back(s->info.flattened_ud_buf);
        x.user = m.shaders[0]->user;
        x.d = what == 2 || what == 5 ? w.Prepare(r, m) : nullptr;
        ready.push_back(std::move(x));
    }
    const auto run = [&](u64 count) {
        for (u64 i = 0; i < count; ++i) {
            if (what == 4) {
                w.r->DispatchRecord(static_cast<const ComputePipeline *>(w.dispatches[i & 7].pipeline));
                continue;
            }
            auto &x = ready[i & 63];
            if (what) {
                for (size_t k = 0; k < x.flat.size(); ++k) std::memcpy(x.m->shaders[k]->info.flattened_ud_buf.data(), x.flat[k].data(), x.flat[k].size() * 4);
                x.m->shaders[0]->user = x.user;
            }
            if (what == 3 && !(i & 7)) { const auto &c = w.colors[1 + (i >> 3) % 5]; g.color_buffers[0] = c.regs; w.cp->last_cb_extent[0] = c.extent; }
            const auto *p = static_cast<const GraphicsPipeline *>(x.m->pipeline);
            what == 5 ? w.r->PostDraw(p, x.d, true, 0) : w.r->DrawRecord(p, x.d, true, 0);
        }
    };
    auto &cs = w.cp->GetCsRegs();
    cs.dim_x = cs.dim_y = cs.dim_z = 1;
    run(256);
    Settle(w);
    std::chrono::steady_clock::duration took{};
    // In pieces, so that no draw waits for room in the ring that the constants go through.
    for (u64 done = 0; done < n; done += 256) {
        const auto start = std::chrono::steady_clock::now();
        run(256);
        took += std::chrono::steady_clock::now() - start;
        Settle(w);
    }
    w.plain = false;
    quiet = false;
    logs[1].text.clear();
    return u64(std::chrono::nanoseconds(took).count());
}
