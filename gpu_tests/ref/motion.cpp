// Doors for motion.blood. This object goes into out/ref/bbgpuref.dll with the original's classes, and for the test also
// into bbglue.dll (host/quick.sh glue), where the same code calls Blood behind the same classes: the
// scenarios below write down what they see, and both must see the same. It has the tests of tests/ inside too.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>
#include "bbport_settings.h"
#include "bbport_toggles.h"
#include "common/slot_vector.h"
#include "shader_recompiler/motion_storage.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/renderer_vulkan/motion_history.h"
#include "video_core/renderer_vulkan/ui_composition.h"
#include "video_core/renderer_vulkan/vk_camera_motion.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_object_motion.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/blit_helper.h"
#include <vk_mem_alloc.h>
#define REF extern "C" __declspec(dllexport)

// Blood is told of each device, as the glue of the game's Instance does it. `table`: where it keeps Vulkan's functions,
// which it places only once in the game.
static void (*tell_blood)(PFN_vkGetInstanceProcAddr, VkInstance, VkPhysicalDevice, VkDevice, VmaAllocator);
static void *table;
REF void motion_blood(decltype(tell_blood) ready, void *at) { tell_blood = ready; table = at; }
REF void motion_env(const char *setting) { _putenv(setting); }
REF void motion_flush() { std::fflush(stdout); }

namespace Vulkan {
/// Blood keeps no C++ set of the images with proxies; gpu_tests/glue/motion.cpp asks Blood.
u32 (*motion_tracks)(const SceneTargets *, u64 uid);
/// A device that stays: NVIDIA's driver (621.01) has threads that sometimes crash when the last one goes and the next
/// one comes at once, as the many short tests here would do it.
static void KeepOne() { static const Instance *kept = new Instance(0, false); (void)kept; }
struct TestInstance : Instance {
    TestInstance(s32 index, bool validation) : Instance((KeepOne(), index), validation) {
        VULKAN_HPP_DEFAULT_DISPATCHER.init(GetInstance());
        VULKAN_HPP_DEFAULT_DISPATCHER.init(GetDevice());
        if (!tell_blood) return;
        tell_blood(VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr, GetInstance(), GetPhysicalDevice(), GetDevice(), GetAllocator());
    }
};
struct ObjectMotionParameterTest {
    static ObjectMotion *Make(const Instance &i, Scheduler &s, int ssbo) { return ssbo < 0 ? new ObjectMotion(i, s) : new ObjectMotion(i, s, ssbo); }
    static const u32 *Mapped(const ObjectMotion &m) { return m.params_mapped; }
    static u64 Set(const ObjectMotion &m) { return !!m.params_set; }
    static vk::ImageLayout Layout(const ObjectMotion &m) { return m.image_layout; }
    static u64 Retired(const ObjectMotion &m) { return m.retired_images.size() << 48 | m.retired_bytes; }
};
} // namespace Vulkan

// ---- The tests of tests/, as functions
#define Instance TestInstance
#define main cache_test
#define runtime_restart motion_test_restart
#include "../../old/tests/test_object_motion_cache.cpp"
#undef main
#undef runtime_restart
#undef NDEBUG
#define main scene_test
#define vmaDestroyBuffer(a, b, c) return (vmaDestroyBuffer)(a, b, c), 0 // its last statement
#include "../../old/tests/test_scene_resolution.cpp"
#undef main
#undef vmaDestroyBuffer
#undef Instance
REF int motion_cache_test(const char *kind) {
    char name[] = "test", upscaler[] = "3", *argv[] = {name, const_cast<char *>(kind), upscaler};
    return cache_test(2, argv);
}
REF int motion_scene_test() { return scene_test(); }

