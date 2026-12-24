// The original's pipelines beside gpu/pipelines.blood, for gpu_tests/pipelines.blood. The device is real, but the functions
// that make objects and record commands are replaced on both sides by ones that write down everything they are given.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>
#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>
#include <fmt/format.h>
#define VULKAN_HPP_USE_REFLECT
#include "video_core/renderer_vulkan/vk_common.h"
#include "bbport_guest_memory.h"
#include "shader_recompiler/specialization.h"
#define private public
#define protected public
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_common.h"
#undef private
#undef protected
#include "pipelines.h"
#include "port_gpu.h"
#include "record.h"
#include "pipelines_shared.h"
#include "common/serdes.h"
#include "shader_recompiler/backend/spirv/emit_spirv_discard_frag.h"
#include "shader_recompiler/backend/spirv/emit_spirv_quad_rect.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_compute_pipeline.h"
#include "video_core/renderer_vulkan/vk_resource_pool.h"
#define REF extern "C" __declspec(dllexport)
using namespace Vulkan;
extern "C" void ref_said(u32 what, char *out, u32 room);
extern "C" void bb_longjmp(void *buffer, int value);

// ---- The recorders

static std::string seen;
static std::mutex seen_lock;
static bool quiet; // for the times
static u64 next_handle = 0x1000;
static VkResult make_fails = VK_SUCCESS;

template <typename T>
static void Dump(const T &v) {
    if constexpr (std::is_pointer_v<T>) seen += v ? " *" : " 0"; // what it points to follows
    else if constexpr (std::is_arithmetic_v<T> || std::is_enum_v<T>) {
        u64 word = 0;
        std::memcpy(&word, &v, sizeof v);
        seen += fmt::format(" {:x}", word);
    } else if constexpr (requires { v.reflect(); }) std::apply([](const auto &...m) { (Dump(m), ...); }, v.reflect());
    else {
        u64 word[8]{};
        static_assert(sizeof v <= sizeof word);
        std::memcpy(word, &v, sizeof v);
        for (size_t i = 0; i < (sizeof v + 7) / 8; ++i) seen += fmt::format(" {:x}", word[i]);
    }
}
template <typename T>
static void One(const char *name, const T &v) {
    seen += fmt::format("  {}:", name);
    Dump(v);
    seen += '\n';
}
template <typename T>
static void All(const char *name, const T *v, size_t n) {
    for (size_t i = 0; i < n; ++i) One(name, v[i]);
}
static void Chain(const void *next) {
    for (auto *p = static_cast<const vk::BaseInStructure *>(next); p; p = p->pNext) {
        const auto as = [&](auto *type) -> const auto & { return *reinterpret_cast<decltype(type)>(p); };
#define CASE(name) case vk::StructureType::e##name: One("next " #name, as((const vk::name *)0)); break
        switch (p->sType) {
            CASE(PipelineRasterizationProvokingVertexStateCreateInfoEXT);
            CASE(PipelineRasterizationDepthClipStateCreateInfoEXT);
            CASE(PipelineViewportDepthClipControlCreateInfoEXT);
            CASE(PipelineShaderStageRequiredSubgroupSizeCreateInfo);
            CASE(PipelineFragmentShadingRateStateCreateInfoKHR);
        case vk::StructureType::ePipelineVertexInputDivisorStateCreateInfo: {
            const auto &v = as((const vk::PipelineVertexInputDivisorStateCreateInfo *)0);
            One("divisors", v);
            All("divisor", v.pVertexBindingDivisors, v.vertexBindingDivisorCount);
        } break;
        case vk::StructureType::eAttachmentSampleCountInfoAMD: {
            const auto &v = as((const vk::AttachmentSampleCountInfoAMD *)0);
            One("samples", v);
            All("color samples", v.pColorAttachmentSamples, v.colorAttachmentCount);
        } break;
        case vk::StructureType::ePipelineRenderingCreateInfo: {
            const auto &v = as((const vk::PipelineRenderingCreateInfo *)0);
            One("rendering", v);
            All("format", v.pColorAttachmentFormats, v.colorAttachmentCount);
        } break;
        default: seen += fmt::format("  unknown structure {}\n", u32(p->sType));
        }
    }
}
template <typename T>
static void Sub(const char *name, const T *v) {
    if (!v) { seen += fmt::format("  no {}\n", name); return; }
    One(name, *v);
    if constexpr (requires { v->pNext; }) Chain(v->pNext);
}
static void Stage(const vk::PipelineShaderStageCreateInfo &s) {
    Sub("stage", &s);
    seen += fmt::format("  entry {}\n", s.pName);
    if (const auto *i = s.pSpecializationInfo) {
        One("constants", *i);
        All("constant", i->pMapEntries, i->mapEntryCount);
        All("value", static_cast<const u32 *>(i->pData), i->dataSize / 4);
    }
}

#define QUIET(...) if (quiet) { __VA_ARGS__; } std::scoped_lock lock{seen_lock}
template <typename H>
static VkResult Made(H *out) { *out = reinterpret_cast<H>(quiet ? 0x1000 : next_handle++); return VK_SUCCESS; }

