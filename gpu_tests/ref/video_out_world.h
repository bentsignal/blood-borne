// What gpu/video_out.blood calls: a table, so that gpu_tests can put another world in its place, with its own clock,
// and run the original in the same one. The order is that of the W_ constants there. Times are std::chrono's steady
// clock in nanoseconds. Everything is 8 bytes wide.
#pragma once
#include "common/types.h"
struct VideoOutWorld {
    u64 (*vblank_hz)();
    u64 (*frame_limit)();
    u64 (*flip_limit)(); // the address of the limit while frames are generated, 32 bits
    void (*set_port)(void *port);
    void (*send_flip)(void *port, s64 index, s64 arg);       // later, on the command thread: gpu_vo_submit_now
    void (*on_flip_irq)(void *port, u64 buffer, s64 arg);    // at the frame's end of pipe: gpu_vo_irq
    void (*present)(void *frame, u64 hdr);
    void (*present_blank)();
    void *(*prepare)(void *group, u64 address);
    void *(*prepare_blank)();
    u64 (*surface)(void *group, u64 address);                // 0 when it failed
    void (*capture_buffer)(u64 address);
    void (*capture_flip)(u64 address);
    void (*hang_flip)();
    u64 (*submit_end)();
    void (*gpu_work)(void *frame);
    u64 (*pacing)();                                         // bits: 1 paces frames, 2 initialized, 4 limits vblank presets
    u64 (*present_target)(u64 id);
    void (*present_shown)(u64 target);
    void (*vblanks_per_flip)(u64 n);
    u64 (*event_add)(s64 queue, void *udata, void *port);    // 0: no such queue
    void (*event_trigger)(s64 queue, u64 data);
    void (*event_remove)(s64 queue);
    u64 (*process_time)();
    u64 (*tsc)();
    u64 (*logs)(u64 level);
    void (*log)(u64 level, const char *file, u64 line, const char *function, const char *text);
    void (*sleep_accurate)(u64 ns);
    void (*sleep_precise)(u64 until);
    u64 (*counters)();                                       // an array of addresses, the C_ constants there
    // Blood's own, which it fills in itself.
    u64 (*now)();
    void (*sleep)(u64 until);
    u64 (*wait)(void *condition, void *lock, u64 until);     // 1 when `until` has come
    void (*yield)();
};
