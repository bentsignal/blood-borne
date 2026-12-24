// What the copy shader's shortcut (gpu/shader_hle.blood) is given: the dispatch, and in the tests functions in place of the
// renderer's.
#pragma once
#include "common/types.h"
#include "pipelines.h"

namespace Vulkan {
struct CopyDoors { // HLE_DOOR_... in gpu/shader_hle.blood
    u64 (*mapped)(u64 address, u64 size);                            // MemoryManager::ClampRangeSize
    u64 (*obtain)(void *r, u64 address, u32 size, u32 written, u64 *offset); // BufferCache::ObtainBuffer
    void (*copy)(void *r, u64 src, u64 dst, const void *copies, u64 count);  // Runtime::CopyBuffer
    u32 (*enabled)();                                                // MultiCopyShader is not switched off
    u64 (*align)(void *r);                                           // Instance::StorageMinAlignment
    u64 (*table)(void *r, const void *data, u64 size, u64 align, u64 *handle); // StreamBuffer::Copy
    void (*mark)(void *r);                                           // GpuProfiler::Mark
    void (*end_rendering)(void *r);
    u32 (*accessed)(void *r, u64 buffer, u64 offset, u64 size, u32 check_reads);
    void (*flush)(void *r);
    void (*access)(void *r, u64 buffer, u64 offset, u64 size, u64 stage, u64 access);
    u64 (*handle)(u64 buffer);
    s32 (*queue)(void *r);
    u64 device;
    void *scheduler;
    RecordDoors record;
};
struct CopyJob { // HLE_... in gpu/shader_hle.blood
    const void *info;
    const u32 *flat;
    const u32 *user_data;
    u64 user_count;
    u64 program_base;
    u64 program;
    u32 threads, dims[3];
    void *rasterizer;
    const CopyDoors *doors;
};
static_assert(sizeof(CopyDoors) == 144 && sizeof(CopyJob) == 80);

inline CopyJob MakeCopyJob(const Shader::Info &info, const AmdGpu::ComputeProgram &program, void *rasterizer, const CopyDoors *doors) {
    const auto user = info.UserData();
    return {&info, info.FlatUserData().data(), user.data(), user.size(), info.ProgramBase(), program.Address<u64>(), program.num_thread_x.full,
            {program.dim_x, program.dim_y, program.dim_z}, rasterizer, doors};
}
} // namespace Vulkan
