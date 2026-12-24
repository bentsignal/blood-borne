// The rasterizer as C++'s class for the tests: gpu/world.blood makes it.
#include "port_gpu.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"

namespace Vulkan {
BLOOD(void, gpu_rasterizer_new, (Rasterizer * self, const Instance *instance, Scheduler *scheduler, Runtime *runtime, AmdGpu::Liverpool *liverpool))
// The constructor by its name, so that C++ makes no members: Blood fills all of it.
extern "C" void RasterizerMake(Rasterizer *self, const Instance &instance, Scheduler &scheduler, Runtime &runtime, AmdGpu::Liverpool *liverpool)
    asm("_ZN6Vulkan10RasterizerC1ERKNS_8InstanceERNS_9SchedulerERNS_7RuntimeEPN6AmdGpu9LiverpoolE");
extern "C" void RasterizerMake(Rasterizer *self, const Instance &instance, Scheduler &scheduler, Runtime &runtime, AmdGpu::Liverpool *liverpool) {
    gpu_rasterizer_new(self, &instance, &scheduler, &runtime, liverpool);
}
// ref/rasterizer.cpp names the destructor, but no test ends one.
extern "C" void RasterizerDrop(Rasterizer *self) asm("_ZN6Vulkan10RasterizerD1Ev");
extern "C" void RasterizerDrop(Rasterizer *self) { __builtin_trap(); }
} // namespace Vulkan
