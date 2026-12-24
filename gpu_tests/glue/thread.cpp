// common/thread.cpp is gpu/files.blood now.
#include "port_gpu.h"
#include "common/thread.h"
namespace Common {
BLOOD(void, gpu_thread_name, (const char *name))
void SetCurrentThreadName(const char *name) { gpu_thread_name(name); }
} // namespace Common
