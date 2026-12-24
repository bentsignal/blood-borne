// The made-up world of low latency, the swapchain and the presenter: a clock, a driver that answers by chance, and the
// text of all that a side does. The same series of calls runs in the original and in Blood; the texts must be equal.
#pragma once
#include "common/types.h"
#include <chrono>
#include <random>
#include <string>
#include <windows.h>

namespace PresentSim {
extern s64 now; // nanoseconds
extern std::string text;
extern std::mt19937_64 randoms;
u64 Below(u64 n);
void Note(const char *format, ...);
int Print(const char *format, ...); // the original's printf
void Log(const char *file, int line, const char *function, const std::string &message);
void Env(const char *name, const char *value);
/// Lines that differ; the first are printed. Counts all in `lines`.
u64 Differ(const std::string &original, const std::string &blood, u64 *lines);

/// While it lives, what Blood prints goes into the text, before what is noted next.
struct Capture {
    HANDLE before[2]{}, read{}, write{};
    bool on;
    explicit Capture(bool blood);
    ~Capture();
    void Take();
};

/// Low latency for the presenter's runs (low_latency.cpp): Reflex with its log, or nothing at all, from the start.
/// `functions` are Blood's or null; `world` is what gpu_tests/low_latency.blood makes.
void LowStart(const void *functions, const void *world, bool reflex);
/// The game submits a frame, and the GPU thread flips it: its number.
u64 LowFrame(const void *functions);
} // namespace PresentSim

namespace std::chrono {
struct LowClock {
    using duration = nanoseconds;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = std::chrono::time_point<LowClock>;
    static constexpr bool is_steady = true;
    static time_point now() { return time_point{duration{PresentSim::now}}; }
};
} // namespace std::chrono
namespace std { template <class... A> int LowPrintf(const char *f, A... a) { return PresentSim::Print(f, a...); } }
