// video_core/renderer_vulkan/vk_platform.cpp is gpu/platform.blood now.
#include "port_gpu.h"
#include "sdl_window.h"
#include "video_core/renderer_vulkan/vk_platform.h"
namespace Vulkan {
BLOOD(VkInstance, gpu_platform_instance, (u32 window, u32 validation, u32 crash_diagnostic))
BLOOD(VkSurfaceKHR, gpu_platform_surface, (VkInstance instance, u32 window, void *hwnd))
BLOOD(VkDebugUtilsMessengerEXT, gpu_platform_messenger, (VkInstance instance))
vk::UniqueInstance CreateInstance(Frontend::WindowSystemType window, bool validation, bool crash_diagnostic) {
    // The dispatcher that the C++ here calls Vulkan with.
    static vk::detail::DynamicLoader dl;
    VULKAN_HPP_DEFAULT_DISPATCHER.init(dl.getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr"));
    const vk::Instance instance = gpu_platform_instance(u32(window), validation, crash_diagnostic);
    VULKAN_HPP_DEFAULT_DISPATCHER.init(instance);
    return vk::UniqueInstance{instance, {nullptr, VULKAN_HPP_DEFAULT_DISPATCHER}};
}
vk::SurfaceKHR CreateSurface(vk::Instance instance, const Frontend::WindowSDL &window) {
    const auto &info = window.GetWindowInfo();
    return gpu_platform_surface(instance, u32(info.type), info.render_surface);
}
vk::UniqueDebugUtilsMessengerEXT CreateDebugCallback(vk::Instance instance) {
    return vk::UniqueDebugUtilsMessengerEXT{vk::DebugUtilsMessengerEXT(gpu_platform_messenger(instance)), {instance}};
}
} // namespace Vulkan
