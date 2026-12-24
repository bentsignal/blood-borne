// Comes before vk_pipeline_cache.h where Blood has the pipeline cache.
#pragma once
#include "common/types.h"
// PipelineCache has a member of this type for the C++ recompiler: here it is only its room, so that nothing of that is linked.
#define Pools OriginalPools
#include "shader_recompiler/recompiler.h"
#undef Pools
namespace Shader {
struct Pools { alignas(OriginalPools) char room[sizeof(OriginalPools)]; };
} // namespace Shader
