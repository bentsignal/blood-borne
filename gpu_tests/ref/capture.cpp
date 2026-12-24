// The original's frame capture for gpu_tests/capture.blood. Its file is always frame_7.txt.
#include <ctime>
#include <string>
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image_info.h"
namespace std { inline long long seven(void *) { return 7; } }
#define time seven
#include "../../old/gpu/shadps4/video_core/renderer_vulkan/vk_frame_capture.cpp"
#undef time
using Vulkan::FrameCapture, VideoCore::ImageInfo;
extern "C" __declspec(dllexport) u64 ref_frame_capture(u64 what, u64 a, u64 b, u64 c, u64 d) {
    switch (what) {
    case 0: FrameCapture::OnFlip(a); break;
    case 1: FrameCapture::AddDisplayBuffer(a); break;
    case 2: return FrameCapture::IsDisplayBuffer(a);
    case 3: return FrameCapture::Active();
    case 4: FrameCapture::BeginPass((const ImageInfo *const *)a, u32(b), (const ImageInfo *)c); break;
    case 5: FrameCapture::Draw(a, b, u32(c), u32(d)); break;
    case 6: FrameCapture::Dispatch(a, u32(b), u32(c), u32(d)); break;
    case 7: FrameCapture::Sampled(*(const ImageInfo *)a, b != 0); break;
    case 8: FrameCapture::Buffer(a, u32(b), c, (const void *)c, d); break;
    case 9: FrameCapture::Note((const char *)a); break;
    }
    return 0;
}
