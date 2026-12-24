// texture_cache/image.cpp, image_info.cpp, image_view.cpp, sampler.cpp, host_compatibility.cpp and tile_manager.cpp
// are gpu/image*.blood and gpu/tile_manager.blood now. Here: their functions for the tests' C++.
#include "common/assert.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/videoout/buffer.h"
#include "port_gpu.h"
#include "shader_recompiler/resource.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/blit_helper.h"
#include "video_core/texture_cache/host_compatibility.h"
#include "video_core/texture_cache/image.h"
#include "video_core/texture_cache/sampler.h"
#include "video_core/texture_cache/tile_manager.h"

BLOOD(void, gpu_image_info_shown, (void *info, const void *group, u64 address))
BLOOD(void, gpu_image_info_color, (void *info, const void *cb, u32 hint, u32 neo))
BLOOD(void, gpu_image_info_depth, (void *info, const void *db, u32 layers, u64 htile, u32 hint, u32 write))
BLOOD(void, gpu_image_info_texture, (void *info, const void *sharp, u32 used, u32 neo))
BLOOD(void, gpu_image_update_size, (void *info))
BLOOD(u32, gpu_image_compare, (u32 what, u64 a, u64 b, u32 mip))
BLOOD(void, gpu_image_view_texture, (void *view, const void *sharp, u32 used))
BLOOD(void, gpu_image_view_color, (void *view, const void *cb))
BLOOD(void, gpu_image_view_depth, (void *view, const void *db, u32 slices, u32 written))
BLOOD(void, gpu_image_view_new, (void *at, const void *instance, const void *view, const void *image))
BLOOD(void, gpu_image_view_free, (void *at))
BLOOD(VkSampler, gpu_image_sampler, (const void *sharp, u64 borders, u32 compare, float extra_bias, const void *can))
BLOOD(void, gpu_image_new, (void *image, const void *instance, void *runtime, void *views, const void *info))
BLOOD(u32, gpu_image_retry, (void *image))
BLOOD(u32, gpu_image_find_view, (void *image, const void *view, u32 own_samples))
BLOOD(void, gpu_image_barriers, (void *image, void *barriers, u32 layout, u64 access, u64 stage, const void *range))
BLOOD(void, gpu_tile_open, (void *out))
BLOOD(void, gpu_tile_close, ())
BLOOD(void, gpu_tile_detile, (void *manager, VkBuffer from, u64 offset, const void *info, u32 front, u64 *out))
BLOOD(void, gpu_tile_tile, (void *manager, void *image, void *copies, u64 n, const void *to, VkBuffer handle, u64 offset))

namespace Libraries::Kernel { s32 PS4_SYSV_ABI sceKernelIsNeoMode() { return 0; } }

