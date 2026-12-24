// renderer_vulkan/vk_resource_pool.cpp is gpu/resource_pool.blood now.
#include "port_gpu.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_resource_pool.h"
namespace Vulkan {
static_assert(sizeof(vk::UniqueCommandPool) == 32); // the handle is its last 8 bytes
BLOOD(void, gpu_command_pool_new, (CommandPool * self, Semaphore *semaphore, u32 family))
BLOOD(void, gpu_command_pool_free, (CommandPool * self))
BLOOD(VkCommandBuffer, gpu_command_pool_commit, (CommandPool * self))
CommandPool::CommandPool(const Instance &instance, Semaphore *semaphore) : instance{instance} {
    gpu_command_pool_new(this, semaphore, instance.GetGraphicsQueueFamilyIndex());
}
CommandPool::~CommandPool() { gpu_command_pool_free(this); }
void CommandPool::Allocate(std::size_t, std::size_t) {} // only the original's base class called it
vk::CommandBuffer CommandPool::Commit() { return gpu_command_pool_commit(this); }
BLOOD(void, gpu_descriptor_heap_new, (DescriptorHeap * self, Semaphore *semaphore, const void *sizes, u32 count, u32 sets))
BLOOD(void, gpu_descriptor_heap_free, (DescriptorHeap * self))
BLOOD(VkDescriptorSet, gpu_descriptor_heap_commit, (DescriptorHeap * self, VkDescriptorSetLayout layout))
// `device` holds the address of Blood's part from here on; both containers stay empty.
DescriptorHeap::DescriptorHeap(const Instance &, Semaphore *semaphore, std::span<const vk::DescriptorPoolSize> sizes, u32 sets) {
    gpu_descriptor_heap_new(this, semaphore, sizes.data(), u32(sizes.size()), sets);
}
DescriptorHeap::~DescriptorHeap() { gpu_descriptor_heap_free(this); }
vk::DescriptorSet DescriptorHeap::Commit(vk::DescriptorSetLayout layout) { return gpu_descriptor_heap_commit(this, layout); }
} // namespace Vulkan
