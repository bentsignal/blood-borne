// The rasterizer's functions, which are Blood, for the tests that call them as C++ does.
#include "port_gpu.h"
#include <csetjmp>
#include <source_location>
#include "bbport_toggles.h"
#include "common/assert.h"
#include "core/emulator_settings.h"
#include "core/libraries/kernel/process.h"
#include "core/memory.h"
#define private public
#include "video_core/amdgpu/liverpool.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#undef private
#include "video_core/renderer_vulkan/vk_compute_pipeline.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Vulkan {
BLOOD(void, gpu_rast_drain, (Rasterizer * self, u32 reason, u32 line, const char *function))
BLOOD(u32, gpu_rast_invalidate, (Rasterizer * self, u64 address, u64 bytes, u32 held))
BLOOD(void, gpu_rast_map, (u64 address, u64 bytes))

BLOOD(void, gpu_ras_post, (Rasterizer * self, const Pipeline *pipeline, const PreparedDraw *prepared, u32 indexed, u32 first, const void *cs, const void *indirect))
BLOOD(void, gpu_ras_record_draw, (Rasterizer * self, const GraphicsPipeline *pipeline, const PreparedDraw *prepared, u32 indexed, u32 first))
BLOOD(void, gpu_ras_record_indirect, (Rasterizer * self, const GraphicsPipeline *pipeline, u32 indexed, const void *indirect))
BLOOD(void, gpu_ras_record_dispatch, (Rasterizer * self, const ComputePipeline *pipeline))
BLOOD(void, gpu_ras_record_dispatch_indirect, (Rasterizer * self, const ComputePipeline *pipeline, u64 address, u32 size))

void Rasterizer::DrainDrawPipe(u32 reason, u32 line, const char *function) { gpu_rast_drain(this, reason, line, function); }

bool Rasterizer::InvalidateMemory(VAddr addr, u64 size, bool assume_locks) { return gpu_rast_invalidate(this, addr, size, assume_locks); }
void Rasterizer::MapMemory(VAddr addr, u64 size) { gpu_rast_map(addr, size); }

// Only gpu_tests/ref/rasterizer.cpp calls these; Blood calls its own.
void Rasterizer::PostDraw(const Pipeline *pipeline, const PreparedDraw *prepared, bool is_indexed, u32 index_offset, const AmdGpu::ComputeProgram *cs, const IndirectDraw *indirect) {
    gpu_ras_post(this, pipeline, prepared, is_indexed, index_offset, cs, indirect);
}
void Rasterizer::DrawRecord(const GraphicsPipeline *pipeline, const PreparedDraw *prepared, bool is_indexed, u32 index_offset) {
    gpu_ras_record_draw(this, pipeline, prepared, is_indexed, index_offset);
}
void Rasterizer::DrawIndirectRecord(const GraphicsPipeline *pipeline, bool is_indexed, const IndirectDraw &indirect) { gpu_ras_record_indirect(this, pipeline, is_indexed, &indirect); }
void Rasterizer::DispatchRecord(const ComputePipeline *pipeline) { gpu_ras_record_dispatch(this, pipeline); }
void Rasterizer::DispatchIndirectRecord(const ComputePipeline *pipeline, VAddr args, u32 size) { gpu_ras_record_dispatch_indirect(this, pipeline, args, size); }
} // namespace Vulkan