static VKAPI_ATTR VkResult VKAPI_CALL NewSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo *i, const VkAllocationCallbacks *, VkDescriptorSetLayout *out) {
    QUIET(return Made(out));
    const auto &v = *reinterpret_cast<const vk::DescriptorSetLayoutCreateInfo *>(i);
    seen += "vkCreateDescriptorSetLayout\n";
    Sub("info", &v);
    All("binding", v.pBindings, v.bindingCount);
    return Made(out);
}
static VKAPI_ATTR VkResult VKAPI_CALL Layout(VkDevice, const VkPipelineLayoutCreateInfo *i, const VkAllocationCallbacks *, VkPipelineLayout *out) {
    QUIET(return Made(out));
    const auto &v = *reinterpret_cast<const vk::PipelineLayoutCreateInfo *>(i);
    seen += "vkCreatePipelineLayout\n";
    Sub("info", &v);
    All("set", v.pSetLayouts, v.setLayoutCount);
    All("range", v.pPushConstantRanges, v.pushConstantRangeCount);
    return Made(out);
}
static VKAPI_ATTR VkResult VKAPI_CALL Module(VkDevice, const VkShaderModuleCreateInfo *i, const VkAllocationCallbacks *, VkShaderModule *out) {
    QUIET(return Made(out));
    seen += "vkCreateShaderModule\n";
    Sub("info", reinterpret_cast<const vk::ShaderModuleCreateInfo *>(i));
    seen += fmt::format("  code {:x}\n", XXH3_64bits(i->pCode, i->codeSize));
    return Made(out);
}
static VKAPI_ATTR VkResult VKAPI_CALL Graphics(VkDevice, VkPipelineCache cache, uint32_t n, const VkGraphicsPipelineCreateInfo *i, const VkAllocationCallbacks *, VkPipeline *out) {
    QUIET(return Made(out));
    const auto &v = *reinterpret_cast<const vk::GraphicsPipelineCreateInfo *>(i);
    seen += fmt::format("vkCreateGraphicsPipelines {} {}\n", u64(cache), n);
    Sub("info", &v);
    for (u32 k = 0; k < v.stageCount; ++k) Stage(v.pStages[k]);
    Sub("vertex input", v.pVertexInputState);
    if (const auto *s = v.pVertexInputState) {
        All("binding", s->pVertexBindingDescriptions, s->vertexBindingDescriptionCount);
        All("attribute", s->pVertexAttributeDescriptions, s->vertexAttributeDescriptionCount);
    }
    Sub("assembly", v.pInputAssemblyState);
    Sub("tessellation", v.pTessellationState);
    Sub("viewport", v.pViewportState);
    Sub("rasterization", v.pRasterizationState);
    Sub("multisample", v.pMultisampleState);
    Sub("depth", v.pDepthStencilState);
    Sub("blending", v.pColorBlendState);
    All("attachment", v.pColorBlendState->pAttachments, v.pColorBlendState->attachmentCount);
    Sub("dynamic", v.pDynamicState);
    All("state", v.pDynamicState->pDynamicStates, v.pDynamicState->dynamicStateCount);
    if (make_fails != VK_SUCCESS) { *out = VK_NULL_HANDLE; return make_fails; }
    return Made(out);
}
static VKAPI_ATTR VkResult VKAPI_CALL Compute(VkDevice, VkPipelineCache cache, uint32_t n, const VkComputePipelineCreateInfo *i, const VkAllocationCallbacks *, VkPipeline *out) {
    QUIET(return Made(out));
    const auto &v = *reinterpret_cast<const vk::ComputePipelineCreateInfo *>(i);
    seen += fmt::format("vkCreateComputePipelines {} {}\n", u64(cache), n);
    Sub("info", &v);
    Stage(v.stage);
    if (make_fails != VK_SUCCESS) { *out = VK_NULL_HANDLE; return make_fails; }
    return Made(out);
}
static VKAPI_ATTR VkResult VKAPI_CALL Name(VkDevice, const VkDebugUtilsObjectNameInfoEXT *i) {
    QUIET(return VK_SUCCESS);
    seen += fmt::format("name {} {:x} {}\n", u32(i->objectType), i->objectHandle, i->pObjectName);
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL PushConstants(VkCommandBuffer, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t offset, uint32_t size, const void *data) {
    QUIET(return);
    seen += fmt::format("vkCmdPushConstants {:x} {:x} {} {}\n", u64(layout), stages, offset, size);
    All("word", static_cast<const u32 *>(data), size / 4);
}
static void Writes(const VkWriteDescriptorSet *writes, u32 n) {
    for (u32 i = 0; i < n; ++i) {
        const auto &w = reinterpret_cast<const vk::WriteDescriptorSet *>(writes)[i];
        One("write", w);
        if (w.pImageInfo) All("image", w.pImageInfo, w.descriptorCount);
        if (w.pBufferInfo) All("buffer", w.pBufferInfo, w.descriptorCount);
        if (w.pTexelBufferView) All("texels", w.pTexelBufferView, w.descriptorCount);
    }
}
static VKAPI_ATTR void VKAPI_CALL PushSet(VkCommandBuffer, VkPipelineBindPoint point, VkPipelineLayout layout, uint32_t set, uint32_t n, const VkWriteDescriptorSet *writes) {
    QUIET(return);
    seen += fmt::format("vkCmdPushDescriptorSet {} {:x} {} {}\n", u32(point), u64(layout), set, n);
    Writes(writes, n);
}
static VKAPI_ATTR void VKAPI_CALL UpdateSets(VkDevice, uint32_t n, const VkWriteDescriptorSet *writes, uint32_t copies, const VkCopyDescriptorSet *) {
    QUIET(return);
    // Not a command: it comes first, wherever it stands between them.
    std::string commands = std::move(seen);
    seen = fmt::format("vkUpdateDescriptorSets {} {}\n", n, copies);
    Writes(writes, n);
    seen += commands;
}
static VKAPI_ATTR void VKAPI_CALL BindSets(VkCommandBuffer, VkPipelineBindPoint point, VkPipelineLayout layout, uint32_t first, uint32_t n, const VkDescriptorSet *sets, uint32_t offsets, const uint32_t *) {
    QUIET(return);
    seen += fmt::format("vkCmdBindDescriptorSets {} {:x} {} {} {}\n", u32(point), u64(layout), first, n, offsets);
    All("set", sets, n);
}
static VKAPI_ATTR void VKAPI_CALL BindPipeline(VkCommandBuffer, VkPipelineBindPoint point, VkPipeline pipeline) {
    QUIET(return);
    seen += fmt::format("vkCmdBindPipeline {} {:x}\n", u32(point), u64(pipeline));
}
static VKAPI_ATTR void VKAPI_CALL Dispatch(VkCommandBuffer, uint32_t x, uint32_t y, uint32_t z) {
    QUIET(return);
    seen += fmt::format("vkCmdDispatch {} {} {}\n", x, y, z);
}
static VKAPI_ATTR VkResult VKAPI_CALL AllocateSets(VkDevice, const VkDescriptorSetAllocateInfo *i, VkDescriptorSet *out) {
    static u64 set = 0x5000;
    for (u32 k = 0; k < i->descriptorSetCount; ++k) out[k] = reinterpret_cast<VkDescriptorSet>(set++);
    return VK_SUCCESS;
}
template <typename H>
static VKAPI_ATTR void VKAPI_CALL Gone(VkDevice, H, const VkAllocationCallbacks *) {}

// In the order of gpu_tests/pipelines.blood's PIPELINES_SLOTS.
static void *const recorders[] = {(void *)NewSetLayout, (void *)Layout, (void *)Module, (void *)Graphics, (void *)Compute, (void *)Name, (void *)PushConstants, (void *)PushSet,
                                  (void *)UpdateSets, (void *)BindSets, (void *)BindPipeline, (void *)Dispatch, (void *)Gone<VkShaderModule>,
                                  (void *)Gone<VkDescriptorSetLayout>, (void *)Gone<VkPipelineLayout>, (void *)Gone<VkPipeline>};
REF void *ref_pipelines_recorder(u32 i) { return recorders[i]; }

static void Record() {
    auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
    d.vkCreateDescriptorSetLayout = NewSetLayout;
    d.vkCreatePipelineLayout = Layout;
    d.vkCreateShaderModule = Module;
    d.vkCreateGraphicsPipelines = Graphics;
    d.vkCreateComputePipelines = Compute;
    d.vkSetDebugUtilsObjectNameEXT = Name;
    d.vkCmdPushConstants = PushConstants;
    d.vkCmdPushDescriptorSetKHR = d.vkCmdPushDescriptorSet = PushSet;
    d.vkUpdateDescriptorSets = UpdateSets;
    d.vkCmdBindDescriptorSets = BindSets;
    d.vkCmdBindPipeline = BindPipeline;
    d.vkCmdDispatch = Dispatch;
    d.vkAllocateDescriptorSets = AllocateSets;
    d.vkDestroyDescriptorSetLayout = Gone<VkDescriptorSetLayout>;
    d.vkDestroyPipelineLayout = Gone<VkPipelineLayout>;
    d.vkDestroyShaderModule = Gone<VkShaderModule>;
    d.vkDestroyPipeline = Gone<VkPipeline>;
}

// ---- Both sides

// Blood's functions, in the order of `ref_pipelines_begin`'s caller.
static struct {
    void (*open)(PipelineJob *);
    u32 (*prepare)(PipelineJob *);
    void (*build)(PipelineJob *);
    void (*compute)(PipelineJob *);
    u32 (*inputs)(VertexInputsJob *);
    BindFunction *bind;
    void (*bound)(void *, VkCommandBuffer);
} blood;

// Never destroyed: the program ends with them.
static Instance *device;
static Scheduler *threaded, *direct;
static DescriptorHeap *heap;
static u64 checks, bad;

BLOOD(u32, gpu_guarded_fault, (CONTEXT *context))
static LONG CALLBACK Fault(EXCEPTION_POINTERS *info) { // src/probe.c's vectored_fault
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    if (!runtime_fault_recover) return gpu_guarded_fault(info->ContextRecord) ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
    void *buffer = *runtime_fault_recover;
    runtime_fault_recover = nullptr;
    CONTEXT *c = info->ContextRecord;
    c->Rsp = ((c->Rsp - 128) & ~u64(15)) - 40;
    c->Rcx = u64(buffer);
    c->Rdx = 1;
    c->Rip = u64(bb_longjmp);
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void Same(const std::string &what, const std::string &ours, const std::string &theirs) {
    ++checks;
    if (ours == theirs) return;
    if (++bad > 6) return;
    std::istringstream a{ours}, b{theirs};
    std::string x, y;
    for (u32 line = 1;; ++line) {
        const bool more_a = bool(std::getline(a, x)), more_b = bool(std::getline(b, y));
        if (!more_a) x = "(end)";
        if (!more_b) y = "(end)";
        if (x != y || (!more_a && !more_b)) {
            std::printf("  %s, line %u:\n    Blood %s\n    C++   %s\n", what.c_str(), line, x.c_str(), y.c_str());
            break;
        }
    }
    std::fflush(stdout);
}

struct Random {
    u64 x;
    u32 operator()() { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return u32(x >> 32); }
    u32 operator()(u32 n) { return (*this)() % n; }
};

struct Case {
    std::string name;
    GraphicsPipelineKey key;
    std::array<const Shader::Info *, MaxShaderStages> infos{};
    std::array<Shader::RuntimeInfo, MaxShaderStages> runtimes{};
    std::optional<Shader::Gcn::FetchShaderData> fetch;
    std::array<vk::ShaderModule, MaxShaderStages> modules{};
    GraphicsPipeline::SerializationSupport sdata;
    Shader::Profile profile{};
    bool preloading{}, deferred{};
};

static std::string Said() {
    static char out[0x10000];
    ref_said(2, out, sizeof out);
    return out;
}
// What both sides must have written or made.
static std::string Result(const GraphicsPipeline::SerializationSupport &s, bool uses_push, u64 pipeline) {
    std::string calls = std::move(seen);
    seen.clear();
    One("push", u32(uses_push));
    One("pipeline", pipeline);
    One("multisampling", s.multisampling);
    All("attribute", s.vertex_attributes.data(), s.vertex_attributes.size());
    All("binding", s.vertex_bindings.data(), s.vertex_bindings.size());
    All("divisor", s.divisors.data(), s.divisors.size());
    for (const auto *code : {&s.tcs, &s.tes, &s.fragment}) One("code", code->empty() ? 0 : XXH3_64bits(code->data(), code->size() * 4));
    calls += seen + Said();
    seen.clear();
    next_handle = 0x1000;
    return calls;
}
static const vk::PipelineCache some_cache{reinterpret_cast<VkPipelineCache>(0x77)};

static std::string Original(const Case &c) {
    auto sdata = c.sdata;
    auto infos = c.infos;
    GraphicsPipeline p{*device, *direct, *heap, c.profile, c.key, some_cache, infos, c.runtimes, c.fetch, c.modules, sdata, c.preloading, c.deferred};
    if (c.deferred) p.BuildDeferred();
    return Result(sdata, static_cast<Pipeline &>(p).uses_push_descriptors, u64(static_cast<VkPipeline>(p.Handle())));
}

static bool ReadDoor(void *to, u64 from, u64 size) { return BbGuest::Read(to, from, size); }
template <typename Attribute, typename Binding>
static void BloodInputs(const Shader::Gcn::FetchShaderData &fetch, const Shader::Info &vs, VertexInputs<Attribute> &attributes, VertexInputs<Binding> &bindings,
                        VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> &divisors, VertexInputs<AmdGpu::Buffer> &buffers, u32 rate_0, u32 rate_1) {
    const size_t n = fetch.attributes.size();
    if (!n) return;
    attributes.resize(n, boost::container::default_init);
    bindings.resize(n, boost::container::default_init);
    divisors.resize(n, boost::container::default_init);
    buffers.resize(n, boost::container::default_init);
    VertexInputsJob job;
    job.attributes = fetch.attributes.data();
    job.user_data = vs.UserData().data();
    job.out_attributes = attributes.data();
    job.out_bindings = bindings.data();
    job.out_divisors = divisors.data();
    job.out_buffers = buffers.data();
    job.read = ReadDoor;
    job.count = u32(n);
    job.second = std::is_same_v<Binding, vk::VertexInputBindingDescription2EXT>;
    job.step_rate_0 = rate_0;
    job.step_rate_1 = rate_1;
    divisors.resize(blood.inputs(&job));
}

// What the C++ around Blood's functions did when the class was still C++'s.
static std::string Ported(const Case &c) {
    auto sdata = c.sdata;
    PipelineJob job{};
    FillInstance(job, *device);
    job.key = &c.key;
    job.sdata = &sdata;
    job.runtimes = c.runtimes.data();
    job.flags = (c.preloading ? JobPreloading : 0) | (c.profile.needs_clip_distance_emulation ? JobClipEmulation : 0) | (Shader::MotionVectors::storage_buffers ? JobMotionStorage : 0);
    for (u32 i = 0; i < MaxShaderStages; ++i) FillStage(job, i, c.infos[i]);
    blood.open(&job);
    if (!c.preloading && !device->IsVertexInputDynamicState() && c.fetch) {
        VertexInputs<AmdGpu::Buffer> buffers;
        const auto &vs = c.runtimes[u32(Shader::SwStage::Vertex)].sw.vs;
        BloodInputs(*c.fetch, *c.infos[u32(Shader::SwStage::Vertex)], sdata.vertex_attributes, sdata.vertex_bindings, sdata.divisors, buffers, vs.step_rate_0, vs.step_rate_1);
    }
    using namespace Shader::Backend::SPIRV;
    const u32 want = blood.prepare(&job);
    const auto &fs = c.runtimes[0].hw.fs;
    if (want & (WantRectTcs | WantQuadTcs)) sdata.tcs = EmitAuxilaryTessShader(want & WantQuadTcs ? AuxShaderType::QuadListTCS : AuxShaderType::RectListTCS, fs);
    if (want & WantTes) sdata.tes = EmitAuxilaryTessShader(AuxShaderType::PassthroughTES, fs);
    if (want & WantDiscard) sdata.fragment = EmitDiscardFragmentShader(c.runtimes[u32(Shader::SwStage::Vertex)].hw.vs.outputs);
    PipelineJob made{};
    FillInstance(made, *device);
    made.cache = some_cache;
    made.key = &c.key;
    made.sdata = &sdata;
    made.motion_params = Shader::MotionVectors::params_address;
    made.motion_positions = Shader::MotionVectors::positions_address;
    made.flags = (want & WantDiscard ? JobClipDiscard : 0) | (Shader::MotionVectors::storage_buffers ? JobMotionStorage : 0);
    for (u32 i = 0; i < MaxShaderStages; ++i) {
        made.stages[i] = c.infos[i];
        made.modules[i] = c.modules[i];
    }
    const vk::Extent2D rate = ReflectionShadingRate();
    made.rate[0] = rate.width;
    made.rate[1] = rate.height;
    made.layout = job.layout;
    blood.build(&made);
    return Result(sdata, job.uses_push, u64(made.pipeline));
}

static void Both(const Case &c) {
    const std::string theirs = Original(c); // the once-only lines of the formats come from both
    Same(c.name, Ported(c), theirs);
}

static void BothCompute(const std::string &name, const Shader::Info &info, bool preloading) {
    const vk::ShaderModule module{reinterpret_cast<VkShaderModule>(0x88)};
    const GraphicsPipeline::SerializationSupport none;
    std::string theirs;
    {
        ComputePipeline::SerializationSupport sdata;
        const Shader::Profile profile{};
        ComputePipeline p{*device, *direct, *heap, profile, some_cache, ComputePipelineKey{5}, info, module, sdata, preloading};
        theirs = Result(none, static_cast<Pipeline &>(p).uses_push_descriptors, u64(static_cast<VkPipeline>(p.Handle())));
    }
    PipelineJob job{};
    FillInstance(job, *device);
    FillStage(job, 5, &info);
    job.modules[5] = module;
    job.cache = some_cache;
    job.flags = preloading ? JobPreloading : 0;
    blood.compute(&job);
    Same(name, Result(none, job.uses_push, u64(job.pipeline)), theirs);
}

// ---- What the pipelines are made of

// The game's memory: tables of descriptors, and user data that points to them.
static std::vector<AmdGpu::Buffer> tables(64 * 80);
static std::array<u32, 256> user_words;

static AmdGpu::Buffer RandomBuffer(Random &r) {
    AmdGpu::Buffer b;
    u32 words[4] = {r(), r(), r(), r()};
    std::memcpy(&b, words, 16);
    if (r(16) == 0) b.data_format = 0;
    else for (;;) {
        b.data_format = r(16);
        b.num_format = r(8);
        if (LiverpoolToVK::TrySurfaceFormat(b.GetDataFmt(), b.GetNumberFmt()) != vk::Format::eUndefined) break;
    }
    b.type = 0;
    return b;
}

static void FillTables(Random &r) {
    for (auto &b : tables) b = RandomBuffer(r);
    for (u32 i = 0; i < 128; i += 2) {
        // Aligned like V#s, now and then across a page, or nothing.
        u64 at = u64(tables.data() + i / 2 * 64);
        if (i == 14) at = 0;
        if (i == 16) at = 0x500; // below what is a pointer
        at |= u64(r()) << 48;    // the V#'s other bits
        std::memcpy(&user_words[i], &at, 8);
    }
    for (u32 i = 128; i < 256; ++i) user_words[i] = r();
    // One of no register reads the user data itself: valid descriptors at 0, 4, ... of the upper half.
    for (u32 i = 160; i + 4 <= 256; i += 4) { const auto b = RandomBuffer(r); std::memcpy(&user_words[i], &b, 16); }
}

static Shader::Gcn::FetchShaderData RandomFetch(Random &r, u32 n) {
    Shader::Gcn::FetchShaderData f;
    const u32 one = r(16) * 2;
    for (u32 i = 0; i < n; ++i) {
        Shader::Gcn::VertexAttribute a{};
        a.semantic = u8(r(32));
        a.sgpr_base = u8(r(8) ? one : r(16) == 0 ? Shader::IR::NumScalarRegs : r(20) * 2);
        a.dword_offset = u8(a.sgpr_base == Shader::IR::NumScalarRegs ? 160 + r(23) * 4 : r(4) ? i * 4 : r(64) * 4);
        a.instance_data = u8(r(2) ? 0 : r(4));
        a.inst_offset = u8(r(2) ? 0 : r());
        if (r(6) == 0) {
            const auto b = RandomBuffer(r);
            a.data_format = u8(b.data_format);
            a.num_format = u8(b.num_format);
        }
        f.attributes.push_back(a);
    }
    return f;
}

static void RandomInfo(Random &r, Shader::Info &info, Shader::HwStage hw, Shader::SwStage sw) {
    info.hw_stage = hw;
    info.sw_stage = sw;
    info.pgm_hash = sw == Shader::SwStage::Fragment && r(8) == 0 ? 0x6c2323c2 : u64(r()) << r(33) | r();
    info.pgm_base = u64(r());
    info.user_data = user_words;
    info.flattened_ud_buf.resize(256);
    for (auto &w : info.flattened_ud_buf) w = r();
    const auto fetch = [&](auto &sharp) {
        for (auto &w : sharp.immediates) w = r();
        for (auto &o : sharp.offsets) o = r(60) ? u16(r(256)) : Shader::UNKNOWN_LOCATION;
        sharp.load_mask = u8(r());
    };
    const u32 most = r(6) ? 6 : 40;
    for (u32 n = r(most); n; --n) { fetch(info.buffers.emplace_back().sharp_fetch); info.buffers.back().post_op = Shader::SharpFetchPostOp(r(3)); }
    for (u32 n = r(most); n; --n) {
        auto &image = info.images.emplace_back();
        fetch(image.sharp_fetch);
        image.is_depth = r(4) == 0;
        image.is_written = r(2);
        image.is_r128 = r(4) == 0;
        image.mip_fallback_mode = Shader::MipStorageFallbackMode(r(3));
        image.post_op = r(4) ? Shader::SharpFetchPostOp::None : Shader::SharpFetchPostOp::ConvertCubeTo2DArray;
        // Levels in order, or a set of 4 billion descriptors: the sum wraps, on both sides, and that is tested too.
        if (r(8)) { image.sharp_fetch.immediates[3] = (image.sharp_fetch.immediates[3] & 0xeff00fff) | (r(4) << 12) | ((4 + r(8)) << 16); image.sharp_fetch.load_mask &= ~8; }
    }
    for (u32 n = r(std::min(most, 16u)); n; --n) info.samplers.emplace_back();
}

static GraphicsPipelineKey RandomKey(Random &r) {
    GraphicsPipelineKey k;
    k.patch_control_points = r(33);
    k.num_color_attachments = r(9);
    for (u32 i = 0; i < 8; ++i) {
        const auto formats = LiverpoolToVK::SurfaceFormats();
        const auto &f = formats[r(u32(formats.size()))];
        k.color_buffers[i].data_format = f.data_format;
        k.color_buffers[i].num_format = f.number_format;
        k.color_buffers[i].blend_self_scale = r(8) == 0;
        static constexpr u32 factors[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 13, 14, 15, 16, 17, 18, 19, 20};
        const auto factor = [&] { return AmdGpu::BlendControl::BlendFactor(r(3) ? r(2) : factors[r(19)]); };
        auto &b = k.blend_controls[i];
        b.color_src_factor = factor(); b.color_dst_factor = factor(); b.alpha_src_factor = factor(); b.alpha_dst_factor = factor();
        b.color_func = AmdGpu::BlendControl::BlendFunc(r(5)); b.alpha_func = AmdGpu::BlendControl::BlendFunc(r(5));
        b.separate_alpha_blend = r(2); b.enable = r(2);
        k.write_masks[i] = vk::ColorComponentFlags(r(16));
        k.color_samples[i] = u8(r(3) ? 0 : 1 << r(5));
    }
    k.cb_shader_mask.raw = r();
    k.logic_op = AmdGpu::ColorControl::LogicOp(r(2) ? 0xcc : r(16) * 0x11);
    if (r(30) == 0) k.logic_op = AmdGpu::ColorControl::LogicOp(0x5a);
    k.num_samples = u8(1 << r(5));
    k.depth_samples = u8(1 << r(5));
    k.mrt_mask = r();
    k.motion_vectors = r(3) == 0;
    static constexpr u32 depths[] = {0, 1, 3};
    k.z_format = AmdGpu::DepthBuffer::ZFormat(depths[r(3)]);
    k.stencil_format = AmdGpu::DepthBuffer::StencilFormat(r(2));
    k.depth_clamp_enable = r(2);
    static constexpr u32 prims[] = {1, 2, 3, 4, 5, 6, 9, 10, 11, 12, 13, 17, 19, 20, 21, 17, 19, 4};
    k.prim_type = AmdGpu::PrimitiveType(prims[r(18)]);
    k.polygon_mode = AmdGpu::PolygonMode(r(3));
    k.clip_space = AmdGpu::ClipSpace(r(2));
    k.provoking_vtx_last = AmdGpu::ProvokingVtxLast(r(2));
    k.depth_clip_enable = r(2);
    return k;
}

// Every feature a pipeline asks for, on or off.
static void RandomDevice(Random &r) {
    auto &d = *device;
    d.depth_clip_enable = r(2); d.provoking_vertex = r(2); d.depth_clip_control = r(2); d.features.depthBounds = r(2);
    d.dynamic_state_3 = r(2); d.dynamic_state_3_features.extendedDynamicState3ColorWriteMask = r(2);
    d.vertex_input_dynamic_state = r(2); d.vk13_features.subgroupSizeControl = r(2); d.vk13_props.maxSubgroupSize = r(2) ? 128 : 32;
    d.nv_framebuffer_mixed_samples = r(2); d.amd_mixed_attachment_samples = false; d.features.logicOp = r(2); d.pipeline_shading_rate = r(2);
    d.push_descriptor_props.maxPushDescriptors = r(2) ? 32 : r(300);
    auto &limits = d.properties.limits;
    limits.framebufferColorSampleCounts = vk::SampleCountFlags(1 | r(32));
    limits.framebufferDepthSampleCounts = vk::SampleCountFlags(1 | r(32));
    limits.framebufferStencilSampleCounts = vk::SampleCountFlags(1 | r(32));
    Shader::MotionVectors::storage_buffers = r(2);
    Shader::MotionVectors::params_address = u64(r()) << 8;
    Shader::MotionVectors::positions_address = u64(r()) << 8;
}

static void RandomCase(Random &r, u32 number) {
    using Shader::HwStage, Shader::SwStage;
    RandomDevice(r);
    Case c;
    c.name = fmt::format("random pipeline {}", number);
    c.key = RandomKey(r);
    c.preloading = r(2);
    c.deferred = r(2);
    c.profile.needs_clip_distance_emulation = r(2);
    std::deque<Shader::Info> infos;
    static constexpr std::pair<SwStage, HwStage> stages[] = {{SwStage::Fragment, HwStage::Fragment}, {SwStage::TessellationControl, HwStage::Hull}, {SwStage::TessellationEval, HwStage::Vertex},
                                                            {SwStage::Vertex, HwStage::Vertex}, {SwStage::Geometry, HwStage::Geometry}};
    const bool geometry = r(6) == 0, tessellation = r(6) == 0;
    for (u32 i = 0; i < 5; ++i) {
        c.runtimes[i].Initialize(stages[i].second, stages[i].first);
        if ((i == 0 && r(3) == 0) || (i == 4 && !geometry) || ((i == 1 || i == 2) && !tessellation)) continue;
        RandomInfo(r, infos.emplace_back(), i == 3 && geometry ? HwStage::Export : i == 3 && tessellation ? HwStage::Local : stages[i].second, stages[i].first);
        c.infos[i] = &infos.back();
        c.modules[i] = vk::ShaderModule{reinterpret_cast<VkShaderModule>(u64(0x200 + i))};
    }
    auto &vs = infos[c.infos[0] ? (tessellation ? 3 : 1) : (tessellation ? 2 : 0)];
    if (r(2)) vs.stores.Set(Shader::IR::Attribute::ClipDistance);
    c.runtimes[0].hw.fs.addr_flags.persp_sample_ena = r(3) == 0;
    c.runtimes[0].hw.fs.addr_flags.linear_sample_ena = r(3) == 0;
    c.runtimes[3].sw.vs.step_rate_0 = r(5);
    c.runtimes[3].sw.vs.step_rate_1 = r(5);
    if (c.preloading) {
        c.sdata.multisampling = {.rasterizationSamples = vk::SampleCountFlagBits(1 << r(4)), .sampleShadingEnable = r(2)};
        // From the cache, which has them.
        using namespace Shader::Backend::SPIRV;
        c.sdata.tcs = EmitAuxilaryTessShader(AuxShaderType::RectListTCS, c.runtimes[0].hw.fs);
        c.sdata.tes = EmitAuxilaryTessShader(AuxShaderType::PassthroughTES, c.runtimes[0].hw.fs);
        for (u32 n = r(4); n; --n) {
            c.sdata.vertex_bindings.push_back({r(32), r(64), vk::VertexInputRate(r(2))});
            c.sdata.vertex_attributes.push_back({r(32), r(32), vk::Format::eR8G8B8A8Unorm, 0});
            if (r(2)) c.sdata.divisors.push_back({r(32), r(4)});
        }
    }
    if (r(4)) c.fetch = RandomFetch(r, r(17));
    make_fails = r(20) ? VK_SUCCESS : r(2) ? VK_ERROR_UNKNOWN : VK_ERROR_OUT_OF_DEVICE_MEMORY;
    Both(c);
    Shader::Info compute;
    RandomInfo(r, compute, HwStage::Compute, SwStage::Compute);
    BothCompute(fmt::format("random compute pipeline {}", number), compute, r(2));
    make_fails = VK_SUCCESS;
}

// ---- A real pipeline cache

static std::vector<u8> File(const std::filesystem::path &path) {
    std::ifstream f{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{f}, {}};
}

struct Meta {
    Shader::Info info{};
    Shader::StageSpecialization spec{};
};
// Returns how many pipelines there were.
static u32 RealCache(const char *folder, Random &r) {
    std::error_code error;
    std::map<u64, std::unique_ptr<Meta>> metas;
    std::vector<std::filesystem::path> keys;
    for (const auto &e : std::filesystem::directory_iterator{folder, error}) {
        if (e.path().extension() == ".key") keys.push_back(e.path());
        if (e.path().extension() != ".meta") continue;
        Serialization::Archive ar{File(e.path())};
        Serialization::Reader read{ar};
        u32 meta_version{}, binary_version{};
        u64 hash{}, index{};
        read.Read(meta_version); read.Read(binary_version); read.Read(hash); read.Read(index);
        if (meta_version != 10) continue;
        auto m = std::make_unique<Meta>();
        m->spec.info = &m->info;
        m->spec.Deserialize(ar);
        m->info.Deserialize(ar);
        m->info.user_data = user_words;
        metas[hash] = std::move(m);
    }
    std::sort(keys.begin(), keys.end());
    u32 found = 0;
    for (const auto &path : keys) {
        Serialization::Archive ar{File(path)};
        Serialization::Reader read{ar};
        u32 version{}, compute{};
        read.Read(version); read.Read(compute);
        if (version != 9) continue;
        if (compute) {
            u64 hash{};
            read.Read(hash);
            const auto it = metas.find(hash);
            if (it == metas.end()) continue;
            ++found;
            for (bool preloading : {true, false}) BothCompute(path.filename().string(), it->second->info, preloading);
            continue;
        }
        Case c;
        c.name = path.filename().string();
        c.key.Deserialize(ar);
        c.sdata.Deserialize(ar);
        bool whole = true;
        for (u32 i = 0; i < MaxShaderStages; ++i) {
            if (!c.key.stage_hashes[i]) continue;
            const auto it = metas.find(c.key.stage_hashes[i]);
            if (it == metas.end()) { whole = false; break; }
            c.infos[i] = &it->second->info;
            c.runtimes[i] = it->second->spec.runtime_info;
            c.modules[i] = vk::ShaderModule{reinterpret_cast<VkShaderModule>(u64(0x300 + i))};
            if (it->second->spec.fetch_shader_data) c.fetch = it->second->spec.fetch_shader_data;
        }
        if (!whole) continue;
        ++found;
        for (bool emulate : {false, true}) {
            c.profile.needs_clip_distance_emulation = emulate;
            c.preloading = true;
            Both(c);
            auto fresh = c;
            fresh.sdata = {};
            fresh.preloading = false;
            fresh.deferred = emulate;
            Both(fresh);
        }
        RandomDevice(r);
        c.name += " on another device";
        Both(c);
    }
    return found;
}

// ---- Vertex buffers and binding

template <typename Attribute, typename Binding>
static std::string InputsText(const VertexInputs<Attribute> &a, const VertexInputs<Binding> &b, const VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> &d, const VertexInputs<AmdGpu::Buffer> &g) {
    seen.clear();
    All("attribute", a.data(), a.size());
    All("binding", b.data(), b.size());
    All("divisor", d.data(), d.size());
    All("buffer", g.data(), g.size());
    return std::move(seen) + Said();
}

struct InputsCase {
    Shader::Info vs{};
    std::unique_ptr<GraphicsPipeline> pipeline;
};
static std::unique_ptr<InputsCase> MakeInputs(const Shader::Gcn::FetchShaderData &fetch) {
    auto c = std::make_unique<InputsCase>();
    c->vs.hw_stage = Shader::HwStage::Vertex;
    c->vs.sw_stage = Shader::SwStage::Vertex;
    c->vs.user_data = user_words;
    GraphicsPipelineKey key;
    key.num_samples = key.depth_samples = 1;
    key.prim_type = AmdGpu::PrimitiveType::TriangleList;
    key.logic_op = AmdGpu::ColorControl::LogicOp::Copy;
    std::array<const Shader::Info *, MaxShaderStages> infos{};
    infos[3] = &c->vs;
    static std::array<Shader::RuntimeInfo, MaxShaderStages> runtimes{};
    std::array<vk::ShaderModule, MaxShaderStages> modules{};
    GraphicsPipeline::SerializationSupport sdata;
    static const Shader::Profile profile{};
    c->pipeline = std::make_unique<GraphicsPipeline>(*device, *threaded, *heap, profile, key, vk::PipelineCache{}, infos, runtimes, fetch, modules, sdata, true, false);
    seen.clear();
    return c;
}

template <typename Attribute, typename Binding>
static void InputsBoth(const std::string &name, const InputsCase &c, u32 rate_0, u32 rate_1) {
    VertexInputs<Attribute> a[2];
    VertexInputs<Binding> b[2];
    VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> d[2];
    VertexInputs<AmdGpu::Buffer> g[2];
    c.pipeline->GetVertexInputs(a[0], b[0], d[0], g[0], rate_0, rate_1);
    const std::string theirs = InputsText(a[0], b[0], d[0], g[0]);
    BloodInputs(*c.pipeline->GetFetchShader(), c.vs, a[1], b[1], d[1], g[1], rate_0, rate_1);
    Same(name, InputsText(a[1], b[1], d[1], g[1]), theirs);
}

struct WritesCase {
    std::vector<vk::WriteDescriptorSet> writes;
    std::deque<std::vector<vk::DescriptorBufferInfo>> buffers;
    std::deque<std::vector<vk::DescriptorImageInfo>> images;
    std::deque<std::vector<vk::BufferView>> views;
    Shader::PushData push{};
};
static void RandomWrites(Random &r, WritesCase &c, u32 n) {
    const auto handle = [&](auto type) { return decltype(type){reinterpret_cast<typename decltype(type)::NativeType>(u64(r()))}; };
    for (u32 i = 0; i < n; ++i) {
        auto &w = c.writes.emplace_back();
        w = {.dstBinding = i, .descriptorCount = r(8) ? 1 : r(9), .descriptorType = vk::DescriptorType(r(11))};
        const u32 kinds = r(10) ? 1 << r(2) : r(8);
        if (kinds & 1) { auto &v = c.buffers.emplace_back(8); for (auto &x : v) x = {handle(vk::Buffer{}), r(), r()}; w.pBufferInfo = v.data(); }
        if (kinds & 2) { auto &v = c.images.emplace_back(8); for (auto &x : v) x = {handle(vk::Sampler{}), handle(vk::ImageView{}), vk::ImageLayout(r(9))}; w.pImageInfo = v.data(); }
        if (kinds & 4) { auto &v = c.views.emplace_back(8); for (auto &x : v) x = handle(vk::BufferView{}); w.pTexelBufferView = v.data(); }
    }
    u32 words[sizeof c.push / 4];
    for (auto &w : words) w = r();
    std::memcpy(&c.push, words, sizeof c.push);
}
static void BloodBind(const Pipeline &p, std::vector<vk::WriteDescriptorSet> &writes, const Shader::PushData &push) {
    const vk::DescriptorSet set = writes.empty() || p.uses_push_descriptors ? vk::DescriptorSet{} : heap->Commit(*p.desc_layout);
    BindWith(blood.bind, blood.bound, p.scheduler, *p.pipeline_layout, writes, push, set, p.is_compute);
}

static void BindCase(Random &r, Pipeline &p, u32 number) {
    p.uses_push_descriptors = r(4) != 0;
    p.is_compute = r(2);
    WritesCase c;
    RandomWrites(r, c, r(3) ? r(20) : 0);
    std::string text[2];
    u64 sets[2]{};
    for (u32 side = 0; side < 2; ++side) {
        WritesCase own = c;
        // Its own copy of all that is pointed to: it is overwritten before the command runs.
        for (size_t i = 0; i < own.writes.size(); ++i) {
            auto &w = own.writes[i];
            const auto moved = [](auto &from, auto &to, auto *&at) { for (size_t k = 0; k < from.size(); ++k) if (at == from[k].data()) { at = to[k].data(); break; } };
            moved(c.buffers, own.buffers, w.pBufferInfo);
            moved(c.images, own.images, w.pImageInfo);
            moved(c.views, own.views, w.pTexelBufferView);
        }
        side ? BloodBind(p, own.writes, own.push) : p.BindResources(own.writes, own.push);
        if (!own.writes.empty()) sets[side] = u64(static_cast<VkDescriptorSet>(own.writes[0].dstSet));
        for (auto &v : own.buffers) std::fill(v.begin(), v.end(), vk::DescriptorBufferInfo{});
        for (auto &v : own.images) std::fill(v.begin(), v.end(), vk::DescriptorImageInfo{});
        for (auto &v : own.views) std::fill(v.begin(), v.end(), vk::BufferView{});
        std::fill(own.writes.begin(), own.writes.end(), vk::WriteDescriptorSet{});
        own.push = {};
        p.scheduler.KickRecording(true);
        p.scheduler.SyncRecording();
        text[side] = std::move(seen);
        seen.clear();
    }
    // Each side has a set of its own.
    if (sets[0] != sets[1]) for (u32 side = 0; side < 2; ++side) {
        const std::string own = fmt::format(" {:x}", sets[side]);
        for (size_t at = 0; (at = text[side].find(own, at)) != std::string::npos; ++at) if (!std::isxdigit(u8(text[side][at + own.size()]))) text[side].replace(at, own.size(), " set");
    }
    Same(fmt::format("binding {}", number), text[1], text[0]);
}

// ---- Doors

// Makes the device; returns its handles for Blood.
REF void ref_pipelines_begin(void *const *functions, u64 *out) {
    std::memcpy(&blood, functions, sizeof blood);
    _putenv("BB_SSR_SHADING_RATE=2x1"); // both sides build the reflections' pipeline then
    AddVectoredExceptionHandler(1, Fault);
    device = new Instance(0, false);
    direct = new Scheduler(*device);
    threaded = new Scheduler(*device, true);
    static const std::array<vk::DescriptorPoolSize, 1> sizes{{{vk::DescriptorType::eStorageBuffer, 1024}}};
    heap = new DescriptorHeap(*device, threaded->GetWorkSemaphore(), sizes);
    out[0] = u64(VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr);
    out[1] = u64(static_cast<VkInstance>(device->GetInstance()));
    out[2] = u64(static_cast<VkPhysicalDevice>(device->GetPhysicalDevice()));
    out[3] = u64(static_cast<VkDevice>(device->GetDevice()));
    out[4] = u64(device->GetAllocator());
    Record();
}
// Runs one kind of test; returns how many differ, and the number of comparisons at `out`.
REF u64 ref_pipelines_run(u32 what, u32 n, const char *folder, u64 *out) {
    checks = bad = 0;
    out[1] = 0;
    Random r{0x1234567 + u64(what) * 77};
    FillTables(r);
    const vk::PhysicalDeviceLimits limits = device->properties.limits;
    ref_said(1, nullptr, 0);
    if (what == 0) out[1] = RealCache(folder, r);
    if (what == 1) for (u32 i = 0; i < n; ++i) { if (i % 64 == 0) FillTables(r); RandomCase(r, i); }
    if (what == 2) {
        // A table that ends where memory does, and one that is not there.
        auto *edge = static_cast<u8 *>(VirtualAlloc(nullptr, 0x2000, MEM_RESERVE, PAGE_NOACCESS));
        VirtualAlloc(edge, 0x1000, MEM_COMMIT, PAGE_READWRITE);
        for (u32 i = 0; i < n; ++i) {
            if (i % 64 == 0) FillTables(r);
            if (i % 8 == 0) {
                auto fetch = RandomFetch(r, 1 + r(16));
                const u64 at = i % 16 ? u64(edge) + 0x1000 - 16 * r(12) : u64(edge) + 0x1000 + r(64) * 4;
                for (u32 k = 0; k < 256; ++k) std::memcpy(edge + k * 16, &tables[k], 16);
                std::memcpy(&user_words[36], &at, 8);
                for (auto &a : fetch.attributes) if (a.sgpr_base != Shader::IR::NumScalarRegs) a.sgpr_base = 36;
                InputsBoth<vk::VertexInputAttributeDescription2EXT, vk::VertexInputBindingDescription2EXT>(fmt::format("vertex buffers at the edge {}", i), *MakeInputs(fetch), r(4), r(4));
                continue;
            }
            const auto c = MakeInputs(RandomFetch(r, r(20)));
            InputsBoth<vk::VertexInputAttributeDescription, vk::VertexInputBindingDescription>(fmt::format("vertex buffers {}", i), *c, r(4), r(4));
            InputsBoth<vk::VertexInputAttributeDescription2EXT, vk::VertexInputBindingDescription2EXT>(fmt::format("vertex buffers of the second kind {}", i), *c, r(4), r(4));
        }
    }
    if (what == 3) {
        const auto on_thread = MakeInputs({});
        for (u32 i = 0; i < n; ++i) BindCase(r, *on_thread->pipeline, i);
        const auto at_once = MakeInputs({});
        Pipeline &p = *at_once->pipeline;
        // The same pipeline on the scheduler without a thread.
        const auto address = reinterpret_cast<Scheduler **>(reinterpret_cast<u8 *>(&p) + 16);
        *address = direct;
        for (u32 i = 0; i < n; ++i) BindCase(r, p, n + i);
    }
    ref_said(0, nullptr, 0);
    device->properties.limits = limits;
    out[0] = checks;
    return bad;
}

// Nanoseconds for `n` calls: 0 vertex buffers, 1 binding, 2 building, 3 binding only the constants, 4 binding without a thread; `side` 1 is Blood.
REF u64 ref_pipelines_time(u32 what, u32 side, u32 n) {
    Random r{99};
    FillTables(r);
    Shader::Gcn::FetchShaderData fetch;
    for (u32 i = 0; i < 6; ++i) { // a character's usual attributes, in one table
        Shader::Gcn::VertexAttribute a{};
        a.semantic = u8(i);
        a.sgpr_base = 2;
        a.dword_offset = u8(i * 4);
        fetch.attributes.push_back(a);
    }
    const auto c = MakeInputs(fetch);
    Pipeline &p = *c->pipeline;
    p.uses_push_descriptors = true;
    WritesCase w;
    while (w.writes.size() < 12) { WritesCase one; RandomWrites(r, one, 1); if (one.writes[0].descriptorCount == 1 && one.views.empty() && one.buffers.size() + one.images.size() == 1) {
        w.writes.push_back(one.writes[0]);
        if (!one.buffers.empty()) { w.buffers.push_back(one.buffers[0]); w.writes.back().pBufferInfo = w.buffers.back().data(); }
        if (!one.images.empty()) { w.images.push_back(one.images[0]); w.writes.back().pImageInfo = w.images.back().data(); }
    } }
    Case build;
    build.key = RandomKey(r);
    build.key.num_color_attachments = 4;
    build.key.prim_type = AmdGpu::PrimitiveType::TriangleList;
    for (auto &b : build.key.color_buffers) b.blend_self_scale = 0;
    for (auto &b : build.key.blend_controls) b.color_func = b.alpha_func = AmdGpu::BlendControl::BlendFunc(0);
    build.infos[3] = &c->vs;
    // Formats of any device: a warning for each would be in the times.
    for (auto &b : build.key.color_buffers) b.data_format = AmdGpu::DataFormat::Format8_8_8_8, b.num_format = AmdGpu::NumberFormat::Unorm;
    build.preloading = true;
    build.sdata.multisampling.rasterizationSamples = vk::SampleCountFlagBits::e1;
    if (what == 3) w.writes.clear();
    if (what == 4) *reinterpret_cast<Scheduler **>(reinterpret_cast<u8 *>(&p) + 16) = direct;
    quiet = true;
    const auto begin = std::chrono::steady_clock::now();
    for (u32 i = 0; i < n; ++i) {
        if (what == 0) {
            VertexInputs<vk::VertexInputAttributeDescription2EXT> a;
            VertexInputs<vk::VertexInputBindingDescription2EXT> b;
            VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> d;
            VertexInputs<AmdGpu::Buffer> g;
            if (side) BloodInputs(*c->pipeline->GetFetchShader(), c->vs, a, b, d, g, 1, 1);
            else c->pipeline->GetVertexInputs(a, b, d, g, 1, 1);
        } else if (what == 1 || what > 2) {
            if (side) BloodBind(p, w.writes, w.push); else p.BindResources(w.writes, w.push);
            if (i % 64 == 63) p.scheduler.KickRecording(true);
        } else side ? Ported(build) : Original(build);
    }
    if (what == 1 || what > 2) p.scheduler.SyncRecording();
    const auto end = std::chrono::steady_clock::now();
    quiet = false;
    seen.clear();
    return u64((end - begin).count());
}

REF u32 ref_pipelines_scan(const char *text, s64 *out) {
    int w = 0, h = 0;
    const u32 n = std::sscanf(text, "%dx%d", &w, &h);
    out[0] = w;
    out[1] = h;
    return n == 2;
}
REF void ref_pipelines_result(int result, char *out) { std::strcpy(out, vk::to_string(vk::Result(result)).c_str()); }
PipelinesShared SharePipelines() { return {seen, quiet, next_handle, checks, bad, *threaded, u64(static_cast<VkDevice>(device->GetDevice())), Same, Said, reinterpret_cast<int &>(make_fails)}; }
Vulkan::Instance &PipelinesDevice() { return *device; }
