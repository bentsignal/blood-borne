// The images that frame generation and FSR 4 make for themselves (gpu/image.blood).
#include "port_gpu.h"
#include "video_core/texture_cache/image.h"

BLOOD(void, gpu_image_destroy, (void *own))
BLOOD(u32, gpu_image_try, (void *own, const void *from, u32 must))

namespace VideoCore {
UniqueImage::~UniqueImage() { Destroy(); }
void UniqueImage::Destroy() { if (image) gpu_image_destroy(this); }
void UniqueImage::Create(const vk::ImageCreateInfo &ci) { gpu_image_try(this, &ci, 1); }
bool UniqueImage::TryCreate(const vk::ImageCreateInfo &ci) { return gpu_image_try(this, &ci, 0); }
} // namespace VideoCore
