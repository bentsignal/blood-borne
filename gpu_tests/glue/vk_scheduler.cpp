// video_core/renderer_vulkan/vk_scheduler.cpp is gpu/scheduler.blood and gpu/scheduler_submit.blood now. These are the
// class's members for the tests' C++, which defers functions of its own: those go to Blood's lists (SchedulerOutside).
// gpu_tests/ref/scheduler_blood.cpp includes this file, too, with the class under another name.
#include "port_gpu.h"
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <source_location>
#include <vector>
#include "bbport_copy.h"
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#define private public
#include "video_core/renderer_vulkan/vk_scheduler.h"
#undef private

namespace Vulkan {
BLOOD(void, gpu_scheduler_new, (Scheduler * self, const Instance *instance, u32 threaded, VkQueue queue))
BLOOD(void, gpu_sched_close, (Scheduler * self))
BLOOD(void, gpu_sched_set_queue, (Scheduler * self, VkQueue queue))
BLOOD(void, gpu_sched_end_rendering, (Scheduler * self))
BLOOD(void, gpu_sched_trace, (void *caller))
BLOOD(RecordChunk *, gpu_sched_chunk, (Scheduler * self))
BLOOD(void, gpu_sched_sync, (Scheduler * self))
BLOOD(void, gpu_sched_flush, (Scheduler * self))
BLOOD(void, gpu_sched_submit, (Scheduler * self, SubmitInfo *info))
BLOOD(void, gpu_sched_finish, (Scheduler * self, const std::source_location *where))
BLOOD(void, gpu_sched_wait_submitted, (Scheduler * self, const std::source_location *where))
BLOOD(void, gpu_sched_wait, (Scheduler * self, u64 tick, const std::source_location *where))
BLOOD(void, gpu_sched_begin_rendering, (Scheduler * self, const RenderState *state))
BLOOD(void, gpu_sched_signal_after, (Scheduler * self, void (*run)(std::function<void()> **), std::function<void()> **kept, u64 bytes))
BLOOD(void, gpu_sched_wait_signals, (Scheduler * self))
BLOOD(void, gpu_sched_host_copy, (Scheduler * self, const BbCopy::Item *item))
BLOOD(void, gpu_sched_wait_host_copies, (Scheduler * self))
BLOOD(void, gpu_sched_kick, (Scheduler * self, u32 force))
BLOOD(void, gpu_sched_pop, (Scheduler * self))
BLOOD(u32, gpu_sched_front_uploads, (const Scheduler *self))
BLOOD(void, gpu_sched_outside, (Scheduler * self, void (*take)(Scheduler *, u32 urgent)))
BLOOD(void, gpu_sched_later, (Scheduler * self, u32 urgent, void (*run)(void **), u64 tick, void *word))

std::mutex Scheduler::submit_mutex;

/// What C++ has put in its own two lists (DeferOperation, DeferPriorityOperation) goes into Blood's.
struct SchedulerOutside {
    template <typename Ops> static void Move(Scheduler *s, u32 urgent, Ops &ops) {
        using Op = typename Ops::value_type;
        for (; !ops.empty(); ops.pop()) {
            auto *op = new Op{std::move(ops.front())};
            gpu_sched_later(s, urgent, [](void **word) {
                std::unique_ptr<Op> op{static_cast<Op *>(*word)};
                op->callback();
            }, op->gpu_tick, op);
        }
    }
    static void Take(Scheduler *s, u32 urgent) {
        if (urgent) Move(s, urgent, s->priority_pending_ops);
        else Move(s, urgent, s->pending_ops);
    }
};

// The constructor by its name, so that C++ makes no members: Blood fills all of it.
#ifdef BB_SCHED_MEMBERS_ONLY
#define SCHEDULER_NAME "14BloodScheduler"
#else
#define SCHEDULER_NAME "9Scheduler"
#endif
extern "C" void SchedulerMake(Scheduler *self, const Instance &instance, bool threaded, vk::Queue queue) asm("_ZN6Vulkan" SCHEDULER_NAME "C1ERKNS_8InstanceEbN2vk5QueueE");
extern "C" void SchedulerMake(Scheduler *self, const Instance &instance, bool threaded, vk::Queue queue) {
    gpu_scheduler_new(self, &instance, threaded, queue);
    gpu_sched_outside(self, SchedulerOutside::Take);
}
Scheduler::~Scheduler() { gpu_sched_close(this); }
void Scheduler::SetExecutionQueue(vk::Queue queue) { gpu_sched_set_queue(this, queue); }
// Most calls have nothing to do: the way into Blood would cost more than the question.
void Scheduler::EndRendering() {
    if (is_rendering) gpu_sched_end_rendering(this);
}
void Scheduler::TraceDirectRecording(void *caller) { gpu_sched_trace(caller); }
std::unique_ptr<RecordChunk> Scheduler::AcquireChunk() { return std::unique_ptr<RecordChunk>{gpu_sched_chunk(this)}; }
void Scheduler::SyncRecording() { gpu_sched_sync(this); }
void Scheduler::Flush(SubmitInfo &info) { gpu_sched_submit(this, &info); }
void Scheduler::Flush() { gpu_sched_flush(this); }
void Scheduler::Finish(std::source_location where) { gpu_sched_finish(this, &where); }
void Scheduler::WaitSubmitted(std::source_location where) { gpu_sched_wait_submitted(this, &where); }
void Scheduler::Wait(u64 tick, std::source_location where) { gpu_sched_wait(this, tick, &where); }

using FrontJob = std::function<void(vk::CommandBuffer)>;
BLOOD(void, gpu_sched_front, (Scheduler * self, u32 list, void (*run)(FrontJob **, VkCommandBuffer), FrontJob *job, const void *barriers, u64 n))

void Scheduler::BeginRendering(const RenderState &state) { gpu_sched_begin_rendering(this, &state); }
void Scheduler::SignalAfterHostCopies(std::function<void()> signal) {
    auto *kept = new std::function<void()>{std::move(signal)};
    gpu_sched_signal_after(this, [](std::function<void()> **kept) {
        (**kept)();
        delete *kept;
    }, &kept, sizeof(kept));
}
void Scheduler::WaitDeferredSignals() { gpu_sched_wait_signals(this); }
void Scheduler::RecordHostCopy(const BbCopy::Item &item) { gpu_sched_host_copy(this, &item); }
void Scheduler::WaitHostCopies() { gpu_sched_wait_host_copies(this); }
void Scheduler::KickRecording(bool force) { gpu_sched_kick(this, force); }
void Scheduler::PopPendingOperations() { gpu_sched_pop(this); }
bool Scheduler::FrontUploads() const { return gpu_sched_front_uploads(this); }

static void RunFront(FrontJob **job, VkCommandBuffer cmdbuf) {
    (**job)(cmdbuf);
    delete *job;
}
void Scheduler::RecordFrontStaging(FrontJob &&func) { gpu_sched_front(this, 0, RunFront, new FrontJob{std::move(func)}, nullptr, 0); }
void Scheduler::RecordFrontCompute(FrontJob &&func) { gpu_sched_front(this, 1, RunFront, new FrontJob{std::move(func)}, nullptr, 0); }
void Scheduler::RecordFrontCopy(std::span<const vk::ImageMemoryBarrier2> barriers, FrontJob &&func) {
    gpu_sched_front(this, 2, RunFront, new FrontJob{std::move(func)}, barriers.data(), barriers.size());
}
} // namespace Vulkan