// ---- Functions without a device
using namespace Vulkan;
REF u64 motion_range(const void *indices, u32 count, u32 bytes, int base, u32 restart) {
    const auto r = bytes == 2 ? Motion::IndexedRange(std::span((const u16 *)indices, count), base, restart)
                              : Motion::IndexedRange(std::span((const u32 *)indices, count), base, restart);
    return u64(r.count) << 32 | r.first;
}
static u64 Pair(std::array<float, 2> v) { return std::bit_cast<u64>(v); }
REF u64 motion_number(u32 what, u32 a, u32 b, u32 c, u32 d) {
    switch (what) {
    case 0: return u32(Motion::ClassifyBuffer(a));
    case 1: return Motion::JitterPhases(a, b);
    case 2: { const auto s = SceneResolution::ForPreset(int(a), {b, c}); return u64(s.height) << 32 | s.width; }
    case 3: { const auto s = SceneResolution::Unpack(a); return u64(s.height) << 32 | s.width; }
    case 4: return SceneResolution::Pack({a, b});
    case 5: return Shader::MotionStorage::UsesSsbo(a, b);
    case 6: return u32(UiComposition::Choose(a & 1, a & 2, a & 4, a & 8));
    case 7: return UiComposition::MovieShader(u64(b) << 32 | a);
    }
    return 0;
}
struct UiCase { float width, height; u32 window, native, guest_width, guest_height, output_width, output_height; };
REF u64 motion_ui(u32 what, const UiCase *u) {
    switch (what) {
    case 0: return u64(UiComposition::Canvas()[1]) << 32 | UiComposition::Canvas()[0];
    case 1: return std::bit_cast<u32>(UiComposition::StageScale());
    case 2: return UiComposition::SharpUi();
    case 3: return UiComposition::NativeViewport(u->width, u->height);
    case 4: return Pair(UiComposition::Scale(u->guest_width, u->guest_height, u->output_width, u->output_height, u->native));
    }
    return Pair(UiComposition::DrawScale(u->width, u->height, u->window, u->native, u->guest_width, u->guest_height, u->output_width, u->output_height));
}
REF Motion::History *motion_history(u32 capacity) { return new Motion::History(capacity); }
REF void motion_history_next(Motion::History *h) { h->NextFrame(); }
REF u64 motion_history_moving(Motion::History *h, const Motion::History::GateKey *key, u64 palette) { return h->Moving(*key, palette); }
REF void motion_history_draw(Motion::History *h, const Motion::Draw *draw, Motion::History::Allocation *out) { *out = h->Prepare(*draw); }
REF u64 motion_history_time(Motion::History *h, const Motion::Draw *draws, u32 n) {
    u64 sum = 0;
    for (u32 i = 0; i < n; ++i) sum += h->Prepare(draws[i]).store;
    return sum;
}
REF u64 motion_moving_time(Motion::History *h, const Motion::History::GateKey *keys, u32 n) {
    u64 sum = 0;
    for (u32 i = 0; i < n; ++i) sum += h->Moving(keys[i], i);
    return sum;
}
struct RangeCase { u64 address; u32 count, index_size; int base; u32 restart; u32 first, vertices; u64 topology; };
REF void *motion_ranges() { return new Motion::IndexRangeCache; }
REF u64 motion_ranges_get(Motion::IndexRangeCache *cache, const RangeCase *c, u64 frame, RangeCase *out) {
    bool scanned = false;
    const auto r = cache->Get({c->address, c->count, c->index_size, c->base, c->restart != 0}, frame, [&] {
        scanned = true;
        return Motion::IndexRangeCache::Result{{c->first, c->vertices}, c->topology};
    });
    out->first = r.range.first, out->vertices = r.range.count, out->topology = r.topology;
    return scanned;
}
REF u64 motion_ranges_trim(Motion::IndexRangeCache *cache, u64 frame) { cache->Trim(frame); return cache->Size(); }

