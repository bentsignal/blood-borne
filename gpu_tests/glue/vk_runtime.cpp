// renderer_vulkan/vk_runtime.cpp and texture_cache/blit_helper.cpp are gpu/vk_runtime.blood and gpu/blit_helper.blood
// now. Here: their functions for the C++ that calls them.
#include <fmt/format.h>
#include "port_gpu.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/blit_helper.h"
#include "video_core/texture_cache/image.h"

namespace Vulkan {
BLOOD(void, gpu_runtime_new, (Runtime * self, const Instance *instance, Scheduler *scheduler))
BLOOD(u32, gpu_runtime_is_accessed, (void *self, const void *buffer, u64 offset, u64 size, u32 written))
BLOOD(void, gpu_runtime_access, (void *self, const void *buffer, u64 offset, u64 size, u64 stage, u64 access))
BLOOD(void, gpu_runtime_flush_barriers, (void *self))
BLOOD(void, gpu_runtime_copy_buffer, (void *self, const void *src, const void *dst, const void *copies, u64 n))
BLOOD(void, gpu_runtime_fill_buffer, (void *self, const void *dst, u64 offset, u64 size, u32 value))
BLOOD(void, gpu_runtime_buffer_image, (u32 how, void *self, void *image, const void *buffer, const void *copies, u64 n))
BLOOD(void, gpu_runtime_copy_image, (u32 how, void *self, void *src, void *dst, u64 a, u64 b))
BLOOD(void, gpu_runtime_clear, (void *self, void *dst, const void *range, const void *color))
BLOOD(void, gpu_runtime_set_samples, (void *self, void *image, u32 samples, u32 copy))
BLOOD(void, gpu_blit_open, (void *self))
BLOOD(void, gpu_blit_close, (void *self))

using VideoCore::Buffer;
using VideoCore::Image;
using VideoCore::SubresourceRange;

extern "C" void RuntimeMake(Runtime *self, const Instance &instance, Scheduler &scheduler) asm("_ZN6Vulkan7RuntimeC1ERKNS_8InstanceERNS_9SchedulerE");
extern "C" void RuntimeMake(Runtime *self, const Instance &instance, Scheduler &scheduler) { gpu_runtime_new(self, &instance, &scheduler); }
void Runtime::TickFrame() { staging_pool.TickFrame(); }
void Runtime::CopyBuffer(const Buffer *src, const Buffer *dst, std::span<const vk::BufferCopy> copies) {
    gpu_runtime_copy_buffer(this, src, dst, copies.data(), copies.size());
}
void Runtime::FillBuffer(const Buffer *dst, u64 offset, u64 size, u32 value) { gpu_runtime_fill_buffer(this, dst, offset, size, value); }
// Runs for every image of every draw and mostly has nothing to do: GetBarriers knows that without a call into Blood.
bool Runtime::Transit(Image *image, vk::ImageLayout layout, vk::PipelineStageFlags2 stage, vk::AccessFlags2 access, std::optional<SubresourceRange> range) {
    BeforeImageAccess();
    if (scene_targets) scene_targets->NativeAccess(*image, access);
    const size_t n = image_barriers.size();
    image->GetBarriers(image_barriers, layout, access, stage, range);
    return image_barriers.size() != n;
}
void Runtime::UploadImage(Image *dst, const Buffer *src, std::span<const vk::BufferImageCopy> copies) {
    gpu_runtime_buffer_image(0, this, dst, src, copies.data(), copies.size());
}
void Runtime::UploadImageFront(Image *dst, const Buffer *src, std::span<const vk::BufferImageCopy> copies) {
    gpu_runtime_buffer_image(1, this, dst, src, copies.data(), copies.size());
}
void Runtime::DownloadImage(Image *src, const Buffer *dst, std::span<const vk::BufferImageCopy> copies) {
    gpu_runtime_buffer_image(2, this, src, dst, copies.data(), copies.size());
}
void Runtime::CopyImage(Image *src, Image *dst) { gpu_runtime_copy_image(0, this, src, dst, 0, 0); }
void Runtime::CopyImageWithBuffer(Image *src, Image *dst, const Buffer *buffer, u64 offset) { gpu_runtime_copy_image(1, this, src, dst, u64(buffer), offset); }
void Runtime::CopyMip(Image *src, Image *dst, u32 mip, u32 slice) { gpu_runtime_copy_image(2, this, src, dst, mip, slice); }
void Runtime::CopyColorAndDepth(Image *src, Image *dst) { gpu_runtime_copy_image(3, this, src, dst, 0, 0); }
void Runtime::CopyDepthStencil(Image *src, Image *dst, const SubresourceRange &range) { gpu_runtime_copy_image(4, this, src, dst, u64(&range), 0); }
void Runtime::ResolveImage(Image *src, Image *dst, const SubresourceRange &from, const SubresourceRange &to) {
    gpu_runtime_copy_image(5, this, src, dst, u64(&from), u64(&to));
}
void Runtime::ClearImage(Image *dst, const SubresourceRange &range, const vk::ClearValue &value) { gpu_runtime_clear(this, dst, &range, &value.color); }
void Runtime::SetBackingSamples(Image *image, u32 num_samples, bool copy_backing) {
    BeforeImageAccess();
    if (image->backing && image->backing->num_samples != num_samples) gpu_runtime_set_samples(this, image, num_samples, copy_backing);
}
void Runtime::AccessBuffer(const Buffer *buffer, u64 offset, u64 size, vk::PipelineStageFlags2 stage, vk::AccessFlags2 access) {
    gpu_runtime_access(this, buffer, offset, size, VkPipelineStageFlags2(stage), VkAccessFlags2(access));
}
bool Runtime::IsBufferAccessed(const Buffer *buffer, u64 offset, u64 size, bool check_read_access) {
    return gpu_runtime_is_accessed(this, buffer, offset, size, check_read_access);
}
void Runtime::FlushBarriers() { gpu_runtime_flush_barriers(this); }
} // namespace Vulkan

namespace VideoCore {
// Only the runtime uses its copies.
BlitHelper::BlitHelper(const Vulkan::Instance &instance_, Vulkan::Scheduler &scheduler_) : instance{instance_}, scheduler{scheduler_} { Vulkan::gpu_blit_open(this); }
BlitHelper::~BlitHelper() { Vulkan::gpu_blit_close(this); }
} // namespace VideoCore
