// vk_camera_motion.cpp, vk_object_motion.cpp and vk_scene_resolution.cpp are Blood (gpu/camera_motion.blood,
// gpu/object_motion.blood, gpu/scene_targets.blood), which works in the memory of these three classes. Left here: how
// the rasterizer makes them, their shaders, and what the C++ that is left calls.
#include <new>
#include "bbport_motion_ui.h"
#include "bbport_settings.h"
#include "port_gpu.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/host_shaders/camera_motion_comp.h"
#include "video_core/host_shaders/camera_motion_debug_comp.h"
#include "video_core/host_shaders/depth_resample_frag.h"
#include "video_core/host_shaders/depth_stencil_bits_frag.h"
#include "video_core/host_shaders/depth_stencil_resample_frag.h"
#include "video_core/host_shaders/fs_tri_vert.h"
#include "video_core/renderer_vulkan/vk_camera_motion.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_object_motion.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {
struct SpirV { const void *code; u64 bytes; };
BLOOD(void, gpu_camera_open, (CameraMotion *, const void *motion, u64 motion_bytes, const void *debug, u64 debug_bytes))
BLOOD(void, gpu_camera_close, (CameraMotion *))
BLOOD(u32, gpu_object_open, (ObjectMotion *, u32 wanted, u32 ssbo, u64 *addresses))
BLOOD(void, gpu_object_close, (ObjectMotion *))
BLOOD(void, gpu_pcache_motion, (u32 storage, u64 params, u64 positions))
BLOOD(void, gpu_scene_open, (SceneTargets *, const SpirV *, u32 stencil_export, VideoCore::TextureCache *, VideoCore::Image *(*lookup)(SceneTargets *, u32 id, u64 uid)))
BLOOD(void, gpu_scene_close, (SceneTargets *))
BLOOD(void, gpu_scene_native, (SceneTargets *, VideoCore::Image *, u64 access))

CameraMotion::CameraMotion(const Instance &i, Scheduler &s, VideoCore::TextureCache &t, Runtime &r)
    : instance{i}, scheduler{s}, texture_cache{t}, runtime{r} {
    gpu_camera_open(this, CAMERA_MOTION_COMP, sizeof(CAMERA_MOTION_COMP), CAMERA_MOTION_DEBUG_COMP, sizeof(CAMERA_MOTION_DEBUG_COMP));
}
CameraMotion::~CameraMotion() { gpu_camera_close(this); }

static u32 OpenObjectMotion(ObjectMotion *motion, u32 ssbo) {
    using Shared = Shader::MotionVectors;
    auto &settings = BbSettings::Get();
    Shared::storage_buffers = false;
    gpu_pcache_motion(false, Shared::params_address, Shared::positions_address);
    settings.object_motion_unavailable = nullptr;
    u64 addresses[2]{};
    const u32 result = gpu_object_open(motion, settings.object_motion && settings.upscaler != BbSettings::UpscalerOff, ssbo, addresses);
    const u32 reason = result & 15;
    if (reason <= MotionUi::Buffers) settings.object_motion_unavailable = MotionUi::Text(MotionUi::TextId(reason));
    if (reason == 8) {
        Shared::storage_buffers = result & 16;
        Shared::params_address = addresses[0];
        Shared::positions_address = addresses[1];
        gpu_pcache_motion(Shared::storage_buffers, addresses[0], addresses[1]);
    }
    return result;
}
ObjectMotion::ObjectMotion(const Instance &i, Scheduler &s) : instance{i}, scheduler{s} { OpenObjectMotion(this, 2); }
ObjectMotion::ObjectMotion(const Instance &i, Scheduler &s, bool ssbo) : instance{i}, scheduler{s} { OpenObjectMotion(this, ssbo); }
ObjectMotion::~ObjectMotion() { gpu_object_close(this); }

// A test looks the images up itself; the texture cache is Blood's.
template <auto lookup> struct OpenScene {
    friend VideoCore::Image *SceneLookup(SceneTargets *s, u32 id, u64 uid) { return (s->*lookup)(id, uid); }
};
VideoCore::Image *SceneLookup(SceneTargets *, u32, u64);
template struct OpenScene<&SceneTargets::lookup>;
static void OpenScenes(SceneTargets *targets, const Instance &instance, VideoCore::TextureCache *textures) {
    const SpirV code[] = {{FS_TRI_VERT, sizeof(FS_TRI_VERT)}, {DEPTH_RESAMPLE_FRAG, sizeof(DEPTH_RESAMPLE_FRAG)},
        {DEPTH_STENCIL_RESAMPLE_FRAG, sizeof(DEPTH_STENCIL_RESAMPLE_FRAG)}, {DEPTH_STENCIL_BITS_FRAG, sizeof(DEPTH_STENCIL_BITS_FRAG)}};
    gpu_scene_open(targets, code, instance.IsShaderStencilExportSupported(), textures, &SceneLookup);
}
SceneTargets::SceneTargets(const Instance &i, Scheduler &s, Runtime &r, VideoCore::TextureCache &t)
    : instance{i}, scheduler{s}, runtime{r}, lookup{[&t](VideoCore::ImageId id, u64 uid) { return t.TryGetImage(id, uid); }} {
    runtime.scene_targets = this;
    OpenScenes(this, instance, &t);
}
SceneTargets::SceneTargets(const Instance &i, Scheduler &s, Runtime &r, Lookup get)
    : instance{i}, scheduler{s}, runtime{r}, lookup{std::move(get)} {
    runtime.scene_targets = this;
    OpenScenes(this, instance, nullptr);
}
SceneTargets::~SceneTargets() {
    gpu_scene_close(this);
    runtime.scene_targets = nullptr;
}
void SceneTargets::NativeAccess(VideoCore::Image &image, vk::AccessFlags2 access) {
    if (copying || !image.scene_proxy) return; // most images never had a proxy
    gpu_scene_native(this, &image, u64(VkAccessFlags2(access)));
}
} // namespace Vulkan

