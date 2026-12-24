// The original's libSceGnmDriver, compiled here once more against a command processor, a video output and interrupts
// that only write down what they are asked. Blood's side gets the same ones as its doors.
#define GnmDriver GnmDriverTest
#include "common/assert.h"
#include "common/elf_info.h"
#include "common/logging/log.h"
#include "common/slot_vector.h"
#include "core/address_space.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "core/libraries/gnmdriver/gnm_error.h"
#include "core/libraries/gnmdriver/gnmdriver.h"
#include "core/libraries/kernel/equeue.h"
#include "core/libraries/kernel/orbis_error.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/libs.h"
#include "core/libraries/videoout/video_out.h"
#include "core/memory.h"
#include "core/platform.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/amdgpu/pm4_cmds.h"
#include "video_core/renderer_vulkan/vk_low_latency.h"
#include "video_core/renderer_vulkan/vk_presenter.h"

namespace {
using Queue = AmdGpu::Liverpool::AscQueueInfo;
struct Side {
    u64 n = 0;
    u64 log[4096];
    const u8 *base = nullptr; // of its command buffers, which are 1 MiB
    template <class... A> void operator()(A... a) { ((log[n++ & 4095] = u64(a)), ...); }
    // Where a buffer is and what is in it.
    void Buffer(const u32 *at, u64 words) {
        const u64 offset = u64((const u8 *)at - base);
        u64 hash = 0xcbf29ce484222325;
        if (at) for (u64 i = 0; i < words; ++i) hash = (hash ^ at[i]) * 0x100000001b3;
        (*this)(at ? (offset < 0x100000 ? offset : ~0ull) : 1, words, hash);
    }
} sides[2];
u32 idle = 1;
s32 flip_result = 0;
void Submit(Side &s, std::span<const u32> draw, std::span<const u32> constant) {
    s(1);
    s.Buffer(draw.data(), draw.size());
    s.Buffer(constant.data(), constant.size());
}
s32 Flip(Side &s, s32 handle, u32 buffer, u32 mode, s64 argument) { s(8, u32(handle), buffer, mode, argument); return flip_result; }
s32 Labels(Side &s, s32 handle, uintptr_t *at) { s(9, u32(handle)); *at = 0x7'0123'4567ull + handle * 0x1000ull; return 16; }
} // namespace

namespace AmdGpu {
struct FakeLiverpool {
    static constexpr u32 NumComputePipes = Liverpool::NumComputePipes, NumQueuesPerPipe = Liverpool::NumQueuesPerPipe;
    static constexpr u32 NumComputeRings = Liverpool::NumComputeRings;
    Side &side = sides[0];
    Common::SlotVector<Queue> asc_queues{};
    void SubmitGfx(std::span<const u32> draw, std::span<const u32> constant) { Submit(side, draw, constant); }
    void SubmitAsc(u32 ring, std::span<const u32> at) { side(2, ring, at.data(), at.size()); }
    void SubmitDone() { side(3); }
    bool IsGpuIdle() { side(4); return idle; }
};
} // namespace AmdGpu
namespace Vulkan {
struct FakePresenter { FakePresenter(Frontend::WindowSDL &, AmdGpu::FakeLiverpool *) {} };
namespace FakeLowLatency {
void FrameSubmitting() { sides[0](10, 0); }
void FrameSubmitted() { sides[0](10, 1); }
void FrameNotSubmitted() { sides[0](10, 2); }
} // namespace FakeLowLatency
} // namespace Vulkan
namespace Libraries::FakeVideoOut {
s32 sceVideoOutSubmitEopFlip(s32 handle, u32 buffer, u32 mode, s64 argument, void **) { return Flip(sides[0], handle, buffer, mode, argument); }
s32 sceVideoOutGetBufferLabelAddress(s32 handle, uintptr_t *at) { return Labels(sides[0], handle, at); }
} // namespace Libraries::FakeVideoOut
namespace Platform {
struct FakeIrqC {
    static FakeIrqC *Instance() { static FakeIrqC one; return &one; }
    void Register(InterruptId id, IrqHandler, void *) { sides[0](11, u32(id), 1); }
    void Unregister(InterruptId id, void *) { sides[0](11, u32(id), 0); }
};
} // namespace Platform

#define Liverpool FakeLiverpool
#define liverpool fake_liverpool
#define Presenter FakePresenter
#define presenter fake_presenter
#define LowLatency FakeLowLatency
#define VideoOut FakeVideoOut
#define IrqC FakeIrqC
#include "core/libraries/gnmdriver/gnmdriver.cpp"

