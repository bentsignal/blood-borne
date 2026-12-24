// The swapchain, the passes and the presenter for gpu_tests/present.blood: the steps that both sides take, the original
// first, over a made-up driver (present_driver.h). What each asks of the driver and of the classes around it
// (present_side.h), what it returns and what it prints is a text; the texts must be equal.
#define SimVulkan VulkanSteps
#include "present_side.h"
#undef printf
#undef steady_clock
#undef Vulkan
#undef BbSettings
#include "present_driver.h"
#define REF extern "C" __declspec(dllexport)

namespace PresentSim {
State state;
bool quiet;
void BloodSettings(std::atomic<int> *at);

namespace {
// What gpu_tests/present.blood tells: low latency's functions and world, where Blood has its variables, its device
// (instance, physical, device, allocator), its settings, its table of Vulkan's functions and the driver's places in it.
struct Given {
    const void *latency, *latency_world;
    u8 *variables;
    u64 *device;
    u8 *settings;
    void **table;
    u64 slots[std::size(driver)];
};
std::string folder;

// The settings from frame_gen on, which both sides have in the same places.
constexpr size_t FROM = offsetof(BbSettings::Values, frame_gen);
BbSettings::Values &Values(std::atomic<int> *at) { return *reinterpret_cast<BbSettings::Values *>(reinterpret_cast<u8 *>(at) - FROM); }
void NoteSettings(std::atomic<int> *at) {
    const auto &v = Values(at);
    NOTE("settings: %d now, %d Hz, %a FPS, stop at %d, hdr %d", v.frame_gen_now.load(), v.frame_gen_display_hz.load(), v.game_fps.load(), v.frame_gen_flip_limit.load(), v.frame_gen_hdr.load());
}
void Settings(std::atomic<int> *at, u32 which) {
    auto &v = Values(at);
    v.frame_gen = state.generates ? int(1 + which % 4) : 0;
    v.fg401_fallback = which % 5 == 2 ? 0 : which % 5 == 3 ? 1 : -1;
    v.fg401_fallback_source = which % 2 ? 3 : 4;
    v.frame_gen_fit_display = which % 4 != 0;
}

const s32 windows[][2] = {{1920, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160}, {1000, 900}, {1280, 720}, {400, 1000}, {64, 48}, {0, 0}};
const u32 pictures[][2] = {{1920, 1080}, {1280, 720}, {2560, 1440}, {3440, 1440}, {640, 360}};
const VkFormat plain[] = {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT};

void MakeWorld(u32 which) {
    world = {};
    std::destroy_at(&state);
    std::construct_at(&state);
    state.width = windows[which % 7][0];
    state.height = windows[which % 7][1];
    state.on_hdr_display = which % 5 == 1;
    state.display_width = pictures[which % 5][0];
    state.display_height = pictures[which % 5][1];
    state.count = 1 + which % 3;
    const u32 rates[] = {144, 240, 60, 165, 120, 480};
    state.hz = rates[which % 6];
    state.hdr = which % 3 != 2;
    state.hdr_gamma = which % 4 != 3;
    state.vrr = which % 9 == 4;
    state.markers = which % 4 == 1;
    state.fsr = which % 3 != 1;
    state.rcas = which % 6 < 4;
    state.present_id = which % 2;
    state.rcas_attenuation = int(which * 173 % 2100);
    const char *asked[] = {"Mailbox", "Fifo", "Immediate", "mailbox"};
    state.present_mode = asked[which * 5 / 3 % 4];
    state.one_queue = which % 5 < 3;
    const auto format = [](VkFormat f, VkColorSpaceKHR s) { world.format[world.formats++] = {f, s}; };
    if (which % 11 == 10) {
        format(VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
    } else {
        for (u32 i = 0, n = 1 + u32(Below(4)); i < n; ++i) format(plain[Below(4)], Below(8) ? VK_COLOR_SPACE_SRGB_NONLINEAR_KHR : VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
        if (Below(3)) format(VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT);
        if (Below(3)) format(VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        format(plain[1 + Below(2)], VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        // Where the list comes out one short, the first must do.
        world.format[0].format = plain[1 + Below(2)];
    }
    for (const auto m : {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR}) if (Below(4) || m == VK_PRESENT_MODE_FIFO_KHR) world.mode[world.modes++] = m;
    auto &c = world.can;
    c.minImageCount = 2 + u32(Below(2));
    c.maxImageCount = Below(2) ? 0 : c.minImageCount + 1 + u32(Below(3));
    c.minImageExtent = {64, 64};
    c.maxImageExtent = {3000, 2000};
    c.supportedTransforms = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | (Below(5) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : 0);
    c.currentTransform = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
    c.supportedCompositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR | (Below(5) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : 0);
    world.own_extent = which % 4 == 2;
    world.slow = which % 7 == 3;
    world.no_modes = which == 13;
    world.trouble = which % 3 == 0 ? 0 : 8;
    world.fail_images = which % 2 ? 60 : 0;
}

/// What was dumped: names, sizes and what is in them. The files go away.
void NoteDumps() {
    std::vector<std::filesystem::path> files;
    for (const auto &f : std::filesystem::directory_iterator(folder)) files.push_back(f.path());
    std::ranges::sort(files);
    for (const auto &f : files) {
        std::string bytes(std::filesystem::file_size(f), 0);
        std::ifstream(f, std::ios::binary).read(bytes.data(), bytes.size());
        Note("dumped %s: %llu bytes", f.filename().string().c_str(), u64(bytes.size()));
        std::filesystem::remove(f);
    }
}

using Libraries::VideoOut::BufferAttributeGroup;
using Libraries::VideoOut::PixelFormat;
void Play(const Given &g, const Side &side, bool ours, u32 which, u32 steps) {
    Capture capture(ours && !std::getenv("BB_PRESENT_LOUD")); // BB_PRESENT_LOUD=1: to see how Blood ends
    LowStart(ours ? g.latency : nullptr, g.latency_world, which % 4 != 3);
    capture.Take();
    state.generates = which % 2;
    std::atomic<int> *settings = side.frame_gen();
    Settings(settings, which);
    side.open();
    capture.Take();
    NoteSettings(settings);
    u32 frames = 0; // how many there are
    for (size_t at = 0; (at = text.find("\nfence ", at)) != std::string::npos; ++at) ++frames;
    std::deque<void *> ready;
    BufferAttributeGroup group{};
    group.attrib.pixel_format = PixelFormat::A8R8G8B8Srgb;
    const PixelFormat formats[] = {PixelFormat::A8R8G8B8Srgb, PixelFormat::A8B8G8R8Srgb, PixelFormat::A2R10G10B10, PixelFormat::A2R10G10B10Srgb, PixelFormat::A2R10G10B10Bt2020Pq};
    s64 frame_ns = 16'000'000;
    const bool dumps = which == 5 || which == 8;
    if (dumps) { state.width = 640; state.height = 400; state.display_width = 320; state.display_height = 200; }
    for (u32 i = 0; i < steps; ++i) {
        const u64 what = Below(1000);
        NOTE("step %u", i);
        if (what < 6 && !dumps) {
            const u32 n = u32(Below(std::size(windows)));
            state.width = windows[n][0];
            state.height = windows[n][1];
        } else if (state.width == 0 && what < 300) {
            state.width = 1920;
            state.height = 1080;
        } else if (what < 9) state.on_hdr_display ^= 1;
        else if (what < 13) { const bool on = Below(2); NOTE("hdr %d", on); side.hdr(on); }
        else if (what < 21) { state.generates ^= 1; Settings(settings, u32(Below(20))); }
        else if (what < 25) state.overlaps ^= 1;
        else if (what < 29) state.hudless ^= 1;
        else if (what < 33) state.upscaled ^= 1;
        else if (what < 36) state.count = 1 + u32(Below(5));
        else if (what < 40 && !dumps) {
            const u32 n = u32(Below(std::size(pictures)));
            state.display_width = pictures[n][0];
            state.display_height = pictures[n][1];
        } else if (what < 44) group.attrib.pixel_format = formats[Below(5)];
        else if (what < 48) frame_ns = 2'000'000 + s64(Below(30'000'000));
        else if (what < 50) now += 90'000'000'000;
        group.attrib.width = state.display_width;
        group.attrib.height = state.display_height;
        if (dumps && Below(40) == 0) std::ofstream(folder + ".now").put('!');
        now += frame_ns / 2 + Below(frame_ns / 8);
        // Never when none is free, for nobody would give one back.
        while (ready.size() < frames && (ready.empty() || Below(3) == 0)) {
            const u64 kind = Below(30);
            void *frame = kind == 0 ? side.blank(false) : kind == 1 ? side.blank(true) : side.prepare(&group, 0x9'0000'0000 + (Below(4) << 24));
            capture.Take();
            side.latency_id(frame, kind < 2 ? 0 : LowFrame(ours ? g.latency : nullptr));
            capture.Take();
            NOTE("%s", side.frame(frame).c_str());
            ready.push_back(frame);
        }
        now += frame_ns / 2 + (Below(60) == 0 ? 70'000'000 : 0);
        if (Below(25) == 0) { NOTE("once more"); side.present(ready.front(), true, Below(2)); capture.Take(); }
        while (ready.size() > Below(3)) {
            void *frame = ready.front();
            ready.pop_front();
            side.present(frame, false, Below(20) != 0);
            capture.Take();
            NoteSettings(settings);
        }
        if (dumps) NoteDumps();
    }
    for (; !ready.empty(); ready.pop_front()) side.present(ready.front(), false, true);
    capture.Take();
    // What is left goes away in whatever order.
    const size_t rest = text.size();
    side.close();
    capture.Take();
    if (dumps) NoteDumps();
    std::vector<std::string> lines;
    std::istringstream in(text.substr(rest));
    for (std::string line; std::getline(in, line);) lines.push_back(line);
    std::ranges::sort(lines);
    text.resize(rest);
    for (const auto &line : lines) text += line + '\n';
}

template <typename F> F *Ours(const char *name) { return reinterpret_cast<F *>(GetProcAddress(GetModuleHandleA("bbhost.dll"), name)); }
void Begin(const Given &g, bool ours, u32 which) {
    text.clear();
    randoms.seed(which + 1);
    now = 86'400'000'000'000 + which * 1'234'567;
    MakeWorld(which);
    if (!ours) { state.allocator = NewAllocator(vmaCreateAllocator); return; }
    state.allocator = NewAllocator(Ours<decltype(vmaCreateAllocator)>("vmaCreateAllocator"));
    // All but low latency's, and but what the original keeps too: 0x4000 to 0x4100.
    std::memset(g.variables + 0x3000, 0, 0x1000);
    std::memset(g.variables + 0x4100, 0, 0x5f00);
    // The settings that the original has afresh.
    const BbSettings::Values fresh;
    auto &v = Values(reinterpret_cast<std::atomic<int> *>(g.settings + FROM));
    v.frame_gen_now = fresh.frame_gen_now.load();
    v.frame_gen_display_hz = fresh.frame_gen_display_hz.load();
    v.game_fps = fresh.game_fps.load();
    v.frame_gen_flip_limit = fresh.frame_gen_flip_limit.load();
    v.frame_gen_hdr = fresh.frame_gen_hdr.load();
    const u64 device[] = {0x151, 0x152, 0xde0, u64(state.allocator)};
    std::memcpy(g.device, device, sizeof(device));
}
void End(bool ours) { (ours ? Ours<decltype(vmaDestroyAllocator)>("vmaDestroyAllocator") : vmaDestroyAllocator)(state.allocator); }

/// The driver for the original while it lives.
struct Driven {
    const decltype(VULKAN_HPP_DEFAULT_DISPATCHER) before = VULKAN_HPP_DEFAULT_DISPATCHER;
    Driven() {
        auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
#define X(name, function) d.name = reinterpret_cast<decltype(d.name)>(function);
        DRIVER(X)
#undef X
    }
    ~Driven() { std::memcpy(&VULKAN_HPP_DEFAULT_DISPATCHER, &before, sizeof(before)); }
};
} // namespace
} // namespace PresentSim

using namespace PresentSim;
// BB_PRESENT_TIME=1: only the times, without the two things that the runs switch on and that take most of it.
static bool OnlyTime() { return std::getenv("BB_PRESENT_TIME") != nullptr; }
REF u32 ref_present_runs() { return OnlyTime() ? 0 : 24; }

// Before the first run: the original reads these once.
REF void ref_present_begin(const Given *g) {
    char temp[MAX_PATH];
    GetTempPathA(sizeof(temp), temp);
    folder = fmt::format("{}bb-present-{}", temp, GetCurrentProcessId());
    std::filesystem::create_directories(folder);
    Env("BB_FPS_LOG", OnlyTime() ? nullptr : "1");
    Env("BB_FRAMES_AHEAD", "2");
    Env("BB_FRAME_DUMP_TRIGGER", OnlyTime() ? nullptr : (folder + ".now").c_str());
    Env("BB_DUMP_DIR", folder.c_str());
    BloodSettings(reinterpret_cast<std::atomic<int> *>(g->settings + FROM));
    for (size_t i = 0; i < std::size(driver); ++i) g->table[g->slots[i]] = driver[i];
}
REF void ref_present_end() {
    std::filesystem::remove_all(folder);
    std::filesystem::remove(folder + ".now");
    for (const char *name : {"BB_FPS_LOG", "BB_FRAMES_AHEAD", "BB_FRAME_DUMP_TRIGGER", "BB_DUMP_DIR"}) Env(name, nullptr);
}

REF u64 ref_present_run(const Given *g, u32 which, u64 *lines) {
    const Driven driven;
    std::string texts[2];
    for (const bool ours : {false, true}) {
        Begin(*g, ours, which);
        Play(*g, ours ? blood : original, ours, which, 1500);
        End(ours);
        texts[ours] = std::move(text);
        // BB_PRESENT_TEXTS=<folder>: to look into them.
        if (const char *at = std::getenv("BB_PRESENT_TEXTS")) std::ofstream(fmt::format("{}/{}-{}.txt", at, which, ours ? "blood" : "original")) << texts[ours];
    }
    return Differ(texts[0], texts[1], lines);
}

/// Nanoseconds for `n` game frames prepared and presented, with nothing noted and a driver that returns at once.
REF u64 ref_present_time(const Given *g, u32 ours, u32 n, u32 fsr) {
    const Driven driven;
    Begin(*g, ours, 0);
    LowStart(ours ? g->latency : nullptr, g->latency_world, false);
    world.trouble = world.fail_images = 0;
    quiet = true;
    const Side &side = ours ? blood : original;
    state.fsr = fsr != 0;
    state.width = 2560;
    state.height = 1440;
    Settings(side.frame_gen(), 0);
    side.open();
    BufferAttributeGroup group{};
    group.attrib.pixel_format = PixelFormat::A8R8G8B8Srgb;
    group.attrib.width = 1920;
    group.attrib.height = 1080;
    const auto once = [&] { now += 1'000; side.present(side.prepare(&group, 0x9'0000'0000), false, true); };
    for (u32 i = 0; i < 200; ++i) once();
    const auto start = std::chrono::steady_clock::now();
    for (u32 i = 0; i < n; ++i) once();
    const u64 took = (std::chrono::steady_clock::now() - start).count();
    side.close();
    End(ours);
    quiet = false;
    return took;
}
