// The GPU profiler is gpu/gpu_profiler.blood; here for the tests that call it as C++ does.
#include "port_gpu.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>
#include "video_core/renderer_vulkan/vk_common.h"
#define private public
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#undef private
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
namespace Vulkan {
BLOOD(GpuProfiler *, gpu_prof_init, (const Instance *instance, Scheduler *scheduler))
BLOOD(void, gpu_prof_mark, (u64 key, const char *label))
BLOOD(void, gpu_prof_frame, (GpuProfiler * self))

void GpuProfiler::Init(const Instance &instance, Scheduler &scheduler) {
    instance_ptr = gpu_prof_init(&instance, &scheduler);
    if (instance_ptr) instance_ptr->described.max_load_factor(1.0f); // zeros so far
}
void GpuProfiler::WriteTimestamp(u64 key) { gpu_prof_mark(key, described[key].c_str()); }
void GpuProfiler::BeginFrame() { gpu_prof_frame(this); }
} // namespace Vulkan
