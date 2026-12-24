// buffer_cache/buffer.cpp is gpu/buffer.blood now.
#include "port_gpu.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_instance.h"
namespace VideoCore {
BLOOD(void, gpu_buffer_new, (Buffer * self, VAddr address, u64 size, u32 type, const char *name, u64 name_size))
BLOOD(void, gpu_unique_buffer_free, (UniqueBuffer * self))
BLOOD(void, gpu_buffer_flush, (Buffer * self, u64 offset, u64 size))
BLOOD(void, gpu_buffer_invalidate, (Buffer * self, u64 offset, u64 size))
BLOOD(void, gpu_stream_open, (StreamBuffer * self, Vulkan::Scheduler *scheduler))
BLOOD(u64, gpu_stream_map, (StreamBuffer * self, u64 size, u64 alignment, u32 may_wait))
BLOOD(void, gpu_stream_commit, (StreamBuffer * self))
BLOOD(u64, gpu_stream_reserve, (StreamBuffer * self, u64 size, u64 alignment, u32 may_wait))
UniqueBuffer::UniqueBuffer(vk::Device device_, VmaAllocator allocator_) : device{device_}, allocator{allocator_} {}
UniqueBuffer::~UniqueBuffer() { Destroy(); }
void UniqueBuffer::Destroy() {
    if (buffer) gpu_unique_buffer_free(this); // moved from: nothing
}
Buffer::Buffer(const Vulkan::Instance &instance, VAddr address, u64 size, MemoryType type, std::string_view name)
    : buffer{instance.GetDevice(), instance.GetAllocator()} {
    gpu_buffer_new(this, address, size, u32(type), name.data(), name.size());
}
void Buffer::Flush(u64 offset, u64 size) { gpu_buffer_flush(this, offset, size); }
void Buffer::Invalidate(u64 offset, u64 size) { gpu_buffer_invalidate(this, offset, size); }
StreamBuffer::StreamBuffer(const Vulkan::Instance &instance, Vulkan::Scheduler &scheduler_, MemoryType type, u64 size)
    : Buffer{instance, 0, size, type}, scheduler{scheduler_} {
    gpu_stream_open(this, &scheduler_);
}
std::pair<u8 *, u64> StreamBuffer::Map(u64 size, u64 alignment, bool may_wait) {
    const u64 at = gpu_stream_map(this, size, alignment, may_wait);
    if (at == ~u64{0}) return {nullptr, 0};
    return {mapped_data.empty() ? nullptr : mapped_data.data() + at, at};
}
void StreamBuffer::Commit() { gpu_stream_commit(this); }
std::optional<u64> StreamBuffer::Reserve(u64 size, u64 alignment, bool may_wait) {
    const u64 at = gpu_stream_reserve(this, size, alignment, may_wait);
    return at == ~u64{0} ? std::nullopt : std::optional{at};
}
} // namespace VideoCore
