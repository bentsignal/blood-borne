// renderer_vulkan/vk_semaphore.cpp is gpu/semaphore.blood now.
#include "port_gpu.h"
#include "video_core/renderer_vulkan/vk_semaphore.h"
namespace Vulkan {
static_assert(sizeof(vk::UniqueSemaphore) == 32); // the handle is its last 8 bytes
BLOOD(void, gpu_semaphore_new, (Semaphore * self, const Instance *instance))
BLOOD(void, gpu_semaphore_free, (Semaphore * self))
BLOOD(void, gpu_semaphore_refresh, (Semaphore * self))
BLOOD(void, gpu_semaphore_wait, (Semaphore * self, u64 tick))
Semaphore::Semaphore(const Instance &instance_) : instance{instance_} { gpu_semaphore_new(this, &instance_); }
Semaphore::~Semaphore() { gpu_semaphore_free(this); }
void Semaphore::Refresh() { gpu_semaphore_refresh(this); }
void Semaphore::Wait(u64 tick) { gpu_semaphore_wait(this, tick); }
} // namespace Vulkan
