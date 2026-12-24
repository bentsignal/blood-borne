// What the tests call of PipelineCache as C++ does; it is gpu/pipeline_cache.blood. pipeline_cache_blood.cpp has it, too,
// under another name.
#include "port_gpu.h"
#include "pipeline_world.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {
BLOOD(const GraphicsPipeline *, gpu_pcache_graphics, (const PreparedDraw *prepared, u32 vertex_sgpr, u32 instance_sgpr))
BLOOD(const ComputePipeline *, gpu_pcache_compute, ())
BLOOD(void, gpu_pcache_warm_up_motion, ())
BLOOD(void, gpu_pcache_note_frame, ())
BLOOD(void, gpu_pcache_note_stale, ())

struct PipelineCache::PreloadJob {};
struct PipelineCache::BuildWorkers {};

void PipelineCache::WarmUpMotion() { gpu_pcache_warm_up_motion(); }
void PipelineCache::NoteMotionFrame() { gpu_pcache_note_frame(); }
void NoteStaleVertexInputs() { gpu_pcache_note_stale(); }

const GraphicsPipeline *PipelineCache::GetGraphicsPipeline(const DrawIndirectParams params, const PreparedDraw *prepared) {
    return gpu_pcache_graphics(prepared, params.vertex_sgpr_offset, params.instance_sgpr_offset);
}
const ComputePipeline *PipelineCache::GetComputePipeline() { return gpu_pcache_compute(); }
} // namespace Vulkan
