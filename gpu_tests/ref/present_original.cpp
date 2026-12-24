// The original's swapchain, passes and presenter for gpu_tests/present.blood, compiled here once more.
#define SimVulkan VulkanOriginal
#include "present_side.h"
#include "video_core/renderer_vulkan/vk_swapchain.cpp"
#include "video_core/renderer_vulkan/host_passes/pp_pass.cpp"
#include "video_core/renderer_vulkan/host_passes/fsr_pass.cpp"
#include "video_core/renderer_vulkan/vk_presenter.cpp"

namespace SimVulkan {
static std::atomic<int> *Settings() { return &PresentSim::state.values.frame_gen; }
}
const PresentSim::Side PresentSim::original = [] { using namespace SimVulkan; return PresentSim::Side PRESENT_SIDE(Settings); }();
