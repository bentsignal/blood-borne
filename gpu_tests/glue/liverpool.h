// amdgpu/liverpool.cpp is gpu/queues.blood now, with pm4, graphics_packets, compute_packets and fences.blood beside it:
// here are the thread, the functions other threads send it, and what of the renderer the command queues use.
#include "port_gpu.h"
#include <cstring>
#include "bbport_copy.h"
#include "bbport_toggles.h"
#include "bbport_write_log.h"
#include "command_world.h"
#include "common/assert.h"
#include "common/thread.h"
#include "core/emulator_settings.h"
#include "core/libraries/kernel/process.h"
#include "core/memory.h"
#include "core/platform.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/amdgpu/pm4_cmds.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"

namespace AmdGpu {
BLOOD(void, gpu_commands_open, (Liverpool * cp, const CpWorld *world))
BLOOD(void, gpu_commands_loop, (Liverpool * cp))
BLOOD(void, gpu_commands_stop, (Liverpool * cp))
BLOOD(void, gpu_submit_graphics, (Liverpool * cp, const u32 *dcb, u64 dcb_words, const u32 *ccb, u64 ccb_words))
BLOOD(void, gpu_submit_compute, (Liverpool * cp, u32 queue, const u32 *acb, u64 words))
BLOOD(u64, gpu_pm4_hash, (u64 checksum, const u32 *words, u32 count))
BLOOD(u64, gpu_pm4_apply, (Regs * regs, const PM4Header *packet, u64 checksum, RegDirty *dirty))
BLOOD(void, gpu_eop_signal, (const void *eop))

namespace {
Vulkan::Rasterizer &R(void *r) { return *static_cast<Vulkan::Rasterizer *>(r); }

// No exception leaves here: Blood's frames cannot be unwound, and the original's tasks ended the game too.
template <typename Func>
u64 Caught(Func &&func) {
    try {
        if constexpr (std::is_void_v<decltype(func())>) {
            func();
            return 0;
        } else {
            return static_cast<u64>(func());
        }
    } catch (const std::exception &e) {
        UNREACHABLE_MSG("Unhandled exception: {}", e.what());
    }
}

u64 Drain(void *r, u64 reason, u64 line) {
    const char *function = line == 192    ? "Process"
                           : line == 97   ? "ProcessCommands"
                           : line == 473  ? "ProcessCeUpdate"
                           : line == 1511 ? "ProcessCompute"
                                          : "ProcessGraphics";
    return Caught([&] { R(r).DrainDrawPipe(static_cast<u32>(reason), static_cast<u32>(line), function); });
}

u64 Draw(void *r, u64 what, u64 first, const void *prepared, u64 packet) {
    return Caught([&] {
        const auto at = reinterpret_cast<const void *>(packet);
        R(r).ScopeMarker(what & 2   ? "gfx:{}:DrawIndexOffset2"
                         : what & 1 ? "gfx:{}:DrawIndex2"
                                    : "gfx:{}:DrawIndexAuto",
                         fmt::make_format_args(at), [&] {
                             R(r).Draw(what & 1, static_cast<u32>(first),
                                       static_cast<const Vulkan::PreparedDraw *>(prepared));
                         });
    });
}

u64 DrawIndirect(void *r, const CpIndirect *a) {
    static constexpr const char *names[] = {"gfx:{}:DrawIndirect", "gfx:{}:DrawIndirectMulti",
                                            "gfx:{}:DrawIndexIndirect", "gfx:{}:DrawIndexIndirectMulti",
                                            "gfx:{}:DrawIndexIndirectCountMulti"};
    return Caught([&] {
        const auto at = reinterpret_cast<const void *>(a->packet);
        R(r).ScopeMarker(names[a->which], fmt::make_format_args(at), [&] {
            R(r).DrawIndirect(a->indexed != 0, a->args, static_cast<u32>(a->offset), static_cast<u32>(a->stride),
                              static_cast<u32>(a->most), a->count, static_cast<u16>(a->vertex_sgpr),
                              static_cast<u16>(a->instance_sgpr));
        });
    });
}

/// Around a dispatch of queue `queue`.
void Marked(void *r, u64 queue, u64 packet, const char *graphics, const char *compute, auto &&func) {
    const auto at = reinterpret_cast<const void *>(packet);
    const u32 vqid = static_cast<u32>(queue);
    if (queue == ~0ull) {
        R(r).ScopeMarker(graphics, fmt::make_format_args(at), func);
    } else {
        R(r).ScopeMarker(compute, fmt::make_format_args(vqid, at), func);
    }
}

u64 Dispatch(void *r, u64 queue, u64 packet) {
    return Caught([&] {
        Marked(r, queue, packet, "gfx:{}:DispatchDirect", "asc[{}]:{}:DispatchDirect",
               [&] { R(r).DispatchDirect(); });
    });
}

u64 DispatchIndirect(void *r, u64 address, u64 offset, u64 queue, u64 packet) {
    constexpr u32 size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
    const auto run = [&] { R(r).DispatchIndirect(address, static_cast<u32>(offset), size); };
    return Caught([&] {
        if (queue == ~0ull - 1) {
            run();
        } else {
            Marked(r, queue, packet, "gfx:{}:DispatchIndirect", "asc[{}]:{}:DispatchIndirect", run);
        }
    });
}

u64 Fence(u64 address, u64 value, u64 bytes) {
    return Caught([&] {
        BbWriteLog::Note(address, &value, bytes, BbWriteLog::Fence);
        const auto to = reinterpret_cast<void *>(address);
        if (!Core::Memory::Instance()->TryWriteBacking(to, &value, static_cast<u32>(bytes))) {
            std::memcpy(to, &value, bytes);
        }
    });
}

u64 AfterCopies(void *r, u64 where, const void *data) {
    return Caught([&] {
        const auto signal = [eop = *static_cast<const PM4CmdEventWriteEop *>(data)] { gpu_eop_signal(&eop); };
        if (where == 0) {
            BbCopy::AfterCopies(signal);
        } else {
            R(r).SignalAfterHostCopies(signal);
        }
    });
}

u64 Marker(void *r, u64 what, const char *text, u64 bytes, u64 color) {
    return Caught([&] {
        switch (what) {
        case 0: R(r).ScopeMarkerBegin(std::string_view{text, bytes}, true); break;
        case 1: R(r).ScopedMarkerInsertColor(std::string_view{text, bytes}, static_cast<u32>(color), true); break;
        default: R(r).ScopeMarkerEnd(true); break;
        }
    });
}
} // namespace

Liverpool::Liverpool() : guest_markers_enabled{EmulatorSettings.IsVkGuestMarkersEnabled()} {
    num_counter_pairs = Libraries::Kernel::sceKernelIsNeoMode() ? 16 : 8;
    const CpWorld world{
        .commands = [](void *cp) { return Caught([&] { static_cast<Liverpool *>(cp)->ProcessCommands(); }); },
        .drain = Drain,
        .wait_signals = [](void *r) { return Caught([&] { R(r).WaitDeferredSignals(); }); },
        .wait_copies = [](void *r) { return Caught([&] { R(r).WaitHostCopies(); }); },
        .draw = Draw,
        .draw_indirect = DrawIndirect,
        .dispatch = Dispatch,
        .dispatch_indirect = DispatchIndirect,
        .fill = [](void *r, u64 to, u64 bytes, u64 value, u64 gds) {
            return Caught([&] { R(r).FillBuffer(to, static_cast<u32>(bytes), static_cast<u32>(value), gds != 0); });
        },
        .copy = [](void *r, u64 to, u64 from, u64 bytes, u64 gds) {
            return Caught([&] { R(r).CopyBuffer(to, from, static_cast<u32>(bytes), gds & 1, (gds & 2) != 0); });
        },
        .read_gds = [](void *r, u64 offset) { return Caught([&] { return R(r).ReadDataFromGds(static_cast<u32>(offset)); }); },
        .in_order = [](void *r, void *task, const void *data, u64 bytes, u64 toggle) {
            return Caught([&] { return R(r).RunInOrder(reinterpret_cast<void (*)(Vulkan::Rasterizer &, const u8 *)>(task), data, static_cast<u32>(bytes), toggle); });
        },
        .pipe_head = [](void *r) { return R(r).DrawPipeHead(); },
        .pipe_reached = [](void *r, u64 place) { return u64{R(r).DrawPipeReached(place)}; },
        .pipe_idle = [](void *r) { return u64{R(r).DrawPipeIdle()}; },
        .pending_write = [](void *r, u64 address, u64 bytes) { return Caught([&] { R(r).NotePendingGpuWrite(address, bytes); }); },
        .downloads = [](void *r) { return Caught([&] { R(r).ProcessDownloadImages(); }); },
        .finish = [](void *r) { return Caught([&] { R(r).Finish(); }); },
        .frame_end = [](void *r) { return Caught([&] { R(r).OnSubmit(); R(r).Flush(); }); },
        .retire = [](void *r) { return Caught([&] { R(r).RetireSubmission(); }); },
        .fence = Fence,
        .after_copies = AfterCopies,
        .irq = [](u64 id) -> u64 { return IRQ_SIGNAL(id); },
        .marker = Marker,
        .recording = [](u64) { return u64{Vulkan::DrawPipe::OnStageB()}; },
        .clock = [](u64 which) { return which == 0 ? GetGpuClock64() : GetGpuPerfCounter(); },
        .prep = [](void *r) { return reinterpret_cast<u64>(&R(r).GetDrawPreparation()); },
        .stats = BbStats::enabled,
        .packets = &BbStats::pm4_packets,
        .submissions = &BbStats::submissions,
        .idle_ns = &BbStats::gpu_idle_ns,
        .toggles = &runtime_disabled_optimizations,
        .copy_buffers = EmulatorSettings.IsCopyGpuBuffers(),
    };
    gpu_commands_open(this, &world);
    process_thread = std::jthread{std::bind_front(&Liverpool::Process, this)};
}

Liverpool::~Liverpool() {
    gpu_commands_stop(this);
    process_thread.join();
}

void Liverpool::ProcessCommands() {
    if (num_commands == 0) {
        return;
    }
    // Commands touch the caches and the scheduler. None may run before the drain: one queued by a
    // guest thread after a check that saw none would run beside the draw recording thread.
    if (rasterizer) {
        rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonCommands, 97, "ProcessCommands");
    }
    while (true) {
        Common::UniqueFunction<void> callback{};
        {
            std::scoped_lock lk{submit_mutex};
            if (command_queue.empty()) return; // the others that `num_commands` counts are Blood's
            callback = std::move(command_queue.front());
            command_queue.pop();
            --num_commands;
        }
        if (BbStats::enabled) {
            BbStats::gpu_commands.fetch_add(1, std::memory_order_relaxed);
        }
        callback();
    }
}

void Liverpool::Process(std::stop_token) {
    Common::SetCurrentThreadName("shadPS4:GpuCommandProcessor");
    gpu_id = std::this_thread::get_id();
    gpu_tid = gettid();
    gpu_commands_loop(this);
}

void Liverpool::SubmitGfx(std::span<const u32> dcb, std::span<const u32> ccb) {
    gpu_submit_graphics(this, dcb.data(), dcb.size(), ccb.data(), ccb.size());
}
void Liverpool::SubmitAsc(u32 gnm_vqid, std::span<const u32> acb) {
    gpu_submit_compute(this, gnm_vqid, acb.data(), acb.size());
}
u64 Liverpool::HashRegisterPacket(u64 checksum, const u32 *words, u32 count) {
    return gpu_pm4_hash(checksum, words, count);
}
void Liverpool::ApplyGraphicsRegisterPacket(Regs &regs, const PM4Header *packet, u64 &checksum, RegDirty *dirty) {
    checksum = gpu_pm4_apply(&regs, packet, checksum, dirty);
}
} // namespace AmdGpu
