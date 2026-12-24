// The texture cache's functions in Blood for the C++ of the tests: gpu_tests/ref/textures_blood.cpp has it for classes
// without a graphics card, and host/quick.sh glue for the real ones.
#include "port_gpu.h"
#ifndef SIDE // textures_blood.cpp has a scheduler of its own
#include "video_core/renderer_vulkan/vk_scheduler.h"
#endif
#include "video_core/texture_cache/texture_cache.h"

namespace VideoCore {
BLOOD(void, gpu_textures_downloads, (TextureCache * cache))
BLOOD(void, gpu_textures_invalidate, (TextureCache * cache, u64 address, u64 size))
BLOOD(void, gpu_textures_invalidate_gpu, (TextureCache * cache, u64 address, u64 size))
BLOOD(void, gpu_textures_unmap, (TextureCache * cache, u64 address, u64 size))
BLOOD(u32, gpu_textures_find, (TextureCache * cache, TextureCache::ImageDesc *desc, u32 exact))
BLOOD(u32, gpu_textures_find_range, (TextureCache * cache, u64 address, u64 size, u32 valid))
BLOOD(ImageView *, gpu_textures_view, (TextureCache * cache, u32 id, const TextureCache::ImageDesc *desc, TextureCache::ViewMemo *memo, u32 refresh))
BLOOD(ImageView *, gpu_textures_color_target, (TextureCache * cache, u32 id, const TextureCache::ImageDesc *desc))
BLOOD(ImageView *, gpu_textures_depth_target, (TextureCache * cache, u32 id, const TextureCache::ImageDesc *desc))
BLOOD(void, gpu_textures_refresh, (TextureCache * cache, Image *image))
BLOOD(void, gpu_textures_track, (TextureCache * cache, u32 id))
BLOOD(void, gpu_textures_touch, (TextureCache * cache, const Image *image))
BLOOD(u64, gpu_textures_reclaim, (TextureCache * cache, u64 address, u64 size, u64 bytes))
BLOOD(VkSampler, gpu_textures_sampler, (TextureCache * cache, const AmdGpu::Sampler *sampler, u64 border, u32 depth, u32 bias))
BLOOD(void, gpu_textures_collect, (TextureCache * cache))
BLOOD(u64, gpu_textures_meta, (u32 what, u64 address))

void TextureCache::ProcessDownloadImages() { gpu_textures_downloads(this); }
void TextureCache::InvalidateMemory(VAddr addr, size_t size) { gpu_textures_invalidate(this, addr, size); }
void TextureCache::InvalidateMemoryFromGPU(VAddr address, size_t max_size) { gpu_textures_invalidate_gpu(this, address, max_size); }
void TextureCache::UnmapMemory(VAddr cpu_addr, size_t size) { gpu_textures_unmap(this, cpu_addr, size); }
ImageId TextureCache::FindImage(ImageDesc &desc, bool exact_fmt) { return gpu_textures_find(this, &desc, exact_fmt); }
ImageId TextureCache::FindImageFromRange(VAddr address, size_t size, bool ensure_valid) { return gpu_textures_find_range(this, address, size, ensure_valid); }
ImageView &TextureCache::FindTexture(ImageId image_id, const ImageDesc &desc, ViewMemo *memo, bool refresh) {
    return *gpu_textures_view(this, image_id.index, &desc, memo, refresh);
}
ImageView &TextureCache::FindRenderTarget(ImageId image_id, const ImageDesc &desc) { return *gpu_textures_color_target(this, image_id.index, &desc); }
ImageView &TextureCache::FindDepthTarget(ImageId image_id, const ImageDesc &desc) { return *gpu_textures_depth_target(this, image_id.index, &desc); }
void TextureCache::RefreshImage(Image &image) { gpu_textures_refresh(this, &image); }
void TextureCache::TrackImage(ImageId image_id) { gpu_textures_track(this, image_id.index); }
// Thousands of times a frame, and nearly always there is nothing to do.
void TextureCache::TouchImage(const Image &image) {
    if (image.lru_touched_tick != gc_tick) gpu_textures_touch(this, &image);
}
u64 TextureCache::ReclaimMemoryFor(VAddr addr, size_t size, u64 bytes) { return gpu_textures_reclaim(this, addr, size, bytes); }
void TextureCache::RunGarbageCollector() { gpu_textures_collect(this); }
vk::Sampler TextureCache::GetSampler(const AmdGpu::Sampler &sampler, AmdGpu::BorderColorBuffer border_color_base, const bool is_depth, float extra_lod_bias) {
    return gpu_textures_sampler(this, &sampler, std::bit_cast<u64>(border_color_base), is_depth, std::bit_cast<u32>(extra_lod_bias));
}
} // namespace VideoCore
