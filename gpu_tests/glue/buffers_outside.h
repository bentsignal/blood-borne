// What Blood's buffer cache uses of the C++ around it: the table in gpu/buffers_outside.blood, in the same order.
// Null: Blood calls its own pieces. `gpu_tests/ref/buffers.cpp` fills all of it with stand-ins.
#pragma once
#include <cstdint>
struct BuffersOutside {
    using u64 = std::uint64_t; using u32 = std::uint32_t;
    void (*watch)(void *pages, u64 base, u64 *mask, u32 track, u32 read);
    u64 (*tick)(void *scheduler);
    u32 (*is_free)(void *scheduler, u64 tick);
    void (*wait)(void *scheduler, u64 tick, u32 then_run);
    void (*finish)(void *scheduler);
    void *(*commands)(void *scheduler);
    void (*later)(void *scheduler, void (*run)(u64), u64 a);
    void (*queue_copy)(void *scheduler, const u64 *item);
    void (*start_copy)(const u64 *item);
    void (*parallel)(u64 n, void (*run)(u64, u64), u64 a);
    void (*staging)(void *pool, u64 *out, u64 size, u32 kind, u64 alignment);
    u64 (*reserve)(void *stream, u64 size, u64 alignment);
    u64 (*map)(void *stream, u64 size, u64 alignment);
    void (*commit)(void *stream);
    void (*make)(void *instance, void *at, u64 address, u64 size);
    void (*free)(void *buffer);
    void (*flush)(void *buffer, u64 offset, u64 size);
    void (*invalidate)(void *buffer, u64 offset, u64 size);
    void (*copy)(void *runtime, void *from, void *to, const void *copies, u64 n);
    void (*fill)(void *runtime, void *buffer, u64 offset, u64 size, u32 value);
    void (*read_game)(void *memory, u64 address, void *to, u64 size);
    void (*write_game)(void *memory, u64 address, const void *from, u64 size);
    void (*on_gpu_thread)(void *liverpool, void (*run)(u64, u64, u64), u64 a, u64 b, u64 c);
    u32 (*is_meta)(void *textures, u64 address);
    u64 (*images_at)(void *textures);
    u32 (*find_image)(void *textures, u64 address, u64 size);
    void *(*image)(void *textures, void *runtime, u32 image);
    void (*tile)(void *textures, void *image, void *copies, u64 n, void *buffer, u64 offset);
    void (*over_budget)();
    void (*lost)(void *instance, const char *where);
    u32 (*memory_use)(void *instance, u64 *out);
    void (*log)(u32 line, u64 a, u64 b);
    const void *pages, *scheduler, *runtime, *pool, *liverpool, *memory, *textures, *instance;
    void *queue, *readback_queue;
    u64 queue_family;
    void *timeline;
    u64 max_bytes, integrated, uniform_step, storage_step, readbacks;
    const void *off;
    u64 timed;
    void *tracker_faults, *hot_pages, *fault_wait, *gpu_wait, *upload_held, *resident, *uploaded;
};
static_assert(sizeof(BuffersOutside) == 464);
