// video_core/renderer_vulkan/vk_shader_util.cpp is in gpu/device.blood now.
#include "port_gpu.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
namespace Vulkan {
BLOOD(VkShaderModule, gpu_device_shader, (VkDevice device, const u32 *code, u64 words))
vk::ShaderModule CompileSPV(std::span<const u32> code, vk::Device device) {
    return gpu_device_shader(device, code.data(), code.size());
}
} // namespace Vulkan
