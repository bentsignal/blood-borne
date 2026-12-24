// Not NVIDIA's: a made-up bbport_dlss.dll for gpu_tests/frame_gen.sh. It writes down every call with all it is given,
// and its "DLSS" copies the picture. $FAKE_DLSS: what goes wrong (see `is`), or the version of the interface.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../old/gpu/dlss_bridge/bbport_dlss_bridge.h"

static bool is(const char *what) { const char *v = std::getenv("FAKE_DLSS"); return v && !std::strcmp(v, what); }
static PFN_vkCmdBlitImage blit;
static BbDlssLogFn say;
static void image(const char *name, const BbDlssImage &i) {
    const auto &r = i.range;
    std::printf("  %s 0x%llx view 0x%llx aspect %x mips %u+%u layers %u+%u format %d %ux%u\n", name, (unsigned long long)i.image, (unsigned long long)i.view, r.aspectMask, r.baseMipLevel,
                r.levelCount, r.baseArrayLayer, r.layerCount, i.format, i.width, i.height);
}
static void copy(VkCommandBuffer cmd, const BbDlssImage &from, const BbDlssImage &to) {
    const VkImageBlit part{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {int(from.width), int(from.height), 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {int(to.width), int(to.height), 1}}};
    if (blit) blit(cmd, from.image, VK_IMAGE_LAYOUT_GENERAL, to.image, VK_IMAGE_LAYOUT_GENERAL, 1, &part, VK_FILTER_NEAREST);
}
static int32_t Configure(const wchar_t *dlls, const wchar_t *data, BbDlssLogFn log) {
    std::printf("fake DLSS: configure %ls, %ls\n", dlls, data);
    say = log;
    log(0, "a message");
    log(1, "another");
    return !is("configure");
}
static VkExtensionProperties of(const char *name, uint32_t version) { VkExtensionProperties p{}; std::strcpy(p.extensionName, name); p.specVersion = version; return p; }
static int32_t InstanceExtensions(uint32_t *n, const VkExtensionProperties **all) {
    static VkExtensionProperties list[3]{of("VK_KHR_get_physical_device_properties2", 1), of("VK_KHR_surface", 1), of("VK_NOT_THERE", 1)};
    std::printf("fake DLSS: instance extensions\n");
    *n = is("instance-missing") ? 3 : 2;
    *all = list;
    return !is("instance");
}
static int32_t DeviceExtensions(VkInstance, VkPhysicalDevice, uint32_t *n, const VkExtensionProperties **all) {
    static VkExtensionProperties list[4]{of("VK_NVX_binary_import", 1), of("VK_KHR_push_descriptor", 1), of("VK_NVX_image_view_handle", 1), of("VK_KHR_swapchain", 999999)};
    std::printf("fake DLSS: device extensions\n");
    *n = is("device-missing") ? 4 : 3;
    *all = list;
    return !is("device");
}
static int32_t Initialize(VkInstance, VkPhysicalDevice, VkDevice device, PFN_vkGetInstanceProcAddr, PFN_vkGetDeviceProcAddr get) {
    std::printf("fake DLSS: initialize\n");
    blit = PFN_vkCmdBlitImage(get(device, "vkCmdBlitImage"));
    return !is("initialize");
}
static int32_t CreateFeature(VkCommandBuffer, const BbDlssFeature *f) {
    std::printf("fake DLSS: create %ux%u to %ux%u quality %d inverted %d preset %u hdr %d\n", f->input_width, f->input_height, f->output_width, f->output_height, f->quality, f->depth_inverted, f->preset, f->hdr);
    return !is("create");
}
static int32_t Evaluate(VkCommandBuffer cmd, const BbDlssEvaluate *e) {
    std::printf("fake DLSS: evaluate jitter %g %g reset %d time %s sharpness %g\n", e->jitter_x, e->jitter_y, e->reset, e->frame_ms > 0 && e->frame_ms < 1000 ? "given" : "wrong", e->sharpness);
    image("color", e->color); image("depth", e->depth); image("motion", e->motion); image("output", e->output);
    copy(cmd, e->color, e->output);
    return !is("evaluate");
}
static void ReleaseFeature() { std::printf("fake DLSS: release\n"); }
static void Shutdown() { std::printf("fake DLSS: shutdown\n"); std::fflush(stdout); }
static int32_t FrameGenMaxCount() { return is("no-frames") ? 0 : is("negative") ? -5 : is("two") ? 1 : 3; }
static int32_t FrameGenCreate(VkCommandBuffer, const BbDlssgFeature *f) {
    std::printf("fake DLSS-G: create %ux%u format %d, %ux%u\n", f->width, f->height, f->format, f->render_width, f->render_height);
    return !is("gen-create");
}
static void matrix(const char *name, const float m[4][4]) {
    std::printf("  %s", name);
    for (int i = 0; i < 16; ++i) std::printf(" %g", m[i / 4][i % 4]);
    std::printf("\n");
}
static int32_t FrameGenEvaluate(VkCommandBuffer cmd, const BbDlssgEvaluate *e) {
    static int calls;
    std::printf("fake DLSS-G: %u of %u, jitter %g %g near %g far %g fov %g inverted %d reset %d matrices %d\n", e->multi_frame_index, e->multi_frame_count, e->jitter_x, e->jitter_y, e->camera_near,
                e->camera_far, e->camera_fov, e->depth_inverted, e->reset, e->has_matrices);
    image("frame", e->backbuffer); image("depth", e->depth); image("motion", e->motion); image("output", e->output); image("hudless", e->hudless);
    matrix("view to clip", e->view_to_clip); matrix("clip to previous", e->clip_to_prev_clip); matrix("previous to clip", e->prev_clip_to_clip);
    copy(cmd, e->hudless.image && e->multi_frame_index == 2 ? e->hudless : e->backbuffer, e->output);
    ++calls;
    return !is("gen-evaluate") || e->multi_frame_index != 2;
}
static void FrameGenRelease() { std::printf("fake DLSS-G: release\n"); }

extern "C" __declspec(dllexport) const BbDlssApi *BbDlssGetApi() {
    static BbDlssApi api{2, Configure, InstanceExtensions, DeviceExtensions, Initialize, CreateFeature, Evaluate, ReleaseFeature, Shutdown, FrameGenMaxCount, FrameGenCreate, FrameGenEvaluate, FrameGenRelease};
    api.abi = is("old") ? 1 : is("new") ? 3 : is("zero") ? 0 : 2;
    return is("null") ? nullptr : &api;
}
