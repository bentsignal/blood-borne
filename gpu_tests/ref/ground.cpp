// The original's semaphore, pools, barrier tracker, buffers and staging pool for gpu_tests/ground.blood, and a device
// with two schedulers, one for each side.
#include <any>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <regex>
#include <set>
#include <shared_mutex>
#include <span>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>
#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>
#include <fmt/format.h>
#include <tsl/robin_map.h>
#include "video_core/renderer_vulkan/vk_common.h"
#define private public // the tests compare what is inside
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_barrier_tracker.h"
#include "video_core/renderer_vulkan/vk_staging_buffer_pool.h"
#undef private
#define REF extern "C" __declspec(dllexport)
using namespace Vulkan;
using namespace VideoCore;

static Instance *instance;
static u64 complaints;
static VKAPI_ATTR VkBool32 VKAPI_CALL Complain(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
                                               const VkDebugUtilsMessengerCallbackDataEXT *data, void *) {
    if (++complaints <= 5) std::printf("  validation: %s\n", data->pMessage);
    return VK_FALSE;
}
REF u64 ref_ground_complaints() { return complaints; }
REF void ref_ground_open(u64 *out, u32 validation) {
    instance = new Instance(-1, validation != 0);
    const auto get = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr;
    const VkInstance handle = instance->GetInstance();
    if (validation) {
        const VkDebugUtilsMessengerCreateInfoEXT info{.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
            .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT, .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
            .pfnUserCallback = Complain};
        VkDebugUtilsMessengerEXT messenger;
        PFN_vkCreateDebugUtilsMessengerEXT(get(handle, "vkCreateDebugUtilsMessengerEXT"))(handle, &info, nullptr, &messenger);
    }
    const u64 all[] = {u64(get), u64(handle), u64(VkPhysicalDevice(instance->GetPhysicalDevice())), u64(VkDevice(instance->GetDevice())),
        u64(instance->GetAllocator()), u64(instance), u64(new Scheduler(*instance)),
        instance->GetGraphicsQueueFamilyIndex(), instance->IsSmallGpu()};
    std::memcpy(out, all, sizeof(all));
}
REF void ref_env(const char *name, const char *value) { _putenv_s(name, value); }

REF u64 ref_scheduler_commands(Scheduler *s) { return u64(VkCommandBuffer(s->CommandBuffer())); }
REF void ref_scheduler_flush(Scheduler *s) { SubmitInfo info{}; s->Flush(info); }
REF void ref_scheduler_finish(Scheduler *s) { s->Finish(); }
REF u64 ref_scheduler_semaphore(Scheduler *s) { return u64(s->GetWorkSemaphore()); }

REF Semaphore *ref_semaphore_new() { return new Semaphore(*instance); }
REF void ref_semaphore_refresh(Semaphore *s) { s->Refresh(); }
REF void ref_semaphore_wait(Semaphore *s, u64 tick) { s->Wait(tick); }
REF void ref_semaphore_free(Semaphore *s) { delete s; }

REF CommandPool *ref_command_pool_new(Semaphore *s) { return new CommandPool(*instance, s); }
REF u64 ref_command_pool_commit(CommandPool *p) { return u64(VkCommandBuffer(p->Commit())); }
REF void ref_command_pool_free(CommandPool *p) { delete p; }

REF DescriptorHeap *ref_heap_new(Semaphore *s, const vk::DescriptorPoolSize *sizes, u32 count, u32 sets) {
    return new DescriptorHeap(*instance, s, std::span{sizes, count}, sets);
}
REF u64 ref_heap_commit(DescriptorHeap *h, VkDescriptorSetLayout layout) { return u64(VkDescriptorSet(h->Commit(layout))); }
// Full pools, layouts seen, sets left of this one.
REF void ref_heap_state(DescriptorHeap *h, u64 layout, u64 *out) {
    const auto it = h->descriptor_sets.find(layout);
    out[0] = h->pending_pools.size(); out[1] = h->descriptor_sets.size(); out[2] = it == h->descriptor_sets.end() ? 0 : it->second.size();
}
REF void ref_heap_free(DescriptorHeap *h) { delete h; }

REF BarrierTracker *ref_tracker_new() { return new BarrierTracker; }
REF u32 ref_tracker_find(BarrierTracker *t, u64 resource, u64 start, u64 end, Access access) { return t->FindRange({resource, start, end}, access); }
REF void ref_tracker_insert(BarrierTracker *t, u64 resource, u64 start, u64 end, Access access) { t->InsertRange({resource, start, end}, access); }
REF void ref_tracker_clear(BarrierTracker *t) { t->Clear(); }
// Blood's too: its vectors must be C++'s.
REF void ref_tracker_end(BarrierTracker *t) { t->~BarrierTracker(); }
// The runtime's loop: 4 words each, the access first.
REF u64 ref_tracker_run(BarrierTracker *t, const u64 *ops, u64 n) {
    u64 barriers = 0;
    for (u64 i = 0; i < n; ++i, ops += 4) {
        const AddressRange range{ops[1], ops[2], ops[3]};
        const Access access = Access(ops[0]);
        bool hit = t->FindRange(range, Access::Write);
        if (access == Access::Write) hit |= t->FindRange(range, Access::Read);
        if (hit) { t->Clear(); ++barriers; }
        t->InsertRange(range, access);
    }
    return barriers;
}

REF Buffer *ref_buffer_new(u64 address, u64 size, u32 type) { return new Buffer(*instance, address, size, MemoryType(type)); }
REF void ref_buffer_free(Buffer *b) { delete b; }
REF StreamBuffer *ref_stream_new(Scheduler *s, u32 type, u64 size) { return new StreamBuffer(*instance, *s, MemoryType(type), size); }
REF u64 ref_stream_map(StreamBuffer *s, u64 size, u64 alignment, u32 wait) {
    const auto [data, offset] = s->Map(size, alignment, wait);
    return data || s->mapped_data.empty() ? offset : ~u64{0};
}
REF void ref_stream_commit(StreamBuffer *s) { s->Commit(); }
REF u64 ref_stream_reserve(StreamBuffer *s, u64 size, u64 alignment, u32 wait) { return s->Reserve(size, alignment, wait).value_or(~u64{0}); }
REF void ref_stream_free(StreamBuffer *s) { delete s; }
REF u64 ref_stream_run(StreamBuffer *s, u64 n) {
    u64 sum = 0;
    for (u64 i = 0; i < n; ++i) { sum += s->Map(64 + (i & 255), 64).second; s->Commit(); }
    return sum;
}

REF StagingBufferPool *ref_staging_new(Scheduler *s) { return new StagingBufferPool(*instance, *s); }
REF void ref_staging_request(StagingBufferPool *p, StagingBufferRef *out, u64 size, u32 type, u32 how) { *out = p->Request(size, MemoryType(type), how & 0xffff, how >> 16); }
REF void ref_staging_give_back(StagingBufferPool *p, StagingBufferRef *ref) { p->FreeDeferred(*ref); }
REF void ref_staging_tick(StagingBufferPool *p) { p->TickFrame(); }
REF void ref_staging_free(StagingBufferPool *p) { delete p; }
