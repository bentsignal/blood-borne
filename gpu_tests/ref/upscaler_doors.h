// The whole table of gpu/upscaler_doors.blood for ref/upscaler.cpp, whose world is the original's: there Blood's
// upscaler calls C++'s scheduler, textures, camera and scene targets.
#pragma once
#include <memory>
#include <string>
#include "video_core/renderer_vulkan/vk_common.h" // first: it sets how the SDKs' headers get vulkan.h
#include "bbport_toggles.h"
#include "ffx_vk_portable.h"
#include "bbport_settings.h"
#include "video_core/renderer_vulkan/ui_composition.h"
#include "video_core/renderer_vulkan/vk_camera_motion.h"
#include "video_core/renderer_vulkan/vk_frame_capture.h"
#include "video_core/renderer_vulkan/vk_frame_generation.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_temporal_upscaler.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {
namespace UpscalerDoors {
// Blood's own structures for the SDK's.
static_assert(sizeof(Fsr4Upscaler::Image) == 32 && sizeof(Fsr4Upscaler::Frame) == 184);
static_assert(offsetof(Fsr4Upscaler::Image, format) == 24 && offsetof(Fsr4Upscaler::Frame, jitter) == 148);
static_assert(offsetof(Fsr4Upscaler::Frame, sharpness) == 172 && offsetof(Fsr4Upscaler::Frame, hdr) == 179);
static_assert(sizeof(FfxVkPortableDeviceInfo) == 104 && sizeof(FfxVkPortableUpscaleCreateInfo) == 24);
static_assert(sizeof(FfxVkPortableImage) == 48 && sizeof(FfxVkPortableUpscaleDispatchInfo) == 432);
static_assert(sizeof(SceneTargets::Target) == 24 && offsetof(SceneTargets::Target, layout) == 16);
static_assert(sizeof(TemporalUpscaler::Target) == 24 && sizeof(TemporalUpscaler::Display) == 24);
static_assert(sizeof(vk::UniqueImageView) == 32 && sizeof(vk::UniquePipeline) == 32 && sizeof(vk::UniqueSampler) == 32);

static_assert(sizeof(Dlss::Resource) == 32 && sizeof(Dlss::Frame) == 152 && sizeof(Dlss::FeatureDesc) == 24);
static_assert(offsetof(Dlss::Resource, format) == 16 && offsetof(Dlss::Frame, sharpness) == 144);
static_assert(sizeof(FrameGenCamera) == 256 && offsetof(FrameGenCamera, view_to_world) == 16);
static_assert(offsetof(FrameGenCamera, view_to_clip) == 64 && offsetof(FrameGenCamera, has_world_camera) == 13);

// What a command recorded later brings with it.
using Words = std::array<u64, 12>;
inline Words Take(const u64 *words) {
    Words all;
    std::memcpy(all.data(), words, sizeof(all));
    return all;
}

inline void DeferPriority(Scheduler *s, void (*f)(const u64 *), const u64 *words) {
    s->DeferPriorityOperation([f, all = Take(words)] { f(all.data()); });
}

// ---- scheduler, runtime, textures
inline u64 Commands(Scheduler *s) { return u64(VkCommandBuffer(s->CommandBuffer())); }
inline void EndRendering(Scheduler *s) { s->EndRendering(); }
inline void Finish(Scheduler *s) { s->Finish(); }
inline void WaitSubmitted(Scheduler *s) { s->WaitSubmitted(); }
inline void Record(Scheduler *s, void (*f)(const u64 *, VkCommandBuffer), const u64 *words) {
    s->Record([f, all = Take(words)](vk::CommandBuffer cmdbuf) { f(all.data(), cmdbuf); });
}
inline void Defer(Scheduler *s, void (*f)(const u64 *), const u64 *words) {
    s->DeferOperation([f, all = Take(words)] { f(all.data()); });
}
inline void InvalidateState(Scheduler *s) { s->GetDynamicState().Invalidate(); }
inline void Transit(Runtime *r, VideoCore::Image *image, u32 layout, u64 stage, u64 access) {
    r->Transit(image, vk::ImageLayout(layout), vk::PipelineStageFlags2(stage), vk::AccessFlags2(access));
}
inline void FlushBarriers(Runtime *r) { r->FlushBarriers(); }
inline VideoCore::Image *GetImage(VideoCore::TextureCache *t, u32 id) { return &t->GetImage(VideoCore::ImageId{id}); }
inline void ImageCreate(VideoCore::UniqueImage *image, const vk::ImageCreateInfo *info) { image->Create(*info); }
inline void ImageDestroy(VideoCore::UniqueImage *image) { image->Destroy(); }

// ---- camera, scene, UI
inline float Near(const CameraMotion *c) { return c->Near(); }
inline float Far(const CameraMotion *c, float otherwise) { return c->FarPlane(otherwise); }
inline float VerticalFov(const CameraMotion *c) { return c->VerticalFov(); }
inline void TaaDepth(const CameraMotion *c, float *out) {
    const auto all = c->TaaDepthParameters();
    std::memcpy(out, &all, sizeof(all));
}
inline void RecordMotion(CameraMotion *c, VkCommandBuffer cmdbuf, VkImageView depth, VkImageView motion, u32 w, u32 h) {
    c->RecordMotion(cmdbuf, depth, motion, w, h);
}
inline u64 ObjectView(const CameraMotion *c, u32 w, u32 h) { return u64(VkImageView(c->ObjectMotionView(w, h))); }
inline u64 ObjectImage(const CameraMotion *c, u32 w, u32 h) { return u64(VkImage(c->ObjectMotionImage(w, h))); }
inline void Camera(const CameraMotion *c, FrameGenCamera *out) {
    out->has_world_camera = c->WorldCamera(out->view_to_world);
    out->has_matrices = c->ClipTransforms(out->view_to_clip, out->clip_to_prev_clip, out->prev_clip_to_clip);
}
inline void SetSize(SceneTargets *t, u32 w, u32 h) { t->SetSize({w, h}); }
inline u32 EligibleScene(const SceneTargets *t, const VideoCore::Image *image) { return t->EligibleScene(*image); }
// `ask`: format, stage, access. `out`: SceneTargets::Target.
inline void Read(SceneTargets *t, u32 id, const u64 *ask, SceneTargets::Target *out) {
    VideoCore::ImageViewInfo info;
    info.format = vk::Format(ask[0]);
    *out = t->Read(VideoCore::ImageId{id}, info, vk::PipelineStageFlags2(ask[1]), vk::AccessFlags2(ask[2]));
}
inline u32 IsDisplay(u64 address) { return FrameCapture::IsDisplayBuffer(address); }
inline u32 CanvasWidth() { return UiComposition::Canvas()[0]; }
inline float StageScale() { return UiComposition::StageScale(); }
// `hashed`: one key for each label.
inline void Mark(u64 key, const char *label, u32 hashed) {
    if (auto *profiler = GpuProfiler::Get()) {
        profiler->Mark(hashed ? key ^ std::hash<std::string_view>{}(label) : key, [label] { return std::string{label}; });
    }
}
// ---- DLSS, frame generation
inline Dlss *DlssGet() { return Dlss::Get(); }
inline u32 DlssAvailable(const Dlss *d) { return d->Available(); }
inline const char *DlssProblem(const Dlss *d) {
    static std::string problem;
    problem = d->Problem();
    return problem.c_str();
}
inline int DlssQuality(float scale) { return Dlss::QualityForScale(scale); }
inline u32 DlssHas(const Dlss *d, const Dlss::FeatureDesc *desc) { return d->HasFeature(*desc); }
inline u32 DlssCreate(Dlss *d, VkCommandBuffer cmdbuf, const Dlss::FeatureDesc *desc) { return d->CreateFeature(cmdbuf, *desc); }
inline u32 DlssEvaluate(Dlss *d, VkCommandBuffer cmdbuf, const Dlss::Frame *frame) { return d->Evaluate(cmdbuf, *frame); }
inline void DlssRelease(Dlss *d) { d->ReleaseFeature(); }
inline u32 GenWanted(const FrameGenerator *g) { return g->Wanted(); }
inline u64 GenBegin(FrameGenerator *g, VkCommandBuffer cmdbuf, VkImageView depth, u32 w, u32 h) {
    return u64(VkImageView(g->BeginCapture(cmdbuf, depth, w, h)));
}
inline void GenEnd(FrameGenerator *g, VkCommandBuffer cmdbuf, const std::array<float, 2> *jitter, u32 valid, const FrameGenCamera *camera) {
    g->EndCapture(cmdbuf, *jitter, valid != 0, *camera);
}
// `picture`: image, format, width, height.
inline void GenHudless(FrameGenerator *g, VkCommandBuffer cmdbuf, const u64 *picture) {
    g->CaptureHudless(cmdbuf, VkImage(picture[0]), vk::Format(picture[1]), u32(picture[2]), u32(picture[3]));
}

// ---- FSR 4
inline Fsr4Upscaler *Fsr4New(const Instance *i, Scheduler *s, u32 refresh) { return new Fsr4Upscaler(*i, *s, refresh != 0); }
inline void Fsr4Free(Fsr4Upscaler *f) { delete f; }
inline u32 Fsr4Record(Fsr4Upscaler *f, Fsr4Upscaler::Frame *frame) { return f->Record(*frame); }
inline void Fsr4Release(Fsr4Upscaler *f, VkCommandBuffer cmdbuf) { f->ReleaseOutput(cmdbuf); }
inline const char *Fsr4Problem(const Fsr4Upscaler *f) { return f->Problem(); }
inline u32 Fsr4Fatal(const Fsr4Upscaler *f) { return f->Fatal(); }
inline const u64 *All() {
    static u64 doors[47];
    doors[0] = u64(&runtime_disabled_optimizations);
    doors[7] = u64(&DeferPriority);
    doors[28] = u64(&Mark);
    // Blood's own but with BB_TEST_FSR4=c++.
    static const bool original = [] { const char *v = std::getenv("BB_TEST_FSR4"); return v && !std::strcmp(v, "c++"); }();
    u64 *fsr4 = doors + 29;
    for (u64 door : {u64(&Fsr4New), u64(&Fsr4Free), u64(&Fsr4Record), u64(&Fsr4Release), u64(&Fsr4Problem), u64(&Fsr4Fatal)}) *fsr4++ = original ? door : 0;
    u64 *at = doors + 1;
    for (u64 door : {u64(&Commands), u64(&EndRendering), u64(&Finish), u64(&WaitSubmitted), u64(&Record), u64(&Defer)}) *at++ = door;
    at = doors + 8;
    for (u64 door : {u64(&InvalidateState), u64(&Transit), u64(&FlushBarriers), u64(&GetImage), u64(&ImageCreate), u64(&ImageDestroy)}) *at++ = door;
    at = doors + 14;
    for (u64 door : {u64(&Near), u64(&Far), u64(&VerticalFov), u64(&TaaDepth), u64(&RecordMotion), u64(&ObjectView), u64(&ObjectImage), u64(&Camera),
             u64(&SetSize), u64(&EligibleScene), u64(&Read), u64(&IsDisplay), u64(&CanvasWidth), u64(&StageScale)}) *at++ = door;
    at = doors + 35;
    for (u64 door : {u64(&DlssGet), u64(&DlssAvailable), u64(&DlssProblem), u64(&DlssQuality), u64(&DlssHas), u64(&DlssCreate), u64(&DlssEvaluate),
             u64(&DlssRelease), u64(&GenWanted), u64(&GenBegin), u64(&GenEnd), u64(&GenHudless)}) *at++ = door;
    // Blood's own but with BB_TEST_DLSS=c++. The frame generator in upscaler.cpp's world is C++'s.
    static const bool original_dlss = [] { const char *v = std::getenv("BB_TEST_DLSS"); return v && !std::strcmp(v, "c++"); }();
    if (!original_dlss) std::fill_n(doors + 35, 8, 0);
    return doors;
}
} // namespace UpscalerDoors
} // namespace Vulkan
