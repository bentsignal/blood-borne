// shim/bbport_copy.cpp is gpu/copy.blood now.
#include "port_gpu.h"
#include <new>
#include <utility>
#include "bbport_copy.h"
#include "common/types.h"

namespace BbCopy {
namespace {
using Task = std::function<void()>;
// Blood keeps a task where it was moved to, and runs it once.
static_assert(sizeof(Task) <= 48 && alignof(Task) <= 16);
void Move(void *to, Task *from) { new (to) Task(std::move(*from)); }
void Run(Task *task) {
    (*task)();
    task->~Task();
}
} // namespace

BLOOD(u32, gpu_copy_enabled, ())
BLOOD(u32, gpu_copy_async, (void (*run)(Task *), void (*move)(void *, Task *), Task *task))
BLOOD(u32, gpu_copy_after, (void (*run)(Task *), void (*move)(void *, Task *), Task *task))
BLOOD(void, gpu_copy_wait, ())
BLOOD(void, gpu_copy_queue, (const Item *item))
BLOOD(void, gpu_copy_flush, ())
BLOOD(void, gpu_copy_each, (u64 count, void (*run)(const std::function<void(std::size_t)> *, u64), const std::function<void(std::size_t)> *task))

bool Enabled() { return gpu_copy_enabled() != 0; }
void Async(Task task) {
    if (!gpu_copy_async(Run, Move, &task)) task();
}
void AfterCopies(Task callback) {
    if (!gpu_copy_after(Run, Move, &callback)) callback();
}
void QueueCopy(const Item &item) { gpu_copy_queue(&item); }
void FlushBatch() { gpu_copy_flush(); }
void WaitAsync() { gpu_copy_wait(); }
void ParallelFor(std::size_t count, const std::function<void(std::size_t)> &task) {
    gpu_copy_each(count, [](const std::function<void(std::size_t)> *t, u64 i) { (*t)(i); }, &task);
}
} // namespace BbCopy