#define REF extern "C" __declspec(dllexport)
namespace {
using namespace Libraries::GnmDriverTest;
AmdGpu::FakeLiverpool *Mine() { static AmdGpu::FakeLiverpool one{.side = sides[1]}; return &one; }
void DoorSubmit(const u32 *a, u64 n, const u32 *b, u64 m) { Submit(sides[1], {a, n}, {b, m}); }
void DoorRing(u32 ring, const u32 *at, u64 n) { Mine()->SubmitAsc(ring, {at, n}); }
void DoorDone() { Mine()->SubmitDone(); }
u32 DoorIdle() { return Mine()->IsGpuIdle(); }
u32 DoorNew(VAddr ring, u32 *read_ptr, u32 words, u32 pipe) { return Mine()->asc_queues.insert(ring, read_ptr, words, pipe).index; }
void DoorFree(u32 queue) { Mine()->asc_queues.erase(Common::SlotId{queue}); }
Queue *DoorAt(u32 queue) { return &Mine()->asc_queues[Common::SlotId{queue}]; }
s32 DoorFlip(s32 handle, u32 buffer, u32 mode, s64 argument) { return Flip(sides[1], handle, buffer, mode, argument); }
s32 DoorLabels(s32 handle, uintptr_t *at) { return Labels(sides[1], handle, at); }
void DoorFrame(u32 what) { sides[1](10, what); }
void DoorInterrupt(u64 id, void *, u32 on) { sides[1](11, u32(id), on); }
const void *const doors[] = {
    (void *)DoorSubmit, (void *)DoorRing, (void *)DoorDone, (void *)DoorIdle, (void *)DoorNew, (void *)DoorFree,
    (void *)DoorAt, (void *)DoorFlip, (void *)DoorLabels, (void *)DoorFrame, (void *)DoorInterrupt,
};
// The original's function in the C convention of this DLL.
template <auto F> struct Door;
template <class R, class... A, R(PS4_SYSV_ABI *F)(A...)> struct Door<F> { static R call(A... a) { return F(a...); } };
#define D(name) (void *)Door<&sceGnm##name>::call
// In the order of FUNCTIONS in gnm.blood.
void *const functions[] = {
    D(SetPsShader), D(UpdatePsShader), D(SetVsShader), D(UpdateVsShader), D(SetEsShader), D(SetGsShader), D(UpdateGsShader),
    D(SetHsShader), D(UpdateHsShader), D(SetLsShader), D(SetCsShader), D(DrawInitDefaultHardwareState200),
    D(DispatchInitDefaultHardwareState), D(InsertSetMarker), D(InsertPushMarker), D(InsertPushColorMarker), D(InsertPopMarker),
    D(InsertWaitFlipDone), D(SubmitAndFlipCommandBuffers), D(SubmitCommandBuffers), D(SubmitDone), D(AreSubmitsAllowed),
    D(DingDong), D(MapComputeQueue), D(MapComputeQueueWithPriority), D(UnmapComputeQueue), D(AddEqEvent), D(DeleteEqEvent),
    D(GetEqEventType), D(GetTheTessellationFactorRingBufferBaseAddress), D(LogicalCuMaskToPhysicalCuMask),
    D(LogicalCuIndexToPhysicalCuIndex), D(IsUserPaEnabled), D(DriverCaptureInProgress), D(DriverTriggerCapture),
    D(ValidateCommandBuffers), D(FlushGarlic), D(DebugHardwareStatus), D(GetEqTimeStamp), D(InsertSetColorMarker),
    D(RequestFlipAndSubmitDone), D(SetGsRingSizes), D(SetupMipStatsReport), D(RequestMipStatsReportAndReset),
    D(DisableMipStatsReport),
};
} // namespace
REF void *ref_gnm_function(u32 i) { return functions[i]; }
REF const void *ref_gnm_doors() { return doors; }
REF u64 *ref_gnm_log(u32 side, const u8 *base) {
    if (base) sides[side].base = base;
    if (!fake_liverpool) fake_liverpool = std::make_unique<AmdGpu::FakeLiverpool>();
    return &sides[side].n;
}
REF void ref_gnm_world(u32 gpu_idle, s32 flips, s32 sdk) { idle = gpu_idle; flip_result = flips; sdk_version = sdk; }
REF void ref_gnm_idle() { ResetSubmissionLock(Platform::InterruptId::GpuIdle); }
// `n` draws' worth of shaders, without a change of convention for each.
REF void ref_gnm_shaders(u32 *cmd, const u32 *ps, const u32 *vs, u64 n) {
    for (u64 i = 0; i < n; ++i) { sceGnmSetVsShader(cmd, 0x1d, vs, 0); sceGnmSetPsShader(cmd + 0x40, 0x28, ps); }
}
