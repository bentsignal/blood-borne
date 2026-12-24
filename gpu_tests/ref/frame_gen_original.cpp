// FLAGS OF shadps4/video_core/renderer_vulkan/vk_frame_generation.cpp
// The original frame generation, whose calls of FSR 3.1's library are written down first (frame_gen.h).
#include <algorithm>
#include <array>
#include <tsl/robin_map.h>
#include "video_core/renderer_vulkan/vk_common.h"
#include <vk_mem_alloc.h>
#include "ffx_vk_fsr3_3_1_5_bridge.h"
extern "C" {
decltype(ffxVkFsr3_3_1_6FrameGenerationContextCreate) FgCreate;
decltype(ffxVkFsr3_3_1_6FrameGenerationContextDestroy) FgDestroy;
decltype(ffxVkFsr3_3_1_6FrameGenerationContextGetMemoryUsage) FgMemory;
decltype(ffxVkFsr3_3_1_6FrameGenerationContextRecordPrepare) FgPrepare;
decltype(ffxVkFsr3_3_1_6FrameGenerationContextRecordDispatch) FgDispatch;
decltype(ffxVkFsr3_3_1_6FrameGenerationContextRetireFrame) FgRetire;
}
#define ffxVkFsr3_3_1_6FrameGenerationContextCreate FgCreate
#define ffxVkFsr3_3_1_6FrameGenerationContextDestroy FgDestroy
#define ffxVkFsr3_3_1_6FrameGenerationContextGetMemoryUsage FgMemory
#define ffxVkFsr3_3_1_6FrameGenerationContextRecordPrepare FgPrepare
#define ffxVkFsr3_3_1_6FrameGenerationContextRecordDispatch FgDispatch
#define ffxVkFsr3_3_1_6FrameGenerationContextRetireFrame FgRetire
#include "../../old/gpu/shadps4/video_core/renderer_vulkan/vk_frame_generation.cpp"
