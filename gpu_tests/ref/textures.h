// The texture cache without a graphics card, for gpu_tests/textures.blood. This file is compiled twice: around the
// original's texture_cache.cpp (textures_original.cpp) and around the glue of the port (textures_blood.cpp). The
// class definitions are the real ones under other namespaces; every function the cache calls writes a line into a
// text instead, and both sides must write the same. SIDE(name) gives the names the tests look for.
//
// A step (tex_x_step) does one thing chosen by a random number that is the same for both sides.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <queue>
#include <ranges>
#include <set>
#include <shared_mutex>
#include <source_location>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>
#include <boost/icl/interval_map.hpp>
#include <boost/icl/interval_set.hpp>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <fmt/std.h>
#include <tsl/robin_map.h>
#include <xxhash.h>
#include "video_core/renderer_vulkan/vk_common.h"
#include <vk_mem_alloc.h>
#include "common/assert.h"
#include "common/logging/log.h"
#include "video_core/amdgpu/tiling.h"
#define REF extern "C" __declspec(dllexport)

// The time is a number that the steps move on.
static u64 tex_time;
namespace std::chrono {
struct tex_clock {
    using rep = steady_clock::rep; using period = steady_clock::period; using duration = steady_clock::duration;
    using time_point = chrono::time_point<tex_clock>;
    static constexpr bool is_steady = true;
    static time_point now() { return time_point{duration{rep(tex_time)}}; }
};
}
#define steady_clock tex_clock

// What the cache does to the rest, a line for each.
static std::string tex_lines;
template <class... Args> static void Say(fmt::format_string<Args...> text, Args &&...args) {
    fmt::format_to(std::back_inserter(tex_lines), text, std::forward<Args>(args)...);
    tex_lines += '\n';
}
namespace std {
static void tex_printf(const char *text, ...) {
    char line[4096];
    va_list args; va_start(args, text); vsnprintf(line, sizeof(line), text, args); va_end(args);
    tex_lines += "print "; tex_lines += line;
}
}
#define printf(...) tex_printf(__VA_ARGS__)
namespace Common::Log {
static bool TexShouldLog(Level) { return true; }
static void TexWrite(std::string_view name, Level level, const char *file, int line, const char *function, std::string &&text) {
    const char *base = std::strrchr(file, '/');
    Say("log {} {} {}:{} {}: {}", name, int(level), base ? base + 1 : file, line, function, text);
}
}
#define ShouldLog TexShouldLog
#define Write TexWrite
// A failed assertion ends the step, and the cache with it.
static void *tex_way_out[5];
[[noreturn]] static __attribute__((noinline)) void tex_stop() { __builtin_longjmp(tex_way_out, 1); }
#define assert_fail_impl tex_stop
#define unreachable_impl tex_stop
static std::uint64_t tex_toggles;
#define runtime_disabled_optimizations (tex_toggles)

#define private public
#define protected public
#define BbStats SIDE(BbStats)
#define BbOverlay SIDE(BbOverlay)
#define BbPrompts SIDE(BbPrompts)
#define BbProcessMemory SIDE(BbProcessMemory)
#define Core SIDE(Core)
#define VideoCore SIDE(VideoCore)
#define Vulkan SIDE(Vulkan)
#undef runtime_disabled_optimizations
#define runtime_disabled_optimizations SIDE(toggles)
#include "bbport_toggles.h"
extern "C" std::uint64_t runtime_disabled_optimizations = 0;
#include "bbport_overlay.h"
#include "bbport_process_memory.h"
#include "bbport_prompts.h"
#include "core/memory.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"
#include "video_core/texture_cache/tile_manager.h"
// These two are used as they are.
#include "video_core/texture_cache/host_compatibility.cpp"
#include "video_core/texture_cache/image_info.cpp"

using namespace VideoCore;

// ---- the rest of the graphics, as far as the cache sees it ----

struct Fake {
    alignas(64) u8 instance[sizeof(Vulkan::Instance)], scheduler[sizeof(Vulkan::Scheduler)], runtime[sizeof(Vulkan::Runtime)],
        buffers[sizeof(BufferCache)], tracker[sizeof(PageManager)];
};
static Fake *fake;
static u64 tex_uid, tex_sampler_handles, tex_usage, tex_budget_now;
static u32 tex_no_memory; ///< so many allocations fail from now on
static bool tex_front;
static bool tex_quiet; ///< for the measurements

static u64 Uid(const Image *image) { return image ? image->image_uid : 0; }