namespace VideoCore {
using namespace Vulkan;

static u32 Neo() { return Libraries::Kernel::sceKernelIsNeoMode() != 0; }
static u32 Used(const Shader::ImageResource &d) { return u32(d.is_depth) | u32(d.is_array) << 1 | u32(d.is_written) << 2; }

ImageInfo::ImageInfo(const Libraries::VideoOut::BufferAttributeGroup &group, VAddr cpu_address) noexcept {
    gpu_image_info_shown(this, &group, cpu_address);
}
ImageInfo::ImageInfo(const AmdGpu::ColorBuffer &buffer, AmdGpu::CbDbExtent hint) noexcept {
    gpu_image_info_color(this, &buffer, hint.raw, Neo());
}
ImageInfo::ImageInfo(const AmdGpu::DepthBuffer &buffer, u32 num_slices, VAddr htile_address, AmdGpu::CbDbExtent hint,
                     bool write_buffer) noexcept {
    gpu_image_info_depth(this, &buffer, num_slices, htile_address, hint.raw, write_buffer);
}
ImageInfo::ImageInfo(const AmdGpu::Image &image, const Shader::ImageResource &desc) noexcept {
    gpu_image_info_texture(this, &image, Used(desc), Neo());
}
void ImageInfo::UpdateSize() { gpu_image_update_size(this); }
bool ImageInfo::IsCompatible(const ImageInfo &info) const { return gpu_image_compare(0, u64(this), u64(&info), 0); }
s32 ImageInfo::MipOf(const ImageInfo &info) const { return s32(gpu_image_compare(1, u64(this), u64(&info), 0)); }
s32 ImageInfo::SliceOf(const ImageInfo &info, s32 mip) const { return s32(gpu_image_compare(2, u64(this), u64(&info), u32(mip))); }
bool IsVulkanFormatCompatible(vk::Format base, vk::Format view) { return base == view || gpu_image_compare(3, u64(base), u64(view), 0); }

ImageViewInfo::ImageViewInfo(const AmdGpu::Image &image, const Shader::ImageResource &desc) noexcept
    : is_storage{desc.is_written} {
    gpu_image_view_texture(this, &image, Used(desc));
}
ImageViewInfo::ImageViewInfo(const AmdGpu::ColorBuffer &col_buffer) noexcept { gpu_image_view_color(this, &col_buffer); }
ImageViewInfo::ImageViewInfo(const AmdGpu::DepthBuffer &depth_buffer, AmdGpu::DepthView view, AmdGpu::DepthControl ctl) {
    gpu_image_view_depth(this, &depth_buffer, std::bit_cast<u32>(view), ctl.depth_write_enable);
}

template <typename T, typename Raw>
static auto Own(const Instance &instance, Raw raw) {
    return vk::UniqueHandle<T, vk::detail::DispatchLoaderDynamic>(
        T{raw}, vk::detail::ObjectDestroy<vk::Device, vk::detail::DispatchLoaderDynamic>(instance.GetDevice()));
}

ImageView::ImageView(const Instance &instance, const ImageViewInfo &info_, const Image &image) {
    gpu_image_view_new(this, &instance, &info_, &image);
}
ImageView::~ImageView() { gpu_image_view_free(this); }

Sampler::Sampler(const Instance &instance, const AmdGpu::Sampler &sampler, const AmdGpu::BorderColorBuffer borders,
                 bool is_depth, float extra_lod_bias) {
    const struct { u32 anisotropy, custom_border; float max_anisotropy, max_lod_bias; } can{
        instance.IsAnisotropicFilteringSupported(), instance.IsCustomBorderColorSupported(),
        instance.MaxSamplerAnisotropy(), instance.MaxSamplerLodBias()};
    handle = Own<vk::Sampler>(instance, gpu_image_sampler(&sampler, std::bit_cast<u64>(borders), is_depth, extra_lod_bias, &can));
}
Sampler::~Sampler() = default;

Image::Image(const Instance &instance, Runtime &runtime_, Common::SlotVector<ImageView> &slot_image_views_, const ImageInfo &info_) {
    gpu_image_new(this, &instance, &runtime_, &slot_image_views_, &info_);
}
Image::~Image() = default;
bool Image::RetryAllocation() { return gpu_image_retry(this); }

ImageView &Image::FindView(const ImageViewInfo &view, bool ensure_guest_samples) {
    return (*slot_image_views)[ImageViewId{gpu_image_find_view(this, &view, ensure_guest_samples)}];
}
// Mostly without any work, which costs less than the way into Blood.
void Image::GetBarriers(Barriers &barriers, vk::ImageLayout layout, vk::AccessFlags2 access, vk::PipelineStageFlags2 stage,
                        std::optional<SubresourceRange> range) {
    using enum vk::AccessFlagBits2;
    const auto &s = backing->state;
    if (s.layout == layout && s.access_mask == access && !(access & (eTransferWrite | eShaderWrite | eMemoryWrite)) &&
        backing->subresource_states.empty() && (!range || range->base == SubresourceBase{} && range->extent == info.resources))
        return;
    gpu_image_barriers(this, &barriers, u32(layout), u64(VkAccessFlags2(access)), u64(VkPipelineStageFlags2(stage)), range ? &*range : nullptr);
}

// The pipelines are Blood's; `tiling_pipelines` stays empty.
TileManager::TileManager(const Instance &instance_, Scheduler &scheduler_, Runtime &runtime_, StreamBuffer &stream_buffer_)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_}, stream_buffer{stream_buffer_} {
    struct { VkDescriptorSetLayout sets; VkPipelineLayout layout; } made{};
    gpu_tile_open(&made);
    desc_layout = Own<vk::DescriptorSetLayout>(instance, made.sets);
    pl_layout = Own<vk::PipelineLayout>(instance, made.layout);
}
TileManager::~TileManager() { gpu_tile_close(); }
std::pair<const Buffer *, u64> TileManager::DetileImage(const Buffer *in_buffer, u64 in_offset, const ImageInfo &info, bool front) {
    if (!info.props.is_tiled) return {in_buffer, in_offset};
    u64 out[2];
    gpu_tile_detile(this, in_buffer->Handle(), in_offset, &info, front, out);
    return {reinterpret_cast<const Buffer *>(out[0]), out[1]};
}
void TileManager::TileImage(Image &image, std::span<vk::BufferImageCopy> copies, const Buffer *to, u64 offset) {
    gpu_tile_tile(this, &image, copies.data(), copies.size(), to, to->Handle(), offset);
}
} // namespace VideoCore
