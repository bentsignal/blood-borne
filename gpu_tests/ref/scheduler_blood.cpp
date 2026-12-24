// The same doors as scheduler.cpp's for the scheduler in Blood (blood_sched_...): C++'s header with its inline
// functions and glue/vk_scheduler.cpp, with other names for the classes, so that both are in this library.
#define Scheduler BloodScheduler
#define GpuProfiler BloodGpuProfiler
#define BB_SCHED_MEMBERS_ONLY
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_resource_pool.h"
#include "video_core/renderer_vulkan/vk_semaphore.h"
#define private public
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#undef private
#include "../glue/gpu_profiler.cpp"
#include "../glue/vk_scheduler.cpp"
#include <cstring>
#define SIDE(name) blood_##name
#define REF extern "C" __declspec(dllexport)
// Blood runs a function at every submission, not C++'s callback.
namespace Vulkan {
BLOOD(void, gpu_sched_hook, (Scheduler * self, void (*run)(const SubmitFunc *, SubmitInfo *), const SubmitFunc *argument))
}
#define HOOK(s) if (s.on_submit) gpu_sched_hook(&s, [](const SubmitFunc *f, SubmitInfo *info) { (*f)(*info); }, &s.on_submit);
#include "scheduler_script.h"
namespace Vulkan {
BLOOD(void, gpu_dyn_commit, (Scheduler * scheduler, u32 can))
}
static void commit(Scheduler &s, u32 can) { gpu_dyn_commit(&s, can); }

// Blood's functions for the glue in this library.
extern "C" const char *host_port_missing();
REF const char *ref_port_missing() { return host_port_missing(); }
