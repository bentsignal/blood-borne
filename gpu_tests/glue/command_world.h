// What gpu/queues.blood and gpu/draw_prep.blood call: tables, in the order of the CPX_ and DPX_ constants there.
// Everything is 8 bytes wide.
#pragma once
#include "common/types.h"

struct CpIndirect { // CPV_ARGS there
    u64 which, packet, indexed, args, offset, stride, most, count, vertex_sgpr, instance_sgpr;
};

struct CpWorld {
    u64 (*commands)(void *cp);                                    // runs what other threads sent
    u64 (*drain)(void *r, u64 reason, u64 line);                  // `line` of the original, for BB_FRAME_STATS
    u64 (*wait_signals)(void *r);
    u64 (*wait_copies)(void *r);
    u64 (*draw)(void *r, u64 what, u64 first, const void *prepared, u64 packet); // 1 indexed, 2 DrawIndexOffset2
    u64 (*draw_indirect)(void *r, const CpIndirect *args);
    u64 (*dispatch)(void *r, u64 queue, u64 packet);              // the compute queue, or ~0 for the graphics queue
    u64 (*dispatch_indirect)(void *r, u64 address, u64 offset, u64 queue, u64 packet); // also ~0 - 1: no marker
    u64 (*fill)(void *r, u64 to, u64 bytes, u64 value, u64 gds);
    u64 (*copy)(void *r, u64 to, u64 from, u64 bytes, u64 gds);   // 1 to the GPU's memory, 2 from it
    u64 (*read_gds)(void *r, u64 offset);
    u64 (*in_order)(void *r, void *task, const void *data, u64 bytes, u64 toggle);
    u64 (*pipe_head)(void *r);
    u64 (*pipe_reached)(void *r, u64 place);
    u64 (*pipe_idle)(void *r);
    u64 (*pending_write)(void *r, u64 address, u64 bytes);
    u64 (*downloads)(void *r);
    u64 (*finish)(void *r);
    u64 (*frame_end)(void *r);
    u64 (*retire)(void *r);
    u64 (*fence)(u64 address, u64 value, u64 bytes);
    u64 (*after_copies)(void *r, u64 where, const void *eop);     // 0 on the copy threads, 1 on the recording thread
    u64 (*irq)(u64 id);
    u64 (*marker)(void *r, u64 what, const char *text, u64 bytes, u64 color); // 0 push, 1 push with a color, 2 pop
    u64 (*recording)(u64);
    u64 (*clock)(u64 which);
    u64 (*prep)(void *r);
    u64 stats;                                                    // BB_FRAME_STATS=1
    void *packets, *submissions, *idle_ns;
    const void *toggles;
    u64 copy_buffers;                                             // BB_COPY_GPU_BUFFERS
};

// What C++ finds for a draw that is prepared: HAND_ in draw_prep.blood.
struct PrepHand {
    const void *key, *stages, *vertex, *attributes, *attributes_end;
    const void *infos[6];
};

struct PrepWorld {
    u64 (*prepare)(PrepHand *hand);                               // how many stages, ~0 when it is left to the command thread
    u64 (*keep)(void *prep, void *block);                         // makes the block the current one
    u64 (*drop)(void *prep);
    u64 (*read)(void *to, u64 from, u64 bytes);                   // memory of the game that may not be there
    u64 (*hash)(const void *data, u64 bytes);
};
