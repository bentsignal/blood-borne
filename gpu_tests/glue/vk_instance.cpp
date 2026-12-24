// The device as C++'s class for the tests: gpu/device_open.blood opens it.
#include "port_gpu.h"
#include <string>
#include "common/types.h"
#include "imgui/renderer/imgui_core.h"
#include "sdl_window.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"

namespace Vulkan {
BLOOD(void, gpu_device_list, (Instance * self))
BLOOD(void, gpu_device_open, (Instance * self, u32 window, s32 index))
BLOOD(void, gpu_device_close, (Instance * self))
BLOOD(void, gpu_device_lost, (const Instance *self, const char *where))
BLOOD(void, gpu_device_memory, (const Instance *self, u64 *usage, u64 *budget))
BLOOD(u32, gpu_device_supports, (const Instance *self, u32 format, u64 flags))
BLOOD(u32, gpu_device_format, (const Instance *self, u32 format, u64 flags))
BLOOD(void, gpu_device_over_budget, (u32 image))
BLOOD(u32, gpu_device_driver_version, (const Instance *self, char *text, u32 size))

void NoteOverBudget(const char *what) { gpu_device_over_budget(what[0] == 'i'); }

Instance::Instance(bool validation, bool crash_diagnostic)
    : instance{CreateInstance(Frontend::WindowSystemType::Headless, validation, crash_diagnostic)} {
    gpu_device_list(this);
}
Instance::Instance(Frontend::WindowSDL &window, s32 index, bool validation, bool crash_diagnostic)
    : Instance(window.GetWindowInfo(), index, validation, crash_diagnostic) {}
Instance::Instance(s32 index, bool validation) : Instance(Frontend::WindowSystemInfo{}, index, validation, false) {}
Instance::Instance(const Frontend::WindowSystemInfo &window, s32 index, bool validation, bool crash_diagnostic)
    : instance{CreateInstance(window.type, validation, crash_diagnostic)} {
    gpu_device_list(this);
    if (validation) debug_callback = CreateDebugCallback(*instance);
    gpu_device_open(this, u32(window.type), index);
    // C++'s functions for the device, and who ends it.
    const vk::Device made = device.release();
    if (!made) return;
    VULKAN_HPP_DEFAULT_DISPATCHER.init(made);
    device = vk::UniqueDevice{made, {nullptr, VULKAN_HPP_DEFAULT_DISPATCHER}};
}
Instance::~Instance() {
    ImGui::Core::Shutdown(GetDevice());
    gpu_device_close(this);
}
void Instance::ReportDeviceLost(const char *where) const { gpu_device_lost(this, where); }
std::string Instance::GetDriverVersionName() {
    char text[64];
    return {text, gpu_device_driver_version(this, text, sizeof(text))};
}
void Instance::GetDeviceMemoryStats(u64 &usage, u64 &budget) const { gpu_device_memory(this, &usage, &budget); }
u64 Instance::GetDeviceMemoryUsage() const {
    u64 usage, budget;
    gpu_device_memory(this, &usage, &budget);
    return usage;
}
u64 Instance::GetDeviceMemoryBudgetNow() const {
    u64 usage, budget;
    gpu_device_memory(this, &usage, &budget);
    return budget;
}
bool Instance::IsFormatSupported(vk::Format format, vk::FormatFeatureFlags2 flags) const {
    return gpu_device_supports(this, u32(format), u64(VkFormatFeatureFlags2(flags)));
}
vk::Format Instance::GetSupportedFormat(vk::Format format, vk::FormatFeatureFlags2 flags) const {
    return vk::Format(gpu_device_format(this, u32(format), u64(VkFormatFeatureFlags2(flags))));
}
} // namespace Vulkan
