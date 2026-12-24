// The threads of the draw pipe and the bind helper run gpu/draw_pipe.blood. Their objects stay C++'s (vk_draw_pipe.h,
// vk_bind_helper.h): made here without the thread C++'s constructors start, and ended by C++'s destructors.
#pragma once
#include "port_gpu.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <stop_token>
#include <thread>
#include <x86intrin.h>
#include "bbport_threads.h"
#include "common/assert.h"
#include "common/thread.h"
#include <synchapi.h>
#define private public
// libc++ wakes only who sleeps in its own `wait`; Blood sleeps on the address itself.
#define notify_one() notify_one(), WakeByAddressSingle(&posted)
#include "video_core/renderer_vulkan/vk_bind_helper.h"
#undef notify_one
#define notify_one() notify_one(), WakeByAddressSingle(&wake)
#include "video_core/renderer_vulkan/vk_draw_pipe.h"
#undef notify_one
#undef private

namespace Vulkan {
BLOOD(void, gpu_pipe_run, (DrawPipe * pipe, const std::stop_token *stop))
BLOOD(void, gpu_helper_run, (BindHelper * helper, const std::stop_token *stop))

static std::unique_ptr<DrawPipe> NewDrawPipe(DrawPipe::Handler handler, void *context) {
    void *at = ::operator new(sizeof(DrawPipe), std::align_val_t{alignof(DrawPipe)});
    std::memset(at, 0, sizeof(DrawPipe));
    auto *pipe = static_cast<DrawPipe *>(at);
    pipe->handler = handler;
    pipe->context = context;
    pipe->ring.reset(new u8[DrawPipe::Capacity]());
    new (&pipe->thread) std::jthread([pipe](std::stop_token stop) {
        Common::SetCurrentThreadName("bb:DrawRec");
        DrawPipe::on_stage_b = true;
        pipe->stage_b_tid.store(u32(gettid()), std::memory_order_release);
        gpu_pipe_run(pipe, &stop);
    });
    return std::unique_ptr<DrawPipe>{pipe};
}
static void StartBindHelper(BindHelper &helper) {
    helper.thread = std::jthread([&helper](std::stop_token stop) {
        Common::SetCurrentThreadName("bb:TexBind");
        BindHelper::on_helper = true;
        gpu_helper_run(&helper, &stop);
    });
    helper.running = true;
}
} // namespace Vulkan