namespace Core {
u64 MemoryManager::ClampRangeSize(VAddr at, u64 size) { return (at >> 20) % 16 == 13 ? size / 2 : size; } // some is not mapped
bool MemoryManager::TryWriteBacking(void *at, const void *from, u64 size) { Say("write back {} {}", at, size); return true; }
}
namespace BbOverlay {
void SetVramUsage(u64 used, u64 limit, u64 pressure, u64 critical, u64 free) { Say("vram {} {} {} {} {}", used, limit, pressure, critical, free); }
void Warn(const std::string &headline, const std::string &detail, float share) { Say("warn {} / {} / {}", headline, detail, share); }
}
namespace BbPrompts {
void OnUpload(uintptr_t at, size_t size, uint32_t w, uint32_t h, uint32_t levels, uint32_t bits) { Say("prompt {:x} {} {} {} {} {}", at, size, w, h, levels, bits); }
}
namespace BbProcessMemory { Usage Get() { return {u64(7777) << 20, u64(5555) << 20}; } }

namespace Vulkan {
vk::Format LiverpoolToVK::DepthFormat(AmdGpu::DepthBuffer::ZFormat, AmdGpu::DepthBuffer::StencilFormat) { return {}; }
vk::Format LiverpoolToVK::SurfaceFormat(AmdGpu::DataFormat, AmdGpu::NumberFormat) { return {}; }
void Instance::GetDeviceMemoryStats(u64 &used, u64 &budget) const { used = tex_usage; budget = tex_budget_now; }
u64 Instance::GetDeviceMemoryUsage() const { return tex_usage; }
u64 Instance::GetDeviceMemoryBudgetNow() const { return tex_budget_now; }
void Scheduler::EndRendering() { Say("end rendering"); }
bool Scheduler::FrontUploads() const { return tex_front; }
void Scheduler::Finish(std::source_location) { Say("finish"); }
void Scheduler::WaitSubmitted(std::source_location) { Say("wait submitted"); }
StagingBufferRef StagingBufferPool::Request(u64 size, MemoryType type, u64 alignment, bool deferred) {
    Say("staging {} {} {} {}", size, int(type), alignment, deferred);
    return {reinterpret_cast<Buffer *>(0x5000), 0x340, size, reinterpret_cast<u8 *>(0x7000), type};
}
void StagingBufferPool::FreeDeferred(const StagingBufferRef &) { Say("free deferred"); }
static void SayCopies(const char *what, const Image *image, const Buffer *buffer, std::span<const vk::BufferImageCopy> copies) {
    if (tex_quiet) return;
    Say("{} {} {}", what, Uid(image), fmt::ptr(buffer));
    for (const auto &c : copies)
        Say("  {} {} {} aspect {} level {} layers {}+{} at {},{},{} size {}x{}x{}", c.bufferOffset, c.bufferRowLength, c.bufferImageHeight,
            u32(c.imageSubresource.aspectMask), c.imageSubresource.mipLevel, c.imageSubresource.baseArrayLayer, c.imageSubresource.layerCount,
            c.imageOffset.x, c.imageOffset.y, c.imageOffset.z, c.imageExtent.width, c.imageExtent.height, c.imageExtent.depth);
}
void Runtime::UploadImage(Image *to, const Buffer *from, std::span<const vk::BufferImageCopy> copies) {
    SayCopies("upload", to, from, copies);
    if (to->backing) to->backing->state.layout = vk::ImageLayout::eTransferDstOptimal;
    to->flags &= ~ImageFlagBits::Dirty;
}
void Runtime::UploadImageFront(Image *to, const Buffer *from, std::span<const vk::BufferImageCopy> copies) {
    SayCopies("upload in front", to, from, copies);
    to->backing->state.layout = vk::ImageLayout::eTransferDstOptimal;
    to->flags &= ~ImageFlagBits::Dirty;
}
void Runtime::DownloadImage(Image *from, const Buffer *to, std::span<const vk::BufferImageCopy> copies) { SayCopies("download", from, to, copies); }
void Runtime::CopyImage(Image *from, Image *to) { Say("copy image {} {}", Uid(from), Uid(to)); }
void Runtime::CopyMip(Image *from, Image *to, u32 mip, u32 slice) { Say("copy mip {} {} {} {}", Uid(from), Uid(to), mip, slice); }
void Runtime::CopyColorAndDepth(Image *from, Image *to) { Say("copy color and depth {} {}", Uid(from), Uid(to)); }
}

