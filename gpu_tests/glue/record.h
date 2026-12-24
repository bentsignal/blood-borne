// The doors of RecordDoors (pipelines.h) into the C++ scheduler.
#pragma once
#include <vector>
#include "pipelines.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {
namespace {
// An explicit instantiation may name a private member: the chunk that Record() writes to.
template <auto Member>
struct OpenChunk {
    friend auto &ChunkOf(Scheduler &s) { return s.*Member; }
};
auto &ChunkOf(Scheduler &s);
template struct OpenChunk<&Scheduler::record_chunk>;

u8 *RecordRoom(void *scheduler, u64 bytes) {
    auto &s = *static_cast<Scheduler *>(scheduler);
    if (s.IsRecordingDeferred()) {
        s.ReserveRecordData(bytes);
        auto *const at = static_cast<u8 *>(ChunkOf(s)->Allocate(bytes, 16));
        // The chunk was last read by the recording thread: as RecordChunk::PrefetchAhead(), for all of this piece.
        if (!BbToggle::Disabled(BbToggle::RecordPrefetch))
            for (u64 i = 384; i < bytes + 512; i += 64) __builtin_prefetch(at + i, 1, 3);
        return at;
    }
    thread_local std::vector<u8> own; // the command runs before `RecordRun` returns
    if (own.size() < bytes + 16) own.resize(bytes + 16);
    return own.data() + (-reinterpret_cast<uintptr_t>(own.data()) & 15);
}
void RecordRun(void *scheduler, void (*run)(void *, VkCommandBuffer), void *at) {
    static_cast<Scheduler *>(scheduler)->Record([run, at](vk::CommandBuffer cmdbuf) { run(at, cmdbuf); });
}
void BindWith(BindFunction *bind, void (*run)(void *, VkCommandBuffer), Scheduler &scheduler, VkPipelineLayout layout, std::vector<vk::WriteDescriptorSet> &writes, const Shader::PushData &push,
              VkDescriptorSet set, bool compute) {
    const u64 n = writes.size(), pushed = set ? 0 : n;
    Bound head{layout, set, u32(pushed), compute, 0, {}};
    static_assert(sizeof(push) == sizeof(head.constants));
    std::memcpy(head.constants, &push, sizeof(push));
    // Mostly each write has one descriptor; else Blood says how much it takes.
    for (u64 infos = pushed;;) {
        u8 *const at = RecordRoom(&scheduler, sizeof(Bound) + pushed * 64 + infos * 24);
        u8 *const slots = at + sizeof(Bound), *const infos_at = slots + pushed * 64;
        const u64 takes = bind(&head, 1, reinterpret_cast<Bound *>(at), 1, writes.data(), n, slots, pushed, infos_at, infos, infos_at, writes.data());
        if (takes <= infos) return RecordRun(&scheduler, run, at);
        infos = takes;
    }
}
} // namespace
} // namespace Vulkan