// ---- Scenarios on a device
namespace {
struct Rng {
    u64 x;
    u32 operator()() { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return u32(x >> 32); }
    u32 operator()(u32 n) { return (*this)() % n; }
    float Real(float lo, float hi) { return lo + (hi - lo) * float((*this)() >> 8) / 16777216.0f; }
};
/// What a scenario sees. A word before each entry says which entry it is.
struct Out {
    u32 *at; u64 room, used = 0;
    void Word(u32 v) { if (used < room) at[used] = v; ++used; }
    template <class T> void Put(u32 what, const T &v) {
        static_assert(sizeof(T) % 4 == 0);
        u32 words[sizeof(T) / 4];
        std::memcpy(words, &v, sizeof(T));
        Word(0xabc00000 | what);
        for (u32 w : words) Word(w);
    }
};
struct Bench {
    TestInstance instance{0, false};
    Scheduler scheduler;
    Runtime runtime{instance, scheduler};
    Common::SlotVector<VideoCore::ImageView> views;
    Common::SlotVector<VideoCore::Image> images;
    VkBuffer readback{};
    VmaAllocation allocation{};
    VmaAllocationInfo info{};
    static constexpr u64 Room = 4 << 20;
    explicit Bench(bool threaded = false) : scheduler{instance, threaded} {
        const VkBufferCreateInfo bi{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = Room, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        const VmaAllocationCreateInfo ac{.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO, .requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
        vmaCreateBuffer(instance.GetAllocator(), &bi, &ac, &readback, &allocation, &info);
    }
    ~Bench() { scheduler.Finish(); vmaDestroyBuffer(instance.GetAllocator(), readback, allocation); }
    VideoCore::ImageId Make(vk::Format format, u32 bits, u32 width, u32 height, u32 levels = 1, u32 layers = 1) {
        VideoCore::ImageInfo ci;
        ci.size = {width, height, 1};
        ci.resources = {levels, layers};
        ci.type = AmdGpu::ImageType::Color2D;
        ci.pixel_format = format;
        ci.num_bits = bits;
        ci.props.is_depth = format == vk::Format::eD32Sfloat || format == vk::Format::eD32SfloatS8Uint || format == vk::Format::eD16Unorm;
        ci.props.has_stencil = format == vk::Format::eD32SfloatS8Uint;
        return images.insert(instance, runtime, views, ci);
    }
    void Settle() {
        scheduler.EndRendering();
        const vk::MemoryBarrier2 b{.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands, .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands, .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite};
        scheduler.CommandBuffer().pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &b});
    }
    /// The first 8 bytes of a texel.
    u64 Pixel(vk::Image image, vk::ImageAspectFlagBits aspect, vk::ImageLayout layout, u32 level, u32 x, u32 y) {
        Settle();
        std::memset(info.pMappedData, 0, 16);
        scheduler.CommandBuffer().copyImageToBuffer(image, layout, readback, vk::BufferImageCopy{.imageSubresource = {aspect, level, 0, 1},
            .imageOffset = {s32(x), s32(y), 0}, .imageExtent = {1, 1, 1}});
        Settle();
        scheduler.Finish();
        u64 v;
        std::memcpy(&v, info.pMappedData, 8);
        return v;
    }
    /// Two halves of an attachment in different colours, so that a copy's place matters.
    void Paint(const SceneTargets::Target &t, bool depth, bool stencil, bool integer, u32 width, u32 height, Rng &rng) {
        scheduler.EndRendering();
        for (u32 half = 0; half < 2; ++half) {
            vk::ClearValue clear{};
            if (depth) clear.depthStencil = vk::ClearDepthStencilValue{rng.Real(0, 1), rng(256)};
            else if (integer) clear.color.uint32 = std::array{rng(), 0u, 0u, 0u};
            else clear.color.float32 = std::array{rng.Real(0, 1), rng.Real(0, 1), rng.Real(0, 1), rng.Real(0, 1)};
            const vk::RenderingAttachmentInfo a{.imageView = t.view, .imageLayout = t.layout, .loadOp = vk::AttachmentLoadOp::eClear,
                .storeOp = vk::AttachmentStoreOp::eStore, .clearValue = clear};
            const u32 middle = width / 2;
            if (half && middle == 0) break;
            scheduler.CommandBuffer().beginRendering({.renderArea = half ? vk::Rect2D{{0, 0}, {middle, height}} : vk::Rect2D{{0, 0}, {width, height}},
                .layerCount = 1, .colorAttachmentCount = depth ? 0u : 1u, .pColorAttachments = depth ? nullptr : &a,
                .pDepthAttachment = depth ? &a : nullptr, .pStencilAttachment = stencil ? &a : nullptr});
            scheduler.CommandBuffer().endRendering();
            Settle();
        }
    }
};
u64 Now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

/// Random use of the proxies of images of many formats.
void Scene(Out &out, u64 seed, u32 steps, bool threaded) {
    Bench b{threaded};
    Rng rng{seed};
    struct Kind { vk::Format format; u32 bits, width, height, levels, layers; };
    const Kind kinds[] = {
        {vk::Format::eR8G8B8A8Unorm, 32, 1920, 1080, 1, 1}, {vk::Format::eR16G16B16A16Sfloat, 64, 1920, 1080, 1, 1},
        {vk::Format::eR32Uint, 32, 1920, 1080, 1, 1}, {vk::Format::eD32SfloatS8Uint, 32, 1920, 1080, 1, 1},
        {vk::Format::eD32Sfloat, 32, 1920, 1080, 1, 1}, {vk::Format::eR8G8B8A8Unorm, 32, 960, 540, 4, 1},
        {vk::Format::eR16G16B16A16Sfloat, 64, 960, 540, 1, 1}, {vk::Format::eD32Sfloat, 32, 960, 540, 1, 1},
        {vk::Format::eR8G8B8A8Unorm, 32, 1280, 720, 1, 1}, {vk::Format::eR8G8B8A8Unorm, 32, 1920, 1080, 1, 2},
    };
    std::vector<VideoCore::ImageId> ids;
    for (const auto &k : kinds) ids.push_back(b.Make(k.format, k.bits, k.width, k.height, k.levels, k.layers));
    SceneTargets targets(b.instance, b.scheduler, b.runtime, [&](VideoCore::ImageId id, u64 uid) {
        return b.images.is_allocated(id) && (!uid || b.images[id].image_uid == uid) ? &b.images[id] : nullptr;
    });
    targets.SetSize(SceneResolution::ForPreset(3));
    for (u32 step = 0; step < steps; ++step) {
        const u32 n = rng(std::size(kinds)), op = rng(14);
        const auto id = ids[n];
        auto &image = b.images[id];
        const auto &k = kinds[n];
        const bool depth = image.info.props.is_depth, stencil = image.info.props.has_stencil, integer = k.format == vk::Format::eR32Uint;
        const bool eligible = targets.Eligible(image);
        const u32 level = rng(k.levels);
        VideoCore::ImageViewInfo view;
        view.format = k.format;
        view.range.base.level = level;
        const auto size = targets.ProxySize(image, level);
        const u32 native_width = std::max(1u, k.width >> level), native_height = std::max(1u, k.height >> level);
        out.Put(1, std::array{step, n, op, level, u32(eligible), u32(targets.EligibleScene(image)), size.width, size.height});
        const auto seen = [&](u32 what, const SceneTargets::Target &t) { out.Put(what, std::array{u32(!!t.image), u32(!!t.view), u32(t.layout), u32(t.usage)}); };
        const auto aspects = [&](auto &&f) {
            if (!depth) return f(vk::ImageAspectFlagBits::eColor);
            f(vk::ImageAspectFlagBits::eDepth);
            if (stencil) f(vk::ImageAspectFlagBits::eStencil);
        };
        switch (op) {
        case 0: case 1: case 2: case 3: { // draws into the proxy
            if (!eligible) break;
            const auto t = targets.Attachment(id, view);
            const auto again = targets.Attachment(id, view);
            seen(2, t);
            out.Put(3, u32(t.image == again.image && t.view == again.view));
            b.Paint(t, depth, stencil, integer, size.width, size.height, rng);
            break;
        }
        case 4: case 5: { // reads the proxy, which brings it up to date
            if (!eligible || k.levels != 1) break;
            const auto t = targets.Read(id, view, vk::PipelineStageFlagBits2::eAllCommands, vk::AccessFlagBits2::eMemoryRead);
            seen(4, t);
            const u32 x = rng(size.width), y = rng(size.height);
            aspects([&](vk::ImageAspectFlagBits a) { out.Put(5, b.Pixel(t.image, a, t.layout, 0, x, y)); });
            break;
        }
        case 6: case 7: { // reads the native image, which resolves the proxy
            b.runtime.Transit(&image, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
            b.runtime.FlushBarriers();
            const u32 x = rng(native_width), y = rng(native_height);
            aspects([&](vk::ImageAspectFlagBits a) { out.Put(6, b.Pixel(image.GetImage(), a, vk::ImageLayout::eTransferSrcOptimal, level, x, y)); });
            break;
        }
        case 8: { // writes the native image, which makes the proxy worthless
            vk::ClearValue clear{};
            if (depth) {
                b.runtime.Transit(&image, vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
                b.runtime.FlushBarriers();
                b.scheduler.EndRendering();
                b.scheduler.CommandBuffer().clearDepthStencilImage(image.GetImage(), vk::ImageLayout::eTransferDstOptimal,
                    vk::ClearDepthStencilValue{rng.Real(0, 1), rng(256)}, vk::ImageSubresourceRange{image.aspect_mask, 0, 1, 0, 1});
            } else {
                if (integer) clear.color.uint32 = std::array{rng(), 0u, 0u, 0u};
                else clear.color.float32 = std::array{rng.Real(0, 1), rng.Real(0, 1), rng.Real(0, 1), 1.0f};
                b.runtime.ClearImage(&image, {}, clear);
            }
            break;
        }
        case 9: case 10: {
            const u32 levels = 1 + (rng(4) == 0);
            view.range.extent.levels = levels;
            view.is_storage = rng(4) == 0;
            const auto t = targets.SampleProxy(image, view);
            out.Put(7, std::array{u32(t.has_value()), u32(targets.ProxyCurrent(image, level, levels)), u32((motion_tracks ? motion_tracks(&targets, image.image_uid) : targets.Tracks(image.image_uid)))});
            if (t) {
                seen(8, *t);
                out.Put(9, u32(targets.PrepareSample(image, level)));
            }
            break;
        }
        case 11:
            if (rng(4) != 0) break;
            out.Put(10, u32(targets.SetSize(SceneResolution::ForPreset(rng(5), rng(2) ? SceneResolution::Size{2560, 1440} : SceneResolution::Size{}))));
            out.Put(11, std::array{targets.Size().width, targets.Size().height, u32(targets.Generation()), u32(targets.Reduced())});
            break;
        case 12: targets.ResolveAll(); break;
        case 13: { // the answer for images of any kind
            const auto keep = image.info;
            for (u32 i = 0; i < 20; ++i) {
                auto &f = image.info;
                f = keep;
                static constexpr u32 widths[] = {1920, 960, 1916, 480}, heights[] = {1080, 540, 1078, 270};
                const u32 w = rng(5);
                if (w < 4) f.size = {widths[w], heights[rng(8) ? w : rng(4)], rng(8) ? 1u : 2u};
                if (!rng(3)) f.resources.levels = 1 + rng(18);
                if (!rng(8)) f.resources.layers = 1 + rng(3);
                if (!rng(8)) f.num_samples = 1 << rng(3);
                if (!rng(8)) f.props.is_block = true;
                if (!rng(8)) f.props.is_depth = !f.props.is_depth;
                const auto s = targets.ProxySize(image, rng(12));
                out.Put(12, std::array{u32(targets.Eligible(image)), u32(targets.EligibleScene(image)), s.width, s.height});
            }
            image.info = keep;
            break;
        }
        }
        out.Put(13, u32(image.scene_proxy));
    }
}

Motion::Draw RandomDraw(Rng &rng) {
    Motion::Draw d;
    d.shader = 1 + rng(3), d.geometry = 0x1000 * (1 + rng(8)), d.indices = 0x9000 + rng(4) * 64, d.topology = rng(3);
    d.index_count = 3 * (1 + rng(3)), d.instances = 1 + (rng(6) == 0 ? rng(3) : 0), d.first_instance = rng(10) == 0 ? rng(100) : 0;
    d.vertices = {rng(2) * 100, 100 + rng(3) * 1000};
    if (rng(40) == 0) d.vertices.count = rng(2) ? 0 : 3 << 20;
    if (rng(60) == 0) d.first_instance = 0xffffffff;
    return d;
}

/// Random frames of draws, targets and reads of the objects' vectors.
void Objects(Out &out, u64 seed, u32 steps, int ssbo, bool threaded) {
    Bench b{threaded};
    Rng rng{seed};
    BbSettings::Get().object_motion = true;
    BbSettings::Get().upscaler = BbSettings::UpscalerFsr3;
    const std::unique_ptr<ObjectMotion> motion{ObjectMotionParameterTest::Make(b.instance, b.scheduler, ssbo)};
    using Shared = Shader::MotionVectors;
    out.Put(20, std::array{u32(motion->Enabled()), u32(Shared::storage_buffers), u32(Shared::params_address != 0), u32(Shared::positions_address != 0),
        u32(BbSettings::Get().object_motion_unavailable != nullptr), u32(ObjectMotionParameterTest::Set(*motion))});
    static constexpr std::array<u32, 2> sizes[] = {{128, 72}, {96, 54}, {64, 36}, {48, 27}, {32, 18}, {16, 9}};
    u32 size = 0;
    for (u32 step = 0; step < steps; ++step) {
        const u32 op = rng(40);
        if (op == 0 || step % 12000 > 2000 && step % 12000 < 2700) {
            motion->OnFrameStart();
            out.Put(21, ObjectMotionParameterTest::Retired(*motion));
        } else if (op == 1) {
            if (rng(3) == 0) size = rng(std::size(sizes));
            RenderState state{};
            state.width = sizes[size][0], state.height = sizes[size][1], state.num_layers = 1;
            state.num_color_attachments = 1 + rng(8);
            const u32 before = state.num_color_attachments;
            motion->Attach(state, state.width, state.height);
            auto &a = state.color_attachments[Shared::Output];
            out.Put(22, std::array{before, u32(state.num_color_attachments), u32(!!a.image_view), u32(a.image_layout), u32(a.is_clear),
                u32(ObjectMotionParameterTest::Layout(*motion)), u32(ObjectMotionParameterTest::Retired(*motion) >> 48)});
            state.num_color_attachments = 8;
            if (a.is_clear) a.clear_value = std::array{rng(), rng(), rng(), rng()};
            else a.clear_value = std::array{0u, 0u, 0u, 0u};
            b.scheduler.BeginRendering(state);
            b.scheduler.EndRendering();
        } else if (op == 2 && rng(4) == 0) {
            const auto [w, h] = sizes[rng(3) ? size : rng(std::size(sizes))];
            bool valid = false;
            const auto view = motion->PrepareRead(b.scheduler.CommandBuffer(), w, h, valid);
            out.Put(23, std::array{u32(!!view), u32(valid), u32(!!motion->Image(w, h)), u32(!!motion->CurrentView(w, h)), u32(!!motion->View()),
                u32(ObjectMotionParameterTest::Layout(*motion))});
            if (valid) out.Put(24, b.Pixel(motion->Image(w, h), vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eGeneral, 0, w - 1, h - 1));
        } else if (op == 3) {
            if (rng(20) == 0) motion->InvalidateHistory();
            Motion::History::GateKey key{.shader = rng(3), .geometry = rng(4), .indices = rng(2), .index_count = 3, .instances = 1};
            out.Put(25, u32(motion->Moving(key, rng(3))));
        } else {
            const u32 index = motion->PrepareDraw(RandomDraw(rng));
            std::array<u32, 9> seen{index};
            if (index) std::memcpy(&seen[1], ObjectMotionParameterTest::Mapped(*motion) + index * 8, 32);
            out.Put(26, seen);
        }
    }
}

/// Scene constants as the game writes them: 216 floats.
void Constants(float *f, Rng &rng) {
    for (u32 i = 0; i < 216; ++i) f[i] = rng.Real(-2, 2);
    f[0] = 3000.0f, f[1] = 1.0f / 3000.0f, f[4] = 1916, f[5] = 1078;
    f[52] = rng.Real(0.5f, 1.5f), f[57] = rng.Real(1, 2.5f), f[62] = rng.Real(1.00001f, 1.001f), f[63] = rng.Real(-0.2f, -0.05f);
}
void Camera(Out &out, u64 seed, u32 steps) {
    Bench b;
    Rng rng{seed};
    BbSettings::Get().object_motion = true;
    BbSettings::Get().upscaler = BbSettings::UpscalerFsr3;
    auto &no_cache = *reinterpret_cast<VideoCore::TextureCache *>(&b); // only the overlay looks into it
    CameraMotion camera(b.instance, b.scheduler, no_cache, b.runtime);
    ObjectMotion objects(b.instance, b.scheduler);
    const u32 width = 160, height = 90;
    const auto depth = b.Make(vk::Format::eD32Sfloat, 32, width, height), motion = b.Make(vk::Format::eR16G16Sfloat, 32, width, height);
    const auto view = [&](VideoCore::ImageId id, vk::Format f, vk::ImageAspectFlagBits a) {
        return b.instance.GetDevice().createImageView({.image = b.images[id].GetImage(), .viewType = vk::ImageViewType::e2D, .format = f,
            .subresourceRange = {a, 0, 1, 0, 1}}).value;
    };
    const auto depth_view = view(depth, vk::Format::eD32Sfloat, vk::ImageAspectFlagBits::eDepth);
    const auto motion_view = view(motion, vk::Format::eR16G16Sfloat, vk::ImageAspectFlagBits::eColor);
    camera.SetObjectMotion(&objects);
    for (u32 step = 0; step < steps; ++step) {
        float f[216];
        Constants(f, rng);
        switch (rng(24)) {
        case 0: f[0] = 100; break;
        case 1: f[4] = 63; break;
        case 2: f[1] = 0.1f; break;
        case 3: f[52] = 0; break;
        case 4: f[63] = 0; break;
        case 5: f[180 + rng(12)] = std::numeric_limits<float>::infinity(); break;
        case 6: f[62] = rng.Real(0.5f, 0.99999f), f[63] = rng.Real(0.01f, 1); break;
        case 7: f[4] = 1280, f[5] = 720; break;
        case 8: f[180 + rng(12)] = std::numeric_limits<float>::quiet_NaN(); break;
        case 9: f[0] = std::numeric_limits<float>::quiet_NaN(); break;
        case 10: f[62] = 1; break;
        }
        camera.OnConstants(f);
        camera.SetJitter({rng.Real(-0.5f, 0.5f), rng.Real(-0.5f, 0.5f)});
        if (rng(8)) camera.OnGBufferPass(depth);
        std::array<float, 12> world{};
        std::array<float, 16> clip{}, forward{}, back{};
        const u32 has_world = camera.WorldCamera(world), has_clip = camera.ClipTransforms(clip, forward, back);
        out.Put(30, std::array{u32(camera.Enabled()), u32(camera.Ready()), camera.Depth().index, camera.RenderSize()[0], camera.RenderSize()[1], has_world, has_clip});
        out.Put(31, std::array{camera.VerticalFov(), camera.Near(), camera.FarPlane(1234.5f)});
        out.Put(32, world), out.Put(33, clip), out.Put(34, forward), out.Put(35, back), out.Put(36, camera.TaaDepthParameters());
        if (step % 8 == 0) {
            const bool with = rng(2);
            if (with) {
                RenderState state{};
                state.width = width, state.height = height, state.num_layers = 1;
                objects.Attach(state, width, height);
                state.color_attachments[7].clear_value = std::array{std::bit_cast<u32>(rng.Real(-1, 1)), std::bit_cast<u32>(rng.Real(-1, 1)),
                    std::bit_cast<u32>(rng.Real(0, 1)), std::bit_cast<u32>(1.0f)};
                b.scheduler.BeginRendering(state);
                b.scheduler.EndRendering();
            }
            auto &d = b.images[depth];
            b.runtime.Transit(&d, vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
            b.runtime.FlushBarriers();
            b.scheduler.CommandBuffer().clearDepthStencilImage(d.GetImage(), vk::ImageLayout::eTransferDstOptimal,
                vk::ClearDepthStencilValue{rng.Real(0, 1), 0}, vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1});
            for (auto id : {depth, motion})
                b.runtime.Transit(&b.images[id], vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eAllCommands, vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite);
            b.runtime.FlushBarriers();
            camera.RecordMotion(b.scheduler.CommandBuffer(), depth_view, motion_view, width, height);
            out.Put(37, std::array{u32(!!camera.ObjectMotionView(width, height)), u32(!!camera.ObjectMotionImage(width, height)), u32(!!camera.ObjectMotionImage(1, 1))});
            b.Settle();
            b.scheduler.CommandBuffer().copyImageToBuffer(b.images[motion].GetImage(), vk::ImageLayout::eGeneral, b.readback,
                vk::BufferImageCopy{.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1}, .imageExtent = {width, height, 1}});
            b.Settle();
            b.scheduler.Finish();
            for (u32 i = 0; i < width * height; i += 7) out.Word(static_cast<const u32 *>(b.info.pMappedData)[i]);
        }
        if (rng(10)) camera.OnDisplayPass(VideoCore::ImageId{1});
        if (rng(30) == 0) camera.InvalidateHistory();
        objects.OnFrameStart();
    }
    camera.SetObjectMotion(nullptr);
    b.scheduler.Finish();
    b.instance.GetDevice().destroyImageView(depth_view);
    b.instance.GetDevice().destroyImageView(motion_view);
}
} // namespace

/// Returns how many words it has written.
REF u64 motion_scenario(u32 what, u32 *room, u64 words, u64 seed, u32 steps) {
    Out out{room, words};
    try {
        switch (what) {
        case 0: Scene(out, seed, steps, false); break;
        case 1: Scene(out, seed, steps, true); break;
        case 2: Objects(out, seed, steps, -1, false); break;
        case 3: Objects(out, seed, steps, 1, false); break;
        case 4: Objects(out, seed, steps, 0, true); break;
        case 5: Camera(out, seed, steps); break;
        }
    } catch (const std::exception &e) {
        std::printf("motion scenario %u: %s\n", what, e.what());
        return 0;
    }
    std::fflush(stdout);
    return out.used;
}

/// Tenths of a ns for each call that runs per draw or image, on a thread of C++'s as the game's GPU thread is.
static void Times(u32 *tenths);
REF void motion_times(u32 *tenths) { std::thread(Times, tenths).join(); }
static void Times(u32 *tenths) {
    Bench b;
    BbSettings::Get().object_motion = true;
    BbSettings::Get().upscaler = BbSettings::UpscalerFsr3;
    const auto color = b.Make(vk::Format::eR8G8B8A8Unorm, 32, 1920, 1080), depth = b.Make(vk::Format::eD32SfloatS8Uint, 32, 1920, 1080),
               other = b.Make(vk::Format::eR8G8B8A8Unorm, 32, 1280, 720);
    SceneTargets targets(b.instance, b.scheduler, b.runtime, [&](VideoCore::ImageId id, u64) { return &b.images[id]; });
    targets.SetSize(SceneResolution::ForPreset(3));
    ObjectMotion objects(b.instance, b.scheduler);
    CameraMotion camera(b.instance, b.scheduler, *reinterpret_cast<VideoCore::TextureCache *>(&b), b.runtime);
    VideoCore::ImageViewInfo cv, dv;
    dv.format = vk::Format::eD32SfloatS8Uint;
    const auto time = [&](u32 n, auto &&f) {
        u64 best = ~0ull;
        for (u32 round = 0; round < 25; ++round) {
            const u64 start = Now();
            for (u32 i = 0; i < n; ++i) f(i);
            best = std::min(best, Now() - start);
        }
        *tenths++ = u32(best * 10 / n);
    };
    volatile u32 sink = 0;
    Rng rng{99};
    std::vector<Motion::Draw> draws(1000);
    for (auto &d : draws) d = RandomDraw(rng), d.vertices.count = std::min(d.vertices.count, 4000u), d.shader = rng();
    for (u32 i = 0; i < 4; ++i) { objects.OnFrameStart(); for (auto &d : draws) objects.PrepareDraw(d); }
    { // a frame of 1000 draws, without the frame's own work
        u64 best = ~0ull;
        for (u32 round = 0; round < 40; ++round) {
            objects.OnFrameStart();
            const u64 start = Now();
            for (auto &d : draws) sink += objects.PrepareDraw(d);
            best = std::min(best, Now() - start);
        }
        *tenths++ = u32(best * 10 / draws.size());
    }
    targets.Attachment(color, cv), targets.Attachment(depth, dv);
    time(100000, [&](u32 i) { sink += u32(i & 1 ? targets.Attachment(color, cv).layout : targets.Attachment(depth, dv).layout); });
    targets.SampleProxy(b.images[color], cv);
    time(100000, [&](u32) { sink += targets.SampleProxy(b.images[color], cv).has_value(); });
    time(100000, [&](u32) { sink += targets.ProxyCurrent(b.images[color]); });
    time(100000, [&](u32) { sink += u32(targets.PrepareSample(b.images[color])); });
    time(100000, [&](u32 i) { sink += targets.Eligible(b.images[i & 1 ? color : depth]); });
    time(100000, [&](u32) { sink += targets.Eligible(b.images[other]); });
    time(100000, [&](u32) { targets.NativeAccess(b.images[color], vk::AccessFlagBits2::eShaderRead); });
    time(100000, [&](u32) { targets.NativeAccess(b.images[other], vk::AccessFlagBits2::eShaderRead); });
    float f[216];
    Constants(f, rng);
    time(100000, [&](u32) { camera.OnConstants(f); });
    f[0] = 1;
    time(100000, [&](u32) { camera.OnConstants(f); });
    RenderState state{};
    objects.Attach(state, 128, 72);
    time(100000, [&](u32) { objects.Attach(state, 128, 72); });
    time(20000, [&](u32) { std::array<float, 16> x, y, z; camera.ClipTransforms(x, y, z); sink += u32(x[0]); });
}
