// One side of gpu_tests/pipeline_cache.blood: the original (pipeline_cache.cpp), or the glue with Blood behind it
// (pipeline_cache_blood.cpp).
#pragma once
#include "video_core/amdgpu/liverpool.h"
#include "video_core/renderer_vulkan/vk_draw_prep.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
struct CacheSide {
    void *(*make)(const Vulkan::Instance &, Vulkan::Scheduler &, AmdGpu::Liverpool *, u32 shift);
    void (*drop)(void *);
    const Vulkan::GraphicsPipeline *(*graphics)(void *, Vulkan::DrawIndirectParams, const Vulkan::PreparedDraw *);
    const Vulkan::ComputePipeline *(*compute)(void *);
    void (*warm_up_motion)(void *);
    const Shader::Profile &(*profile)(void *);
    const Vulkan::PreparedDraw *(*used)(void *);
    /// What a worker finds for these registers. What it points to stays until the next call; false: nothing.
    bool (*prepare)(void *, AmdGpu::Regs &, Vulkan::PreparedDraw &);
};
extern const CacheSide blood_cache;
/// Closes Blood's files, which writes them.
void BloodCacheFilesClose();
/// Blood's handler for faults in walkers.
bool BloodCacheFault(void *context, void *address);
/// The auxiliary shaders by Blood.
void BloodCacheAuxiliary(u32 kind, const Shader::RuntimeInfo &runtime, std::vector<u32> &out);
/// The vertex buffers of a prepared draw, for `attributes`.
void PreparedVertex(Vulkan::PreparedDraw &, const Shader::Info *, std::span<const Shader::Gcn::VertexAttribute> attributes);
/// The device of pipelines.cpp.
Vulkan::Instance &PipelinesDevice();
/// Where the object motion's buffers are, for Blood's shaders.
void BloodCacheMotion(bool storage, u64 params, u64 positions);
