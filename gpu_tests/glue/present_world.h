// What gpu/swapchain.blood, gpu/passes.blood and gpu/presenter.blood know and call: a table, so that gpu_tests can put a
// made-up world in its place and run the original in the same one. The order is that of the PW_ constants in
// gpu/present_world.blood. Everything is 8 bytes wide. In the game vk_presenter.cpp fills only the shaders, the schedulers,
// frame generation and the last part; the other facts and functions are Blood's.
#pragma once
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
struct PresentGenerate;
struct PresentWorld {
    // For the swapchain.
    VkSurfaceKHR surface;
    u64 graphics_family, present_family;
    VkQueue graphics_queue, present_queue;
    u64 flags; // PRESENT_CAN_ and PRESENT_WANT_ there
    u64 frame_limit;
    const char *present_mode;
    u64 (*window)(); // width, and height << 32
    u64 (*on_hdr_display)();
    u64 (*refresh_hz)();
    // For the passes: shaders and their sizes in bytes; the presenter: schedulers, and their lock.
    struct { const u32 *code; u64 bytes; } triangle, post_process, easu, rcas;
    u64 rcas_attenuation; // a float's bits
    void *draw, *present, *flip;
    void *submit_lock;
    void (*end_rendering)(void *scheduler);
    VkCommandBuffer (*commands)(void *scheduler);
    u64 (*tick)(void *scheduler);
    VkSemaphore (*semaphore)(void *scheduler);
    void (*flush)(void *scheduler, void *info); // Vulkan::SubmitInfo
    void (*wait)(void *scheduler, u64 tick);
    void (*wait_submitted)(void *scheduler);
    void (*finish)(void *scheduler);
    void (*set_queue)(void *scheduler, VkQueue queue);
    VkQueue (*queue)(void *scheduler);
    /// When the GPU is done with what is recorded so far: function(copy of the four words). `at_once`: on the thread that
    /// waits for it, not when the scheduler next looks.
    void (*later)(void *scheduler, u64 at_once, void (*function)(const u64 *words), const u64 *words);
    // The picture to show.
    u64 (*display)(u64 address, u64 *image_and_size); // the upscaler's for this address: 1, else 0
    u64 (*find)(const void *attribute, u64 address);  // the texture cache's, brought up to date: its number
    void (*to_copy)(u64 image, u64 *image_and_size);  // ready to be copied from
    void (*to_read)(u64 image, u64 format, u64 *view_and_size);
    // Frame generation.
    u64 (*wanted)();
    u64 (*wanted_count)();
    u64 (*overlaps)();
    VkImageView (*hudless)(u64 format, u64 *size);
    u64 (*generate)(struct PresentGenerate *what, const void *outputs); // up to 3 of FrameGenerator::Output
    void (*skip)();
    void (*release)();
    void (*ticket)(u64 *semaphore_and_tick);
    void (*drain)();
    // The rest.
    void (*overlay_presented)();
    u64 (*overlay_visible)();
    void (*overlay_draw)(VkCommandBuffer commands, VkImageView view, u64 size);
    void (*next_frame)();
    void (*lost)(const char *where);
    void (*over_budget)(const char *what);
    // gpu_tests' clock; none in the game, where Blood has its own.
    u64 (*now)();
    void (*sleep)(u64 ns);
    void (*yield)();
    // In the game only.
    const void *instance, *window_object, *rasterizer;
};
struct PresentGenerate {
    VkCommandBuffer commands; // may be another one afterwards
    VkImage color;
    VkImageView color_view;
    VkImage hudless;
    VkImageView hudless_view;
    u32 color_usage, width, height, count;
};
