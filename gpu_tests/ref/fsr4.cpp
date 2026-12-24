// The table of gpu/fsr4_doors.blood for the tests' worlds, whose scheduler is the original's.
#include "video_core/renderer_vulkan/vk_common.h" // first: it sets how the SDKs' headers get vulkan.h
#include "common/types.h"
#include "ffx_vk_fsr4_v07.h"
#include "ffx_vk_fsr4_v07_assets.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#define REF extern "C" __declspec(dllexport)
using namespace Vulkan;
// Blood's own structures for the v07 model's.
static_assert(sizeof(FfxInterface) == 192 && sizeof(ffxContext) == 8 && FFX_FSR4_VK_PASS_COUNT == 16);
static_assert(sizeof(FfxFsr4VkCreateInfo) == 456 && offsetof(FfxFsr4VkCreateInfo, shaders) == 24 && offsetof(FfxFsr4VkCreateInfo, scratchBuffer) == 440);
static_assert(sizeof(FfxFsr4VkExternalImageState) == 48 && offsetof(FfxFsr4VkExternalImageState, restoreAccessMask) == 44);
static_assert(offsetof(FfxFsr4V07AssetSet, tier) == 4 && offsetof(FfxFsr4V07AssetSet, pre) == 9 && offsetof(FfxFsr4V07AssetSet, model) == 105);
static_assert(offsetof(FfxFsr4V07AssetSet, post) == 1257 && offsetof(FfxFsr4V07AssetSet, initializer) == 1353 && offsetof(FfxFsr4V07AssetSet, prePassWeights) == 1449);
static_assert(offsetof(FfxFsr4V07AssetSet, rcas) == 1545 && offsetof(FfxFsr4V07AssetSet, spdAutoExposure) == 1641 && sizeof(FfxFsr4V07AssetSet) <= 1744);
static_assert(FFX_FSR4_V07_INITIALIZER_BYTES == 89216 && FFX_FSR4_V07_PRE_PASS_WEIGHTS_BYTES == 1024);
static_assert(sizeof(ffxDispatchDescUpscale) == 432 && offsetof(ffxDispatchDescUpscale, enableAutoExposure) == 393 && offsetof(ffxDispatchDescUpscale, flags) == 428);
static_assert(offsetof(ffxCreateContextDescUpscale, flags) == 16 && offsetof(ffxCreateContextDescUpscale, maxUpscaleSize) == 28);

static u64 Commands(Scheduler *s) { return u64(VkCommandBuffer(s->CommandBuffer())); }
static void Finish(Scheduler *s) { s->Finish(); }
static void WaitSubmitted(Scheduler *s) { s->WaitSubmitted(); }
static void Wait(Scheduler *s, u64 tick) { s->Wait(tick); }
static u32 IsFree(Scheduler *s, u64 tick) { return s->IsFree(tick); }
static u64 Tick(Scheduler *s) { return s->CurrentTick(); }
static void Flush(Scheduler *s, VkSemaphore semaphore, u64 value) {
    SubmitInfo info{};
    info.AddSignal(vk::Semaphore{semaphore}, value);
    s->Flush(info);
}
static void WaitExternal(Scheduler *s, VkSemaphore semaphore, u64 value) { s->WaitExternal(vk::Semaphore{semaphore}, value); }
REF void ref_fsr4_doors(u64 *out) {
    for (u64 door : {u64(&Commands), u64(&Finish), u64(&WaitSubmitted), u64(&Wait), u64(&IsFree), u64(&Tick), u64(&Flush), u64(&WaitExternal)}) *out++ = door;
}
