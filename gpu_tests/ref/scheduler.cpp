// The scheduler's doors for gpu_tests/scheduler.blood: the original (ref_sched_...), and the part of the driver that
// is not there (device.cpp) which a scheduler calls: it writes every command down with all it is given.
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include <atomic>
#include <map>
#include <mutex>
#include <thread>
void mock_note(const char *format, ...);
#define note mock_note
#define REF extern "C" __declspec(dllexport)

static std::atomic<bool> quiet; // for the times
static std::mutex mutex;
static std::map<u64, std::pair<u64, u64>> timelines; // by semaphore: the last value submitted, the GPU's
static u64 handles, submits, waits_stuck;
static u32 lag;
static unsigned long long L(const void *p) { return (unsigned long long)p; }
template <class T> static unsigned long long H(T h) { return (unsigned long long)h; }
#define Q if (quiet.load(std::memory_order_relaxed)) return
#define CMD(name, ...) static VKAPI_ATTR void VKAPI_CALL c_##name(VkCommandBuffer cb __VA_OPT__(, ) __VA_ARGS__)

CMD(SetViewportWithCount, u32 n, const VkViewport *v) { Q; note("%llx viewports %u", L(cb), n); for (u32 i = 0; i < n; ++i) note(" (%g %g %g %g %g %g)", v[i].x, v[i].y, v[i].width, v[i].height, v[i].minDepth, v[i].maxDepth); note("\n"); }
CMD(SetScissorWithCount, u32 n, const VkRect2D *v) { Q; note("%llx scissors %u", L(cb), n); for (u32 i = 0; i < n; ++i) note(" (%d %d %u %u)", v[i].offset.x, v[i].offset.y, v[i].extent.width, v[i].extent.height); note("\n"); }
#define SET(name) CMD(name, u32 v) { Q; note("%llx " #name " %x\n", L(cb), v); }
SET(SetDepthTestEnable) SET(SetDepthWriteEnable) SET(SetDepthCompareOp) SET(SetDepthBoundsTestEnable) SET(SetDepthBiasEnable) SET(SetStencilTestEnable)
SET(SetPrimitiveRestartEnable) SET(SetRasterizerDiscardEnable) SET(SetCullMode) SET(SetFrontFace) SET(SetAttachmentFeedbackLoopEnableEXT)
#define FACE(name) CMD(name, u32 faces, u32 v) { Q; note("%llx " #name " %u %x\n", L(cb), faces, v); }
FACE(SetStencilReference) FACE(SetStencilWriteMask) FACE(SetStencilCompareMask)
CMD(SetStencilOp, u32 faces, u32 a, u32 b, u32 c, u32 d) { Q; note("%llx SetStencilOp %u %u %u %u %u\n", L(cb), faces, a, b, c, d); }
CMD(SetDepthBounds, float a, float b) { Q; note("%llx SetDepthBounds %g %g\n", L(cb), a, b); }
CMD(SetDepthBias, float a, float b, float c) { Q; note("%llx SetDepthBias %g %g %g\n", L(cb), a, b, c); }
CMD(SetLineWidth, float a) { Q; note("%llx SetLineWidth %g\n", L(cb), a); }
CMD(SetBlendConstants, const float *v) { Q; note("%llx SetBlendConstants %g %g %g %g\n", L(cb), v[0], v[1], v[2], v[3]); }
CMD(SetColorWriteMaskEXT, u32 first, u32 n, const VkColorComponentFlags *v) { Q; note("%llx write masks %u %u", L(cb), first, n); for (u32 i = 0; i < n; ++i) note(" %x", v[i]); note("\n"); }
static void attachment(const char *what, const VkRenderingAttachmentInfo *a, u32 words) {
    if (!a) return;
    note(" %s[%d %d view %llx layout %d resolve %d %llx %d load %d store %d clear", what, a->sType, a->pNext != nullptr, H(a->imageView), a->imageLayout, a->resolveMode, H(a->resolveImageView), a->resolveImageLayout, a->loadOp, a->storeOp);
    for (u32 i = 0; i < words; ++i) note(" %x", a->clearValue.color.uint32[i]);
    note("]");
}
CMD(BeginRendering, const VkRenderingInfo *r) {
    Q;
    note("%llx BeginRendering %d %d flags %x area %d %d %u %u layers %u mask %x", L(cb), r->sType, r->pNext != nullptr, r->flags, r->renderArea.offset.x, r->renderArea.offset.y, r->renderArea.extent.width, r->renderArea.extent.height, r->layerCount, r->viewMask);
    for (u32 i = 0; i < r->colorAttachmentCount; ++i) attachment("color", r->pColorAttachments + i, 4);
    attachment("depth", r->pDepthAttachment, 2); // the union's rest is nobody's
    attachment("stencil", r->pStencilAttachment, 2);
    note("\n");
}
CMD(EndRendering) { Q; note("%llx EndRendering\n", L(cb)); }
CMD(PipelineBarrier2, const VkDependencyInfo *d) {
    Q;
    note("%llx barrier %d %x", L(cb), d->sType, d->dependencyFlags);
    for (u32 i = 0; i < d->memoryBarrierCount; ++i) { const auto &b = d->pMemoryBarriers[i]; note(" memory(%d %llx %llx %llx %llx)", b.sType, (unsigned long long)b.srcStageMask, (unsigned long long)b.srcAccessMask, (unsigned long long)b.dstStageMask, (unsigned long long)b.dstAccessMask); }
    note(" buffers %u", d->bufferMemoryBarrierCount);
    for (u32 i = 0; i < d->imageMemoryBarrierCount; ++i) { const auto &b = d->pImageMemoryBarriers[i]; note(" image(%d %d>%d %llx)", b.sType, b.oldLayout, b.newLayout, H(b.image)); }
    note("\n");
}
CMD(WriteTimestamp2, VkPipelineStageFlags2 stage, VkQueryPool pool, u32 query) { Q; note("%llx timestamp %llx %llx %u\n", L(cb), (unsigned long long)stage, H(pool), query); }
CMD(Dispatch, u32 x, u32 y, u32 z) { Q; note("%llx dispatch %u %u %u\n", L(cb), x, y, z); }
CMD(UpdateBuffer, VkBuffer b, VkDeviceSize o, VkDeviceSize n, const void *data) {
    Q;
    u64 h = 5381;
    for (u64 i = 0; i < n; ++i) h = h * 33 + static_cast<const u8 *>(data)[i];
    note("%llx update %llx %llu %llu %llx\n", L(cb), H(b), (unsigned long long)o, (unsigned long long)n, (unsigned long long)h);
}
static VKAPI_ATTR VkResult VKAPI_CALL c_Begin(VkCommandBuffer cb, const VkCommandBufferBeginInfo *i) { if (!quiet) note("%llx begin %d %x %d\n", L(cb), i->sType, i->flags, i->pInheritanceInfo != nullptr); return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL c_End(VkCommandBuffer cb) { if (!quiet) note("%llx end\n", L(cb)); return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL c_CommandBuffers(VkDevice, const VkCommandBufferAllocateInfo *i, VkCommandBuffer *out) {
    if (!quiet) note("command buffers %u\n", i->commandBufferCount);
    for (u32 k = 0; k < i->commandBufferCount; ++k) out[k] = VkCommandBuffer(++handles);
    return VK_SUCCESS;
}
template <class T> static VKAPI_ATTR VkResult VKAPI_CALL c_Make(VkDevice, const VkBaseInStructure *i, const VkAllocationCallbacks *, T *out) { note("make %d\n", i->sType); *out = T(++handles); return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL c_QueryPool(VkDevice, const VkQueryPoolCreateInfo *i, const VkAllocationCallbacks *, VkQueryPool *out) { note("queries %d %d %u\n", i->sType, i->queryType, i->queryCount); *out = VkQueryPool(++handles); return VK_SUCCESS; }
static VKAPI_ATTR void VKAPI_CALL c_ResetQueries(VkDevice, VkQueryPool p, u32 first, u32 n) { note("reset %llx %u %u\n", H(p), first, n); }
static VKAPI_ATTR VkResult VKAPI_CALL c_Queries(VkDevice, VkQueryPool p, u32 first, u32 n, size_t bytes, void *out, VkDeviceSize stride, VkFlags flags) {
    note("results %llx %u %u %llu %llu %x\n", H(p), first, n, (unsigned long long)bytes, (unsigned long long)stride, flags);
    u64 t = 1000;
    for (u32 i = 0; i < n; ++i) { t += 1000 + (i * 7919u + first) % 100000; static_cast<u64 *>(out)[i] = t; }
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL c_Submit(VkQueue q, u32 n, const VkSubmitInfo *s, VkFence fence) {
    const auto *t = static_cast<const VkTimelineSemaphoreSubmitInfo *>(s->pNext);
    std::scoped_lock lk{mutex};
    for (u32 i = 0; i < s->signalSemaphoreCount; ++i) timelines[H(s->pSignalSemaphores[i])].first = t->pSignalSemaphoreValues[i];
    ++submits;
    if (quiet) return VK_SUCCESS;
    note("submit on %llx %u types %d %d %d fence %llx waits", L(q), n, s->sType, t->sType, t->pNext != nullptr, H(fence));
    if (s->waitSemaphoreCount != t->waitSemaphoreValueCount || s->signalSemaphoreCount != t->signalSemaphoreValueCount) note(" COUNTS");
    for (u32 i = 0; i < s->waitSemaphoreCount; ++i) note(" %llx=%llu at %x", H(s->pWaitSemaphores[i]), (unsigned long long)t->pWaitSemaphoreValues[i], s->pWaitDstStageMask[i]);
    note(" buffers");
    for (u32 i = 0; i < s->commandBufferCount; ++i) note(" %llx", L(s->pCommandBuffers[i]));
    note(" signals");
    for (u32 i = 0; i < s->signalSemaphoreCount; ++i) note(" %llx=%llu", H(s->pSignalSemaphores[i]), (unsigned long long)t->pSignalSemaphoreValues[i]);
    note("\n");
    return VK_SUCCESS;
}
// The GPU is up to `lag` submissions behind, unless someone waited for more.
static VKAPI_ATTR VkResult VKAPI_CALL c_Counter(VkDevice, VkSemaphore s, u64 *out) {
    std::scoped_lock lk{mutex};
    auto &[sent, done] = timelines[H(s)];
    const u64 behind = lag ? submits * 2654435761u % 1000 % (lag + 1) : 0;
    if (sent > done + behind) done = sent - behind;
    *out = done;
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL c_Wait(VkDevice, const VkSemaphoreWaitInfo *i, u64) {
    for (u64 tries = 0;; ++tries) {
        {
            std::scoped_lock lk{mutex};
            auto &[sent, done] = timelines[H(i->pSemaphores[0])];
            if (sent >= i->pValues[0]) { done = std::max(done, i->pValues[0]); return VK_SUCCESS; }
        }
        if (tries > 20000) { ++waits_stuck; note("a wait for a tick that is never submitted\n"); return VK_SUCCESS; }
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
}
#define C(name) {"vkCmd" #name, (void *)c_##name}
static const std::pair<const char *, void *> commands[] = {
    C(SetViewportWithCount), C(SetScissorWithCount), C(SetDepthTestEnable), C(SetDepthWriteEnable), C(SetDepthCompareOp), C(SetDepthBoundsTestEnable),
    C(SetDepthBiasEnable), C(SetStencilTestEnable), C(SetPrimitiveRestartEnable), C(SetRasterizerDiscardEnable), C(SetCullMode), C(SetFrontFace),
    C(SetAttachmentFeedbackLoopEnableEXT), C(SetStencilReference), C(SetStencilWriteMask), C(SetStencilCompareMask), C(SetStencilOp), C(SetDepthBounds),
    C(SetDepthBias), C(SetLineWidth), C(SetBlendConstants), C(SetColorWriteMaskEXT), C(BeginRendering), C(EndRendering), C(PipelineBarrier2),
    C(WriteTimestamp2), C(Dispatch), C(UpdateBuffer), {"vkBeginCommandBuffer", (void *)c_Begin}, {"vkEndCommandBuffer", (void *)c_End},
    {"vkAllocateCommandBuffers", (void *)c_CommandBuffers}, {"vkCreateCommandPool", (void *)c_Make<VkCommandPool>}, {"vkCreateSemaphore", (void *)c_Make<VkSemaphore>},
    {"vkCreateQueryPool", (void *)c_QueryPool}, {"vkResetQueryPool", (void *)c_ResetQueries}, {"vkGetQueryPoolResults", (void *)c_Queries},
    {"vkQueueSubmit", (void *)c_Submit}, {"vkGetSemaphoreCounterValue", (void *)c_Counter}, {"vkWaitSemaphores", (void *)c_Wait},
};
void *mock_command(const char *name) {
    for (const auto &[n, f] : commands) if (!strcmp(n, name)) return f;
    return nullptr;
}
REF void ref_mock_reset(u32 lag_, u32 quiet_) { std::scoped_lock lk{mutex}; timelines.clear(); handles = 0x1000; submits = 0; waits_stuck = 0; lag = lag_; quiet = quiet_; }

#undef C
#undef Q
#undef CMD
#undef SET
#undef FACE
#undef note
#define SIDE(name) ref_##name
#define HOOK(s)
#include "scheduler_script.h"
static void commit(Scheduler &s, u32 can) { s.GetDynamicState().CommitWith(can & 1, can & 2, can & 4, [&](auto &&command) { s.Record(std::move(command)); }); }

// One of the dynamic state's setters, with its values in `w`.
REF void ref_dyn_set(DynamicState *d, u32 which, const u32 *w, u32 n) {
    const auto *f = reinterpret_cast<const float *>(w);
    const auto ops = [&](const u32 *o) { StencilOps s; s.fail_op = vk::StencilOp(o[0]); s.pass_op = vk::StencilOp(o[1]); s.depth_fail_op = vk::StencilOp(o[2]); s.compare_op = vk::CompareOp(o[3]); return s; };
    switch (which) {
    case 0: { Viewports v; for (u32 i = 0; i < n; ++i) v.push_back(reinterpret_cast<const vk::Viewport *>(w)[i]); d->SetViewports(v); break; }
    case 1: { Scissors v; for (u32 i = 0; i < n; ++i) v.push_back(reinterpret_cast<const vk::Rect2D *>(w)[i]); d->SetScissors(v); break; }
    case 2: d->SetDepthTestEnabled(w[0] & 1); break;
    case 3: d->SetDepthWriteEnabled(w[0] & 1); break;
    case 4: d->SetDepthCompareOp(vk::CompareOp(w[0])); break;
    case 5: d->SetDepthBoundsTestEnabled(w[0] & 1); break;
    case 6: d->SetDepthBounds(f[0], f[1]); break;
    case 7: d->SetDepthBiasEnabled(w[0] & 1); break;
    case 8: d->SetDepthBias(f[0], f[1], f[2]); break;
    case 9: d->SetStencilTestEnabled(w[0] & 1); break;
    case 10: d->SetStencilOps(ops(w), ops(w + 4)); break;
    case 11: d->SetStencilReferences(w[0], w[1]); break;
    case 12: d->SetStencilWriteMasks(w[0], w[1]); break;
    case 13: d->SetStencilCompareMasks(w[0], w[1]); break;
    case 14: d->SetPrimitiveRestartEnabled(w[0] & 1); break;
    case 15: d->SetCullMode(vk::CullModeFlags(VkCullModeFlags(w[0]))); break;
    case 16: d->SetFrontFace(vk::FrontFace(w[0])); break;
    case 17: d->SetBlendConstants({f[0], f[1], f[2], f[3]}); break;
    case 18: d->SetRasterizerDiscardEnabled(w[0] & 1); break;
    case 19: { ColorWriteMasks m; for (u32 i = 0; i < 8; ++i) m[i] = vk::ColorComponentFlags(VkColorComponentFlags(w[i])); d->SetColorWriteMasks(m); break; }
    case 20: d->SetLineWidth(f[0]); break;
    case 21: d->SetAttachmentFeedbackLoopEnabled(w[0] & 1); break;
    }
}
REF u32 ref_dyn_dirty(const DynamicState *d) { return d->AnyDirty(); }
// Functions to record and to defer from Blood.
static void call_dispatch(const u64 *w, VkCommandBuffer c) { vk::CommandBuffer(c).dispatch(u32(w[0]), u32(w[1]), 77); }
static void call_update(const u64 *w, VkCommandBuffer c) { vk::CommandBuffer(c).updateBuffer(vk::Buffer(VkBuffer(1)), 0, w[1], reinterpret_cast<const void *>(w[0])); }
static void call_deferred(const u64 *w) { mock_note("deferred %llu %llu\n", (unsigned long long)w[0], (unsigned long long)w[5]); }
REF void *ref_call(u32 which) { return which == 0 ? (void *)call_dispatch : which == 1 ? (void *)call_update : (void *)call_deferred; }
