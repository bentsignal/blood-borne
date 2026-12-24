// Copies as the buffer cache gives them out, to the original's threads; copy_glue.cpp gives them to Blood's.
#include <thread>
#include <vector>
#include <cstring>
#include "bbport_copy.h"
#include "common/types.h"
#define REF extern "C" __declspec(dllexport)
#ifndef DOOR
#define DOOR(name) ref_copy_##name
#endif
static void CopyItem(const BbCopy::Item &item) {
    std::memcpy(reinterpret_cast<void *>(item.destination), reinterpret_cast<const void *>(item.source), item.size);
}
REF void DOOR(queue)(u64 from, u64 to, u64 size) { BbCopy::QueueCopy({CopyItem, nullptr, from, to, size, 0}); }
REF void DOOR(queue_many)(u64 from, u64 to, u64 size, u64 n) {
    for (u64 i = 0; i < n; ++i) BbCopy::QueueCopy({CopyItem, nullptr, from + i * size, to + i * size, size, 0});
}
REF void DOOR(async)(u64 from, u64 to, u64 size) {
    BbCopy::Async([from, to, size] { std::memcpy(reinterpret_cast<void *>(to), reinterpret_cast<const void *>(from), size); });
}
REF void DOOR(each)(u64 from, u64 to, u64 size, u64 chunk) {
    BbCopy::ParallelFor((size + chunk - 1) / chunk, [&](std::size_t i) {
        const u64 at = i * chunk;
        std::memcpy(reinterpret_cast<void *>(to + at), reinterpret_cast<const void *>(from + at), std::min(chunk, size - at));
    });
}
// The callback notes `value` in the list at `out`: a count, then values.
REF void DOOR(after)(u64 out, u64 value) {
    BbCopy::AfterCopies([out, value] { u64 *list = reinterpret_cast<u64 *>(out); list[1 + list[0]++] = value; });
}
REF void DOOR(wait)() { BbCopy::WaitAsync(); }
REF void DOOR(flush)() { BbCopy::FlushBatch(); }
// Threads that queue copies and end, each with its last few not flushed: those are lost, or run by the thread that
// gets the batch. The others must be there.
REF void DOOR(threads)(const u8 *from, u8 *to, u64 threads) {
    for (u64 t = 0; t < threads; t += 8) {
        std::vector<std::thread> all;
        for (u64 k = t; k < t + 8; k++) all.emplace_back([=] {
            for (u64 i = 0; i < 64; i++) DOOR(queue)(u64(from) + (k * 64 + i) * 512, u64(to) + (k * 64 + i) * 512, 512);
            BbCopy::FlushBatch();
            for (u64 i = 0; i < k % 5; i++) DOOR(queue)(u64(from) + (threads * 64 + k) * 512, u64(to) + (threads * 64 + k) * 512, 512);
        });
        for (auto &a : all) a.join();
    }
    BbCopy::WaitAsync();
}