namespace VideoCore {
void Buffer::Invalidate(u64 offset, u64 size) { Say("invalidate {} {}", offset, size); }
bool BufferCache::IsRegionGpuModified(VAddr at, size_t size) { Say("gpu modified? {:x} {}", at, size); return (at >> 16) % 3 == 0; }
std::pair<const Buffer *, u64> BufferCache::ObtainBufferForImage(VAddr at, u32 size) {
    if (!tex_quiet) Say("obtain {:x} {}", at, size);
    return {reinterpret_cast<const Buffer *>(0x1000), at & 0xffff0};
}
template <bool track> void PageManager::UpdatePageWatchers(VAddr at, u64 size) const { if (!tex_quiet) Say("{} {:x} {}", track ? "watch" : "forget", at, size); }
template void PageManager::UpdatePageWatchers<true>(VAddr, u64) const;
template void PageManager::UpdatePageWatchers<false>(VAddr, u64) const;
BlitHelper::BlitHelper(const Instance &i, Scheduler &s) : instance{i}, scheduler{s} {}
BlitHelper::~BlitHelper() = default;
TileManager::TileManager(const Instance &i, Scheduler &s, Runtime &r, StreamBuffer &b) : instance{i}, scheduler{s}, runtime{r}, stream_buffer{b} {}
TileManager::~TileManager() = default;
std::pair<const Buffer *, u64> TileManager::DetileImage(const Buffer *from, u64 offset, const ImageInfo &info, bool front) {
    if (!tex_quiet) Say("detile {} {} {:x} {}", fmt::ptr(from), offset, info.guest_address, front);
    return {info.props.is_tiled ? reinterpret_cast<const Buffer *>(0x2000) : from, info.props.is_tiled ? 0x120 : offset};
}
UniqueImage::~UniqueImage() = default;
Image::Image(const Instance &, Runtime &r, Common::SlotVector<ImageView> &views, const ImageInfo &wanted) : info{wanted}, runtime{&r}, slot_image_views{&views} {
    image_uid = ++tex_uid;
    guest_begin = info.guest_address;
    guest_end = info.guest_address + info.guest_size;
    mip_hashes.resize(info.resources.levels);
    if (info.props.is_depth) aspect_mask = vk::ImageAspectFlagBits::eDepth;
    if (info.props.has_stencil) aspect_mask |= vk::ImageAspectFlagBits::eStencil;
    Say("new image {} {:x} {} {}", image_uid, info.guest_address, info.guest_size, vk::to_string(info.pixel_format));
    if (info.pixel_format == vk::Format::eUndefined) return;
    backing = &backing_images.emplace_back();
    backing->num_samples = info.num_samples;
    backing->image.size_bytes = info.guest_size * 9ull / 8;
    allocation_failed = tex_no_memory != 0;
    if (tex_no_memory) --tex_no_memory;
}
bool Image::RetryAllocation() {
    Say("retry {}", image_uid);
    if (tex_no_memory) { --tex_no_memory; return false; }
    allocation_failed = false;
    return true;
}
Image::~Image() { if (image_uid) Say("end of image {}", image_uid); }
// image.cpp's, with a line for the change of samples.
ImageView &Image::FindView(const ImageViewInfo &view_info, bool ensure_guest_samples) {
    if (ensure_guest_samples && backing->num_samples > 1 != info.num_samples > 1) {
        Say("samples of {}: {}", image_uid, info.num_samples);
        auto &other = backing_images.size() == 1 ? backing_images.emplace_back() : backing == &backing_images[0] ? backing_images[1] : backing_images[0];
        other.num_samples = info.num_samples;
        backing = &other;
    }
    const auto &view_infos = backing->image_view_infos;
    if (backing->last_view < view_infos.size() && view_infos[backing->last_view] == view_info)
        return (*slot_image_views)[backing->image_view_ids[backing->last_view]];
    const auto it = std::ranges::find(view_infos, view_info);
    if (it != view_infos.end()) {
        backing->last_view = static_cast<u32>(std::distance(view_infos.begin(), it));
        return (*slot_image_views)[backing->image_view_ids[backing->last_view]];
    }
    const auto view_id = slot_image_views->insert(runtime->GetInstance(), view_info, *this);
    backing->image_view_infos.emplace_back(view_info);
    backing->image_view_ids.emplace_back(view_id);
    return (*slot_image_views)[view_id];
}
ImageView::ImageView(const Instance &, const ImageViewInfo &wanted, const Image &image) : info{wanted} {
    Say("new view of {}: {} {} {}+{} {}+{} {} {}", image.image_uid, u64(info.type), vk::to_string(info.format), info.range.base.level, info.range.extent.levels,
        info.range.base.layer, info.range.extent.layers, info.min_lod, info.is_storage);
}
ImageView::~ImageView() = default;
Sampler::Sampler(const Instance &, const AmdGpu::Sampler &sampler, const AmdGpu::BorderColorBuffer border, bool depth, float bias) {
    handle = vk::UniqueSampler{vk::Sampler{reinterpret_cast<VkSampler>(++tex_sampler_handles * 16)}};
    Say("new sampler {}: {:x} {:x} {} {}", tex_sampler_handles, u64(sampler.raw0), u64(border.base_addr), depth, bias);
}
Sampler::~Sampler() { if (const auto dead = handle.release()) Say("end of sampler {}", reinterpret_cast<u64>(VkSampler(dead)) / 16); }
}
#undef LOG_GENERIC
#define LOG_GENERIC(name, level, text, ...) Common::Log::TexWrite(name, level, __FILE__, __LINE__, __func__, fmt::format(text __VA_OPT__(, ) __VA_ARGS__))

// The memory of the "game": 32 MiB, given by the test.
static constexpr u64 TEX_ROOM = 32 << 20;
static u64 tex_room;
