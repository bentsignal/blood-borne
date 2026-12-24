// What the pipelines' C++ gives gpu/pipelines.blood. gpu_tests/ref/pipelines.cpp fills the same structures from the
// original's objects.
#pragma once
#include "shader_recompiler/info.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"

namespace Vulkan {

// Blood has the numbers: PIPE_JOB_... in gpu/pipelines.blood.
struct PipelineJob {
    VkDevice device;
    VkPipelineCache cache;
    const void *key;
    void *sdata;
    const void *stages[6];
    const u32 *flat[6];
    VkShaderModule modules[6];
    const void *runtimes;
    const void *instance;
    u32 (*supported_format)(const void *instance, u32 format, u64 flags);
    u32 (*format_supported)(const void *instance, u32 format, u64 flags);
    u64 motion_params, motion_positions;
    u32 caps, color_counts, depth_counts, max_push;
    u32 flags;
    u32 rate[2];
    // Blood's answers.
    u32 uses_push;
    VkDescriptorSetLayout desc_layout, motion_layout;
    VkPipelineLayout layout;
    VkPipeline pipeline;
};
static_assert(sizeof(PipelineJob) == 288);

enum : u32 { JobPreloading = 1, JobClipDiscard = 2, JobClipEmulation = 4, JobMotionStorage = 8 };
// What `prepare` asks the emitters for.
enum : u32 { WantRectTcs = 1, WantQuadTcs = 2, WantTes = 4, WantDiscard = 8 };

inline void FillInstance(PipelineJob &job, const Instance &instance) {
    job.device = instance.GetDevice();
    job.instance = &instance;
    job.supported_format = [](const void *i, u32 format, u64 flags) {
        return u32(static_cast<const Instance *>(i)->GetSupportedFormat(vk::Format(format), vk::FormatFeatureFlags2(flags)));
    };
    job.format_supported = [](const void *i, u32 format, u64 flags) {
        return u32(static_cast<const Instance *>(i)->IsFormatSupported(vk::Format(format), vk::FormatFeatureFlags2(flags)));
    };
    const bool caps[] = {instance.IsDepthClipEnableSupported(), instance.IsProvokingVertexSupported(), instance.IsDepthClipControlSupported(),
                         instance.IsDepthBoundsSupported(), instance.IsDynamicColorWriteMaskSupported(), instance.IsVertexInputDynamicState(),
                         instance.IsSubgroupSize64Supported(), instance.IsMixedDepthSamplesSupported(), instance.IsLogicOpSupported(),
                         instance.IsExtendedDynamicState3Supported(), instance.IsPipelineShadingRateEnabled()};
    job.caps = 0;
    for (u32 i = 0; i < std::size(caps); ++i) job.caps |= u32(caps[i]) << i;
    job.color_counts = u32(instance.GetColorSampleCounts());
    job.depth_counts = u32(instance.GetDepthSampleCounts());
    job.max_push = instance.MaxPushDescriptors();
}

inline void FillStage(PipelineJob &job, u32 i, const Shader::Info *stage) {
    job.stages[i] = stage;
    job.flat[i] = stage ? stage->FlatUserData().data() : nullptr;
}

// One call of GetVertexInputs: PIPE_INPUTS_... in Blood.
struct VertexInputsJob {
    const Shader::Gcn::VertexAttribute *attributes;
    const u32 *user_data;
    void *out_attributes, *out_bindings, *out_divisors, *out_buffers;
    bool (*read)(void *to, u64 from, u64 size);
    u32 count, second, step_rate_0, step_rate_1;
    u32 table[256 + 4];
};
static_assert(offsetof(VertexInputsJob, table) == 72 && sizeof(Shader::Gcn::VertexAttribute) == 9);
// A user data register that Blood takes for "no pointer".
static_assert(Shader::IR::NumScalarRegs == 104);

// The doors of Pipeline::BindResources and of the copy shader into the scheduler. `room` lends memory that lives until the
// function recorded by `record` has run with it.
struct RecordDoors {
    u8 *(*room)(void *scheduler, u64 bytes);
    void (*record)(void *scheduler, void (*run)(void *at, VkCommandBuffer cmdbuf), void *at);
    void (*bound)(void *at, VkCommandBuffer cmdbuf);
};
// Pipeline::BindResources, in Blood bind_resources: slices with their lengths, then the last two's addresses. Returns the
// infos it takes; with fewer the copy is not whole.
struct Bound {
    VkPipelineLayout layout;
    VkDescriptorSet set;
    u32 count, compute;
    u64 unused;
    u8 constants[128];
};
static_assert(sizeof(Bound) == 160 && sizeof(vk::WriteDescriptorSet) == 64 && sizeof(vk::DescriptorImageInfo) == 24);
using BindFunction = u64(const Bound *head, u64, Bound *out, u64, vk::WriteDescriptorSet *writes, u64, void *slots, u64, void *infos, u64, void *infos_at, vk::WriteDescriptorSet *writes_at);

} // namespace Vulkan
