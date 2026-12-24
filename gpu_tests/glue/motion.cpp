// The functions of CameraMotion, ObjectMotion and SceneTargets that only the tests' C++ calls now (gpu_tests/ref/motion.cpp
// is the same source with the original's and with these). host/quick.sh links it into the bbhost.dll of these tests.
#include "port_gpu.h"
#include "bbport_settings.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/renderer_vulkan/vk_camera_motion.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_object_motion.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {
BLOOD(float, gpu_camera_value, (const CameraMotion *, u32 what, float fallback))
BLOOD(u32, gpu_camera_matrices, (const CameraMotion *, u32 what, void *, void *, void *))
BLOOD(void, gpu_camera_record, (CameraMotion *, VkCommandBuffer, VkImageView depth, VkImageView motion, u32 width, u32 height))
BLOOD(u32, gpu_camera_constants, (const CameraMotion *, const float *))
BLOOD(void, gpu_camera_take, (CameraMotion *, const float *))
BLOOD(void, gpu_camera_display, (CameraMotion *, u32 frame))
BLOOD(void, gpu_object_frame, (ObjectMotion *, u32 statistics))
BLOOD(u32, gpu_object_draw, (ObjectMotion *, const Motion::Draw *, u64 tick))
BLOOD(void, gpu_object_report, (ObjectMotion *))
BLOOD(void, gpu_object_bind, (ObjectMotion *, VkPipelineLayout))
BLOOD(void, gpu_object_attach, (ObjectMotion *, void *attachment, u32 width, u32 height))
BLOOD(u32, gpu_object_attached, (ObjectMotion *, void *attachment, u32 width, u32 height))
BLOOD(VkImageView, gpu_object_read, (ObjectMotion *, VkCommandBuffer, u32 width, u32 height, bool *valid))
BLOOD(VkImage, gpu_object_image, (const ObjectMotion *, u32 width, u32 height))
BLOOD(void, gpu_object_collect, (ObjectMotion *))
BLOOD(u32, gpu_scene_eligible, (const SceneTargets *, const VideoCore::Image *))
BLOOD(u64, gpu_scene_proxy_size, (const SceneTargets *, const VideoCore::Image *, u32 level))
BLOOD(u32, gpu_scene_set_size, (SceneTargets *, u32 width, u32 height))
BLOOD(void, gpu_scene_resolve_all, (SceneTargets *))
BLOOD(void, gpu_scene_attachment, (SceneTargets *, u32 id, VideoCore::Image *, const VideoCore::ImageViewInfo *, SceneTargets::Target *))
BLOOD(u32, gpu_scene_attached, (SceneTargets *, VideoCore::Image *, const VideoCore::ImageViewInfo *, SceneTargets::Target *))
BLOOD(void, gpu_scene_read, (SceneTargets *, u32 id, VideoCore::Image *, const VideoCore::ImageViewInfo *, u64 stages, u64 access, SceneTargets::Target *))
BLOOD(u32, gpu_scene_current, (const SceneTargets *, const VideoCore::Image *, u32 level, u32 levels))
BLOOD(u32, gpu_scene_prepare, (SceneTargets *, const VideoCore::Image *, u32 level))
BLOOD(u32, gpu_scene_sample, (SceneTargets *, const VideoCore::Image *, const VideoCore::ImageViewInfo *, SceneTargets::Target *))
BLOOD(u32, gpu_scene_sampled, (SceneTargets *, const VideoCore::Image *, const VideoCore::ImageViewInfo *, SceneTargets::Target *))

bool CameraMotion::WorldCamera(std::array<float, 12> &inverse_view) const noexcept {
    return gpu_camera_matrices(this, 0, inverse_view.data(), nullptr, nullptr);
}
bool CameraMotion::ClipTransforms(std::array<float, 16> &view_to_clip, std::array<float, 16> &forward, std::array<float, 16> &back) const noexcept {
    return gpu_camera_matrices(this, 1, view_to_clip.data(), forward.data(), back.data());
}
std::array<std::array<float, 4>, 3> CameraMotion::TaaDepthParameters() const noexcept {
    std::array<std::array<float, 4>, 3> out;
    gpu_camera_matrices(this, 2, out.data(), nullptr, nullptr);
    return out;
}
float CameraMotion::VerticalFov() const noexcept { return gpu_camera_value(this, 0, 0); }
float CameraMotion::Near() const noexcept { return gpu_camera_value(this, 1, 0); }
float CameraMotion::FarPlane(float fallback) const noexcept { return gpu_camera_value(this, 2, fallback); }
vk::ImageView CameraMotion::ObjectMotionView(u32 width, u32 height) const noexcept {
    return object_motion ? object_motion->CurrentView(width, height) : vk::ImageView{};
}
vk::Image CameraMotion::ObjectMotionImage(u32 width, u32 height) const noexcept {
    return object_motion && object_motion->Enabled() ? object_motion->Image(width, height) : vk::Image{};
}
void CameraMotion::RecordMotion(vk::CommandBuffer cmd, vk::ImageView depth, vk::ImageView motion, u32 width, u32 height) {
    gpu_camera_record(this, cmd, depth, motion, width, height);
}
void CameraMotion::OnConstants(const float *data) {
    if (gpu_camera_constants(this, data)) gpu_camera_take(this, data);
}
void CameraMotion::OnGBufferPass(VideoCore::ImageId depth) { depth_id = depth; }
void CameraMotion::OnDisplayPass(VideoCore::ImageId frame) { gpu_camera_display(this, frame.index); }


