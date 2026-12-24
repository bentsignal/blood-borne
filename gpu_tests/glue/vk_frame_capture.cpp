// The harness of the rasterizer's test tells the frame capture which pictures are shown; in Blood's bbhost.dll that is
// gpu/frame_capture.blood (gpu_tests/rasterizer.blood gives the function).
#include "port_gpu.h"
#include "video_core/renderer_vulkan/vk_frame_capture.h"

BLOOD(void, gpu_capture_display, (u64 address))
void Vulkan::FrameCapture::AddDisplayBuffer(VAddr address) { gpu_capture_display(address); }
