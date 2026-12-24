// The class of the pipeline cache (gpu_tests/glue/pipeline_cache_class.h) under another name, beside the original.
#include <array>
#include <atomic>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include "video_core/renderer_vulkan/vk_common.h"
#include "bbport_guest_memory.h"
#include "bbport_toggles.h"
#include "core/emulator_settings.h"
#include "core/signals.h"
#include "port_gpu.h"
#include "../glue/command_world.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/cache_storage.h"
#include "video_core/renderer_vulkan/vk_compute_pipeline.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/shader_build.h"
#define PipelineCache BloodPipelineCache
#define NoteStaleVertexInputs BloodNoteStaleVertexInputs
#define g_bb_compile_ns blood_compile_ns
#define g_bb_compiles blood_compiles
#include "pipeline_world.h"
#include "pipeline_cache.h"
#define REF extern "C" __declspec(dllexport)
BLOOD(void, gpu_cache_open, (const char *serial, u64 n))
BLOOD(void, gpu_cache_close, ())
#include "../glue/pipeline_cache_class.h"
namespace Vulkan {
BLOOD(void, gpu_pcache_new, (PipelineCache * self, const Instance *instance, Scheduler *scheduler, AmdGpu::Liverpool *liverpool, u32 sparse_shift))
BLOOD(void, gpu_pcache_close, ())
BLOOD(PrepHand *, gpu_pcache_worker, (AmdGpu::Regs * regs, PrepHand *old))
BLOOD(u64, gpu_pcache_prepare, (PrepHand * hand))
BLOOD(void, gpu_pcache_auxiliary, (u32 kind, const Shader::RuntimeInfo *runtime, std::vector<u32> *out))
BLOOD(void, gpu_pcache_motion, (u32 storage, u64 params, u64 positions))
BLOOD(u32, gpu_pcache_fault, (void *context, void *address))
} // namespace Vulkan
using namespace Vulkan;
void BloodCacheFilesClose() { gpu_cache_close(); }
bool BloodCacheFault(void *context, void *address) { return gpu_pcache_fault(context, address) != 0; }
void BloodCacheAuxiliary(u32 kind, const Shader::RuntimeInfo &runtime, std::vector<u32> &out) { gpu_pcache_auxiliary(kind, &runtime, &out); }
void BloodCacheMotion(bool storage, u64 params, u64 positions) { gpu_pcache_motion(storage, params, positions); }

using Attribute = Shader::Gcn::VertexAttribute;
static BloodPipelineCache &Of(void *p) { return *static_cast<BloodPipelineCache *>(p); }
static AmdGpu::Regs *hand_of;
static PrepHand *hand;
static void Hand(AmdGpu::Regs *regs) {
    if (hand_of == regs) return;
    if (hand) gpu_pcache_worker(nullptr, hand);
    hand = regs ? gpu_pcache_worker(regs, nullptr) : nullptr;
    hand_of = regs;
}
// Blood reads the formats' features from a table at the instance's field for the profiler (gpu/device.blood).
template <auto Formats, auto Table> struct OpenInstance {
    friend void GiveFormats(Instance &i) {
        struct More { u64 format, features; };
        if (i.*Table) return;
        auto *all = static_cast<u64 *>(std::calloc(256 + 2 * 64, sizeof(u64)));
        auto *more = reinterpret_cast<More *>(all + 256);
        for (const auto &[format, features] : i.*Formats) {
            const u64 known = u64(VkFormatFeatureFlags2(features.optimalTilingFeatures | features.bufferFeatures)) | 1ull << 63;
            if (u32(format) < 256) all[u32(format)] = known;
            else *more++ = {u64(format), known};
        }
        i.*Table = reinterpret_cast<std::remove_reference_t<decltype(i.*Table)>>(all);
    }
};
void GiveFormats(Instance &);
template struct OpenInstance<&Instance::format_properties, &Instance::profiler_context>;
extern const CacheSide blood_cache{
    .make = [](const Instance &i, Scheduler &s, AmdGpu::Liverpool *l, u32 shift) -> void * {
        GiveFormats(const_cast<Instance &>(i));
        auto *made = static_cast<BloodPipelineCache *>(std::calloc(1, sizeof(BloodPipelineCache)));
        if (EmulatorSettings.IsPipelineCacheEnabled()) gpu_cache_open("CUSA00900", 9);
        gpu_pcache_new(made, &i, &s, l, shift);
        return made;
    },
    .drop = [](void *p) { Hand(nullptr); gpu_pcache_close(); std::free(p); },
    .graphics = [](void *p, DrawIndirectParams params, const PreparedDraw *prepared) { return Of(p).GetGraphicsPipeline(params, prepared); },
    .compute = [](void *p) { return Of(p).GetComputePipeline(); },
    .warm_up_motion = [](void *p) { Of(p).WarmUpMotion(); },
    .profile = [](void *p) -> const Shader::Profile & { return Of(p).GetProfile(); },
    .used = [](void *p) { return Of(p).UsedPrepared(); },
    .prepare = [](void *, AmdGpu::Regs &regs, PreparedDraw &d) {
        Hand(&regs);
        const u64 n = gpu_pcache_prepare(hand);
        if (n > MaxShaderStages) return false;
        std::memcpy(&d.key, hand->key, sizeof d.key);
        d.num_stages = u32(n);
        for (u64 i = 0; i < n; ++i) {
            const auto &s = static_cast<const PrepWorker::Stage *>(hand->stages)[i];
            d.stages[i] = {.program = s.program, .hash = s.hash, .hw_stage = s.hw_stage, .pgm_base = s.pgm_base, .flat = s.flat->data(), .flat_size = u32(s.flat->size())};
        }
        const auto *first = static_cast<const Attribute *>(hand->attributes), *last = static_cast<const Attribute *>(hand->attributes_end);
        PreparedVertex(d, static_cast<const Shader::Info *>(hand->vertex), hand->vertex ? std::span{first, last} : std::span<const Attribute>{});
        return true;
    },
};