void ObjectMotion::OnFrameStart() { gpu_object_frame(this, BbStats::enabled); }
void ObjectMotion::BindParameters(vk::PipelineLayout layout) {
    if (params_set) gpu_object_bind(this, layout);
}
u32 ObjectMotion::PrepareDraw(const DrawInfo &draw) {
    if (!enabled) return 0;
    const u32 index = gpu_object_draw(this, &draw, scheduler.CurrentTick());
    if (index >> 31) gpu_object_report(this);
    return index & 0x7fffffff;
}
void ObjectMotion::CollectRetiredImages() { gpu_object_collect(this); }
void ObjectMotion::Attach(RenderState &state, u32 width, u32 height) {
    constexpr u32 slot = Shader::MotionVectors::Output;
    auto *at = &state.color_attachments[slot];
    if (!gpu_object_attached(this, at, width, height)) gpu_object_attach(this, at, width, height);
    state.num_color_attachments = std::max<u16>(state.num_color_attachments, slot + 1);
}
vk::ImageView ObjectMotion::View() const noexcept { return view ? *view : vk::ImageView{}; }
vk::Image ObjectMotion::Image(u32 width, u32 height) const noexcept { return gpu_object_image(this, width, height); }
vk::ImageView ObjectMotion::PrepareRead(vk::CommandBuffer cmd, u32 width, u32 height, bool &valid) {
    return gpu_object_read(this, cmd, width, height, &valid);
}


bool SceneTargets::Eligible(const VideoCore::Image &image) const { return gpu_scene_eligible(this, &image); }
bool SceneTargets::EligibleScene(const VideoCore::Image &image) const {
    return image.info.size.width == 1920 && image.info.size.height == 1080 && Eligible(image);
}
SceneResolution::Size SceneTargets::ProxySize(const VideoCore::Image &image, u32 level) const {
    const u64 size = gpu_scene_proxy_size(this, &image, level);
    return {u32(size), u32(size >> 32)};
}
bool SceneTargets::SetSize(SceneResolution::Size next) { return gpu_scene_set_size(this, next.width, next.height); }
void SceneTargets::ResolveAll() { gpu_scene_resolve_all(this); }
SceneTargets::Target SceneTargets::Attachment(VideoCore::ImageId id, const VideoCore::ImageViewInfo &info) {
    Target out;
    auto *image = lookup(id, 0);
    if (!gpu_scene_attached(this, image, &info, &out)) gpu_scene_attachment(this, id.index, image, &info, &out);
    return out;
}
SceneTargets::Target SceneTargets::Read(VideoCore::ImageId id, const VideoCore::ImageViewInfo &info, vk::PipelineStageFlags2 stages, vk::AccessFlags2 access) {
    Target out;
    gpu_scene_read(this, id.index, lookup(id, 0), &info, VkPipelineStageFlags2(stages), VkAccessFlags2(access), &out);
    return out;
}
bool SceneTargets::ProxyCurrent(const VideoCore::Image &image, u32 level, u32 levels) const {
    // Before the crossing: most images have none.
    return !copying && image.scene_proxy && gpu_scene_current(this, &image, level, levels);
}
vk::ImageLayout SceneTargets::PrepareSample(const VideoCore::Image &image, u32 level) { return vk::ImageLayout(gpu_scene_prepare(this, &image, level)); }
std::optional<SceneTargets::Target> SceneTargets::SampleProxy(const VideoCore::Image &image, const VideoCore::ImageViewInfo &info) {
    Target out;
    if (copying || !image.scene_proxy) return std::nullopt;
    const u32 ready = gpu_scene_sampled(this, &image, &info, &out);
    if (!ready || ready == 2 && !gpu_scene_sample(this, &image, &info, &out)) return std::nullopt;
    return out;
}


BLOOD(u32, gpu_scene_tracks, (const SceneTargets *, u64 uid))
extern u32 (*motion_tracks)(const SceneTargets *, u64 uid);
__attribute__((constructor)) static void Track() { motion_tracks = [](const SceneTargets *s, u64 uid) { return gpu_scene_tracks(s, uid); }; }
} // namespace Vulkan
