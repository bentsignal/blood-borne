// The port's presenter for gpu_tests/present.blood: with Blood's functions given by the test.
#define SimVulkan VulkanBlood
#include "present_side.h"
#undef printf
#define host_port_add present_blood_port_add
#include "present_glue.h"
#include <windows.h>
#define REF extern "C" __declspec(dllexport)

static PortSlot *present_ports;
extern "C" void present_blood_port_add(PortSlot *slot) { slot->next = present_ports; present_ports = slot; }
REF void present_blood_give(const char *name, void *at) {
    for (auto *slot = present_ports; slot; slot = slot->next) if (!std::strcmp(slot->name, name)) *slot->at = at;
}

namespace SimVulkan {
std::atomic<int> *side_settings;
static std::atomic<int> *Settings() { return side_settings; }
// The table with the test's clock in it.
static void (*open_swapchain)(const PresentWorld *);
static void OpenSwapchain(const PresentWorld *w) {
    world.now = [] { return u64(PresentSim::now); };
    world.sleep = [](u64 ns) { std::SimThread::sleep_for(std::chrono::nanoseconds{ns}); };
    world.yield = [] { std::SimThread::yield(); };
    open_swapchain(w);
}
static void Open() {
    if (gpu_swapchain_open != OpenSwapchain) open_swapchain = std::exchange(gpu_swapchain_open, OpenSwapchain);
    side = new Presenter(side_window, nullptr);
}
static PresentSim::Side Make() { PresentSim::Side s PRESENT_SIDE(Settings); s.open = Open; return s; }
} // namespace SimVulkan
namespace PresentSim { void BloodSettings(std::atomic<int> *at) { SimVulkan::side_settings = at; } }
const PresentSim::Side PresentSim::blood = SimVulkan::Make();
