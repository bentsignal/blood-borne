// renderer_vulkan/vk_staging_buffer_pool.cpp is gpu/staging.blood now.
#include "port_gpu.h"
#include "video_core/renderer_vulkan/vk_staging_buffer_pool.h"
namespace Vulkan {
BLOOD(void, gpu_staging_new, (StagingBufferPool * self))
BLOOD(void, gpu_staging_free, (StagingBufferPool * self))
BLOOD(void, gpu_staging_request, (StagingBufferPool * self, StagingBufferRef *out, u64 size, u32 type, u64 alignment, u32 deferred))
BLOOD(void, gpu_staging_give_back, (StagingBufferPool * self, const VideoCore::Buffer *buffer, u32 type))
BLOOD(void, gpu_staging_tick, (StagingBufferPool * self))
// Blood fills the vectors; `frame_marks` stays empty and `vram_idle` holds the address of what is there for it.
StagingBufferPool::StagingBufferPool(const Instance &instance_, Scheduler &scheduler_) : instance{instance_}, scheduler{scheduler_} { gpu_staging_new(this); }
StagingBufferPool::~StagingBufferPool() { gpu_staging_free(this); }
StagingBufferRef StagingBufferPool::Request(u64 size, VideoCore::MemoryType type, u64 alignment, bool deferred) {
    StagingBufferRef ref;
    gpu_staging_request(this, &ref, size, u32(type), alignment, deferred);
    return ref;
}
void StagingBufferPool::FreeDeferred(const StagingBufferRef &ref) { gpu_staging_give_back(this, ref.buffer, u32(ref.type)); }
void StagingBufferPool::TickFrame() { gpu_staging_tick(this); }
} // namespace Vulkan
