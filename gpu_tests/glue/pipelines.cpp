// renderer_vulkan/vk_graphics_pipeline.cpp, vk_compute_pipeline.cpp and vk_pipeline_common.cpp are gpu/pipelines.blood
// now. The objects are still C++'s: here are their members.
#include "bbport_guest_memory.h"
#include "bbport_settings.h"
#include "pipelines.h"
#include "port_gpu.h"
#include "record.h"
#include "video_core/renderer_vulkan/vk_compute_pipeline.h"
#include "video_core/renderer_vulkan/vk_resource_pool.h"

namespace Vulkan {

BLOOD(u64, gpu_pipelines_rate, ())
BLOOD(void, gpu_pipelines_open, (PipelineJob * job))
BLOOD(u32, gpu_pipelines_prepare, (PipelineJob * job))
BLOOD(void, gpu_pipelines_build, (PipelineJob * job))
BLOOD(void, gpu_pipelines_compute, (PipelineJob * job))
BLOOD(u32, gpu_pipelines_inputs, (VertexInputsJob * job))
BLOOD(u64, gpu_pipelines_bind,
      (const Bound *, u64, Bound *, u64, vk::WriteDescriptorSet *, u64, void *, u64, void *, u64, void *, vk::WriteDescriptorSet *))
BLOOD(void, gpu_pipelines_bound, (void *at, VkCommandBuffer cmdbuf))
BLOOD(void, gpu_pcache_auxiliary, (u32 kind, const Shader::RuntimeInfo *runtime, std::vector<u32> *out))

vk::Extent2D ReflectionShadingRate() {
    const u64 rate = gpu_pipelines_rate();
    return {u32(rate), u32(rate >> 32)};
}

template <typename Unique, typename Handle>
static void Own(Unique &member, Handle handle, vk::Device device) {
    using Object = typename Unique::element_type;
    member = Unique{Object{handle}, typename vk::UniqueHandleTraits<Object, VULKAN_HPP_DEFAULT_DISPATCHER_TYPE>::deleter{device}};
}

// ---- Pipeline

Pipeline::Pipeline(const Instance &instance_, Scheduler &scheduler_, DescriptorHeap &desc_heap_, const Shader::Profile &profile_, vk::PipelineCache, bool is_compute_)
    : instance{instance_}, scheduler{scheduler_}, desc_heap{desc_heap_}, profile{profile_}, is_compute{is_compute_} {}
Pipeline::~Pipeline() = default;

void Pipeline::BindResources(DescriptorWrites &writes, const Shader::PushData &push) const {
    // Descriptor sets are made on this thread.
    const vk::DescriptorSet set = writes.empty() || uses_push_descriptors ? vk::DescriptorSet{} : desc_heap.Commit(*desc_layout);
    BindWith(gpu_pipelines_bind, gpu_pipelines_bound, scheduler, *pipeline_layout, writes, push, set, is_compute);
}

// ---- GraphicsPipeline

/// An auxiliary shader (`pcache_auxiliary` has the kinds). It is made from the outputs or inputs that `fill` sets.
static std::vector<u32> Auxiliary(u32 kind, Shader::HwStage hw, Shader::SwStage sw, auto &&fill) {
    alignas(Shader::RuntimeInfo) char room[sizeof(Shader::RuntimeInfo)]; // no default constructor
    auto &runtime = *reinterpret_cast<Shader::RuntimeInfo *>(room);
    runtime.Initialize(hw, sw);
    fill(runtime.hw);
    std::vector<u32> out;
    gpu_pcache_auxiliary(kind, &runtime, &out);
    return out;
}

GraphicsPipeline::GraphicsPipeline(const Instance &instance, Scheduler &scheduler, DescriptorHeap &desc_heap, const Shader::Profile &profile, const GraphicsPipelineKey &key_,
                                   vk::PipelineCache pipeline_cache, std::span<const Shader::Info *, MaxShaderStages> infos,
                                   std::span<const Shader::RuntimeInfo, MaxShaderStages> runtime_infos, std::optional<const Shader::Gcn::FetchShaderData> fetch_shader_,
                                   std::span<const vk::ShaderModule> modules, SerializationSupport &sdata, bool preloading, bool deferred)
    : Pipeline{instance, scheduler, desc_heap, profile, pipeline_cache}, key{key_}, fetch_shader{std::move(fetch_shader_)} {
    const vk::Device device = instance.GetDevice();
    PipelineJob job{};
    FillInstance(job, instance);
    job.key = &key;
    job.sdata = &sdata;
    job.runtimes = runtime_infos.data();
    job.flags = (preloading ? JobPreloading : 0) | (profile.needs_clip_distance_emulation ? JobClipEmulation : 0) | (Shader::MotionVectors::storage_buffers ? JobMotionStorage : 0);
    for (u32 i = 0; i < MaxShaderStages; ++i) {
        stages[i] = infos[i];
        FillStage(job, i, infos[i]);
        if (i < modules.size()) stage_modules[i] = modules[i];
    }
    gpu_pipelines_open(&job);
    uses_push_descriptors = job.uses_push;
    Own(desc_layout, job.desc_layout, device);
    if (job.motion_layout) Own(motion_param_layout, job.motion_layout, device);
    Own(pipeline_layout, job.layout, device);

    if (!preloading && !instance.IsVertexInputDynamicState()) {
        VertexInputs<AmdGpu::Buffer> guest_buffers;
        const auto &vs = runtime_infos[u32(Shader::SwStage::Vertex)].sw.vs;
        GetVertexInputs(sdata.vertex_attributes, sdata.vertex_bindings, sdata.divisors, guest_buffers, vs.step_rate_0, vs.step_rate_1);
    }

    const u32 want = gpu_pipelines_prepare(&job);
    const auto fragment = [&](auto &hw) { hw.fs = runtime_infos[u32(Shader::SwStage::Fragment)].hw.fs; };
    const auto vertex = [&](auto &hw) { hw.vs.outputs = runtime_infos[u32(Shader::SwStage::Vertex)].hw.vs.outputs; };
    if (want & (WantRectTcs | WantQuadTcs)) sdata.tcs = Auxiliary(want & WantQuadTcs ? 1 : 0, Shader::HwStage::Fragment, Shader::SwStage::Fragment, fragment);
    if (want & WantTes) sdata.tes = Auxiliary(2, Shader::HwStage::Fragment, Shader::SwStage::Fragment, fragment);
    if (want & WantDiscard) sdata.fragment = Auxiliary(3, Shader::HwStage::Vertex, Shader::SwStage::Vertex, vertex);

    if (deferred) {
        deferred_build = std::make_unique<DeferredBuild>(pipeline_cache, sdata, (want & WantDiscard) != 0);
        built.store(false, std::memory_order_release);
        return;
    }
    Build(pipeline_cache, sdata, (want & WantDiscard) != 0);
}
GraphicsPipeline::~GraphicsPipeline() = default;

void GraphicsPipeline::BuildDeferred() {
    if (deferred_build) {
        Build(deferred_build->pipeline_cache, deferred_build->sdata, deferred_build->clip_discard);
        deferred_build.reset();
    }
    built.store(true, std::memory_order_release);
}

void GraphicsPipeline::Build(vk::PipelineCache pipeline_cache, const SerializationSupport &sdata, bool clip_discard) {
    PipelineJob job{};
    FillInstance(job, instance);
    job.cache = pipeline_cache;
    job.key = &key;
    job.sdata = const_cast<SerializationSupport *>(&sdata);
    job.motion_params = Shader::MotionVectors::params_address;
    job.motion_positions = Shader::MotionVectors::positions_address;
    job.flags = (clip_discard ? JobClipDiscard : 0) | (Shader::MotionVectors::storage_buffers ? JobMotionStorage : 0);
    for (u32 i = 0; i < MaxShaderStages; ++i) {
        job.stages[i] = stages[i];
        job.modules[i] = stage_modules[i];
    }
    const vk::Extent2D rate = ReflectionShadingRate();
    job.rate[0] = rate.width;
    job.rate[1] = rate.height;
    job.layout = *pipeline_layout;
    gpu_pipelines_build(&job);
    // Without one the driver could not make it: its draws are skipped.
    if (job.pipeline) Own(pipeline, job.pipeline, instance.GetDevice());
}

template <typename Attribute, typename Binding>
void GraphicsPipeline::GetVertexInputs(VertexInputs<Attribute> &attributes, VertexInputs<Binding> &bindings, VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> &divisors,
                                       VertexInputs<AmdGpu::Buffer> &guest_buffers, u32 step_rate_0, u32 step_rate_1) const {
    if (!fetch_shader || fetch_shader->attributes.empty()) return;
    const size_t count = fetch_shader->attributes.size(), had = divisors.size();
    const auto more = [count](auto &v) {
        const size_t old = v.size();
        v.resize(old + count, boost::container::default_init);
        return v.data() + old;
    };
    VertexInputsJob job;
    job.attributes = fetch_shader->attributes.data();
    job.user_data = GetStage(Shader::SwStage::Vertex).UserData().data();
    job.out_attributes = more(attributes);
    job.out_bindings = more(bindings);
    job.out_divisors = more(divisors);
    job.out_buffers = more(guest_buffers);
    job.read = [](void *to, u64 from, u64 size) { return BbGuest::Read(to, from, size); };
    job.count = u32(count);
    job.second = std::is_same_v<Binding, vk::VertexInputBindingDescription2EXT>;
    job.step_rate_0 = step_rate_0;
    job.step_rate_1 = step_rate_1;
    divisors.resize(had + gpu_pipelines_inputs(&job));
}
template void GraphicsPipeline::GetVertexInputs(VertexInputs<vk::VertexInputAttributeDescription> &, VertexInputs<vk::VertexInputBindingDescription> &,
                                                VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> &, VertexInputs<AmdGpu::Buffer> &, u32, u32) const;
template void GraphicsPipeline::GetVertexInputs(VertexInputs<vk::VertexInputAttributeDescription2EXT> &, VertexInputs<vk::VertexInputBindingDescription2EXT> &,
                                                VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> &, VertexInputs<AmdGpu::Buffer> &, u32, u32) const;

// ---- ComputePipeline

ComputePipeline::ComputePipeline(const Instance &instance, Scheduler &scheduler, DescriptorHeap &desc_heap, const Shader::Profile &profile, vk::PipelineCache pipeline_cache,
                                 ComputePipelineKey compute_key_, const Shader::Info &info, vk::ShaderModule module, SerializationSupport &, bool preloading)
    : Pipeline{instance, scheduler, desc_heap, profile, pipeline_cache, true}, compute_key{compute_key_} {
    constexpr u32 stage = u32(Shader::SwStage::Compute);
    stages[stage] = &info;
    PipelineJob job{};
    FillInstance(job, instance);
    FillStage(job, stage, &info);
    job.modules[stage] = module;
    job.cache = pipeline_cache;
    job.flags = preloading ? JobPreloading : 0;
    gpu_pipelines_compute(&job);
    uses_push_descriptors = job.uses_push;
    Own(desc_layout, job.desc_layout, instance.GetDevice());
    Own(pipeline_layout, job.layout, instance.GetDevice());
    if (job.pipeline) Own(pipeline, job.pipeline, instance.GetDevice());
}
ComputePipeline::~ComputePipeline() = default;

} // namespace Vulkan
