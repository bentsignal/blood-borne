// What several of the classes here have in common.
#include "port_gpu.h"
#include "common/signal_context.h"
#include <atomic>

namespace Vulkan {
// How long compiling took on the GPU's thread, for BB_FRAME_STATS.
std::atomic<u64> g_bb_compile_ns;
std::atomic<u32> g_bb_compiles;
} // namespace Vulkan

// For the recompiler's walk of a shader's tables, which leaves out what faults.
namespace Common {
BLOOD(u64, gpu_fault_context, (void *info, u32 what, u64 value))
void *GetRip(void *info) { return reinterpret_cast<void *>(gpu_fault_context(info, 0, 0)); }
void IncrementRip(void *info, u64 length) { gpu_fault_context(info, 1, length); }
void SetGpr(void *info, Gpr reg, u64 value) { gpu_fault_context(info, reg == Gpr::Rdi ? 2 : 3, value); }
bool IsWriteError(void *info) { return gpu_fault_context(info, 4, 0) != 0; }
} // namespace Common

// Blood's functions for this library.
extern "C" int host_set_port(const char *name, void *function);
extern "C" const char *host_port_missing();
extern "C" __declspec(dllexport) int glue_set_port(const char *name, void *function) { return host_set_port(name, function); }
extern "C" __declspec(dllexport) const char *glue_port_missing() { return host_port_missing(); }
