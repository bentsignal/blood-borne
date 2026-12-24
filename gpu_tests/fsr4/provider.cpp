// A stand-in for AMD's FSR 4.1 DLLs in the tests, which no PC without an AMD card can run: it says all that it is given
// on the standard output, and writes a picture that depends on it, on the GPU. make.sh builds it once for DirectX 12 as
// 4.1.1, and as 4.1.2 for DirectX 12 and for Vulkan.
//
// BB_FAKE_QUIET=1: it says nothing. BB_FAKE_FSR has what is to go wrong, as "create=3,dispatch=5@2": the code that a call gives, the second time.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <windows.h>
#ifdef VULKAN
#include <vulkan/vulkan.h>
#include "vk/ffx_api_vk.h"
#else
#include <d3d12.h>
#include "dx12/ffx_api_dx12.h"
#endif
#include "ffx_api.h"
#include "ffx_upscale.h"

namespace {
#ifdef VULKAN
constexpr const char *Who = "fake Vulkan " VERSION;
#else
constexpr const char *Who = "fake DX12 " VERSION;
#endif
constexpr bool Is412 = VERSION[4] == '2';
constexpr uint64_t Id = 0xf5a5ca1e01001000 + (Is412 ? 2 : 1);

const bool quiet = std::getenv("BB_FAKE_QUIET"); // for measuring times
template <typename... T> void Say(const char *f, T... v) { if (!quiet) std::printf(f, v...); }

// The value behind `key=` in BB_FAKE_FSR.
std::string Wrong(const char *key) {
    const char *all = std::getenv("BB_FAKE_FSR");
    const std::string text = std::string{","} + (all ? all : "") + ",", want = std::string{","} + key + "=";
    const auto at = text.find(want);
    if (at == std::string::npos) return "";
    const auto from = at + want.size();
    return text.substr(from, text.find(',', from) - from);
}
// The code for the `n`th call.
uint32_t Code(const char *key, unsigned n = 1) {
    const auto text = Wrong(key);
    if (text.empty()) return 0;
    const auto at = text.find('@');
    if (at != std::string::npos && unsigned(std::atoi(text.c_str() + at + 1)) != n) return 0;
    return uint32_t(std::atoi(text.c_str()));
}

struct Context {
    ffxCreateContextDescUpscale made;
    unsigned dispatched;
#ifdef VULKAN
    VkDevice device;
    PFN_vkGetDeviceProcAddr get;
#else
    ID3D12Device *device;
    ID3D12DescriptorHeap *own, *shown;
#endif
};

void SayImage(const char *name, const FfxApiResource &r) {
    const auto &d = r.description;
    Say("  %s%s type %u format %u %ux%u depth %u mips %u flags %x usage %x state %x\n", name, r.resource ? "" : " none", d.type, d.format, d.width, d.height,
        d.depth, d.mipCount, d.flags, d.usage, r.state);
}
void SayChain(const ffxApiHeader *h) {
    for (; h; h = h->pNext) {
        Say("  desc %llx", static_cast<unsigned long long>(h->type));
        switch (h->type) {
        case FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE: {
            const auto &c = *reinterpret_cast<const ffxCreateContextDescUpscale *>(h);
            Say(": flags %x, %ux%u to %ux%u, message %d", c.flags, c.maxRenderSize.width, c.maxRenderSize.height, c.maxUpscaleSize.width, c.maxUpscaleSize.height, c.fpMessage != nullptr);
            break;
        }
        case FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION: Say(": %x", reinterpret_cast<const ffxCreateContextDescUpscaleVersion *>(h)->version); break;
        case FFX_API_DESC_TYPE_OVERRIDE_VERSION: Say(": %llx", static_cast<unsigned long long>(reinterpret_cast<const ffxOverrideVersion *>(h)->versionId)); break;
        }
        Say("\n");
    }
}
// Four numbers from 0 to 1 that depend on every word.
void Color(const ffxDispatchDescUpscale &d, float *out) {
    const float words[] = {d.jitterOffset.x, d.jitterOffset.y, d.motionVectorScale.x, d.motionVectorScale.y, float(d.renderSize.width), float(d.renderSize.height), float(d.upscaleSize.width),
        float(d.upscaleSize.height), float(d.enableSharpening), d.sharpness, d.frameTimeDelta, d.preExposure, float(d.reset), d.cameraNear, d.cameraFar, d.cameraFovAngleVertical,
        d.viewSpaceToMetersFactor, float(d.flags)};
    uint64_t h = 0xcbf29ce484222325;
    for (unsigned char c : std::string{reinterpret_cast<const char *>(words), sizeof(words)}) h = (h ^ c) * 0x100000001b3;
    for (int i = 0; i < 4; ++i) out[i] = float(h >> (i * 16) & 0xff) / 256.0f;
}
} // namespace

extern "C" {
__declspec(dllexport) ffxReturnCode_t ffxCreateContext(ffxContext *context, ffxCreateContextDescHeader *desc, const ffxAllocationCallbacks *memory) {
    Say("%s: create, context %d, callbacks %d\n", Who, *context != nullptr, memory != nullptr);
    SayChain(desc);
    if (const auto code = Code("create")) return code;
    if (!Wrong("nothing").empty()) return 0;
    auto *c = new Context{};
    for (const auto *h = desc; h; h = h->pNext) {
        if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE) c->made = *reinterpret_cast<const ffxCreateContextDescUpscale *>(h);
#ifdef VULKAN
        if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK) {
            const auto &b = reinterpret_cast<const ffxCreateBackendVKDesc *>(h)->deviceContext;
            c->device = b.vkDevice;
            c->get = b.vkDeviceProcAddr;
        }
#else
        if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12) c->device = reinterpret_cast<const ffxCreateBackendDX12Desc *>(h)->device;
#endif
    }
#ifndef VULKAN
    D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    c->device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&c->own));
    heap.NumDescriptors = 8;
    heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    c->device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&c->shown));
#endif
    if (c->made.fpMessage && !Wrong("message").empty()) c->made.fpMessage(1, L"a message");
    *context = c;
    return 0;
}
__declspec(dllexport) ffxReturnCode_t ffxDestroyContext(ffxContext *context, const ffxAllocationCallbacks *memory) {
    Say("%s: destroy, context %d, callbacks %d\n", Who, *context != nullptr, memory != nullptr);
    auto *c = static_cast<Context *>(*context);
#ifndef VULKAN
    c->own->Release();
    c->shown->Release();
#endif
    delete c;
    *context = nullptr;
    return 0;
}
__declspec(dllexport) ffxReturnCode_t ffxConfigure(ffxContext *context, const ffxConfigureDescHeader *) {
    Say("%s: configure\n", Who);
    return *context ? 0 : 1;
}
__declspec(dllexport) ffxReturnCode_t ffxQuery(ffxContext *context, ffxQueryDescHeader *desc) {
    Say("%s: query %llx, context %d\n", Who, static_cast<unsigned long long>(desc->type), context != nullptr);
    if (desc->type == FFX_API_QUERY_DESC_TYPE_GET_VERSIONS) {
        auto &q = *reinterpret_cast<ffxQueryDescGetVersions *>(desc);
        Say("  of %llx, device %d, room %llu, ids %d, names %d\n", static_cast<unsigned long long>(q.createDescType), q.device != nullptr, static_cast<unsigned long long>(*q.outputCount),
            q.versionIds != nullptr, q.versionNames != nullptr);
        static const char *names[] = {"3.1.5", nullptr, "4.1.0", VERSION " i8", VERSION, "2.3.4"};
        static const char *without[] = {"3.1.5", nullptr, "4.1.0", VERSION " i8", "4.1.9", "2.3.4"};
        static const char *added[] = {"3.1.5", nullptr, "4.1.0", "4.1.20", VERSION " (added)", "2.3.4"};
        const auto which = Wrong("names");
        const char **list = which == "without" ? without : which == "added" ? added : names;
        if (const auto code = Code(q.versionIds ? "names2" : "names1")) return code;
        if (!Wrong("count").empty()) { *q.outputCount = std::strtoull(Wrong("count").c_str(), nullptr, 10); return 0; }
        if (q.versionIds) for (unsigned i = 0; i < 6 && i < *q.outputCount; ++i) { q.versionIds[i] = Is412 && which != "added" && i == 3 ? Id + 0x100 : i == 4 ? Id : i; q.versionNames[i] = list[i]; }
        *q.outputCount = q.versionIds && !Wrong("more").empty() ? 7 : 6;
        return 0;
    }
    if (desc->type == FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION) {
        auto &q = *reinterpret_cast<ffxQueryGetProviderVersion *>(desc);
        if (const auto code = Code("version")) return code;
        q.versionId = Is412 && Wrong("names") != "added" ? Id + 0x100 : Id;
        q.versionName = !Wrong("other").empty() ? "3.1.5" : Is412 && Wrong("names") != "added" ? VERSION " i8" : VERSION;
        if (!Wrong("unnamed").empty()) q.versionName = nullptr;
        return 0;
    }
    if (desc->type == FFX_API_QUERY_DESC_TYPE_UPSCALE_GPU_MEMORY_USAGE) {
        if (const auto code = Code("memory")) return code;
        auto *m = reinterpret_cast<ffxQueryDescUpscaleGetGPUMemoryUsage *>(desc)->gpuMemoryUsageUpscaler;
        m->totalUsageInBytes = 123456789012;
        m->aliasableUsageInBytes = 4567;
        return 0;
    }
    return 2;
}
__declspec(dllexport) ffxReturnCode_t ffxDispatch(ffxContext *context, const ffxDispatchDescHeader *desc) {
    auto &c = *static_cast<Context *>(*context);
    const auto &d = *reinterpret_cast<const ffxDispatchDescUpscale *>(desc);
    Say("%s: dispatch %llx, next %d\n", Who, static_cast<unsigned long long>(desc->type), desc->pNext != nullptr);
    SayImage("color", d.color); SayImage("depth", d.depth); SayImage("motion", d.motionVectors); SayImage("exposure", d.exposure);
    SayImage("reactive", d.reactive); SayImage("composition", d.transparencyAndComposition); SayImage("output", d.output);
    Say("  jitter %a %a, motion %a %a, %ux%u to %ux%u, sharpen %d %a, time %a, exposure %a, reset %d, near %a, far %a, angle %a, meters %a, flags %x\n", d.jitterOffset.x, d.jitterOffset.y,
        d.motionVectorScale.x, d.motionVectorScale.y, d.renderSize.width, d.renderSize.height, d.upscaleSize.width, d.upscaleSize.height, d.enableSharpening, d.sharpness, d.frameTimeDelta, d.preExposure,
        d.reset, d.cameraNear, d.cameraFar, d.cameraFovAngleVertical, d.viewSpaceToMetersFactor, d.flags);
    if (const auto code = Code("dispatch", ++c.dispatched)) return code;
    float color[4];
    Color(d, color);
#ifdef VULKAN
    const auto clear = PFN_vkCmdClearColorImage(c.get(c.device, "vkCmdClearColorImage"));
    VkClearColorValue value;
    std::memcpy(value.float32, color, sizeof(color));
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    clear(VkCommandBuffer(d.commandList), VkImage(d.output.resource), VK_IMAGE_LAYOUT_GENERAL, &value, 1, &range);
#else
    auto *list = static_cast<ID3D12GraphicsCommandList *>(d.commandList);
    auto *from = static_cast<ID3D12Resource *>(d.color.resource), *to = static_cast<ID3D12Resource *>(d.output.resource);
    const auto place = c.own->GetCPUDescriptorHandleForHeapStart();
    auto shown = c.shown->GetCPUDescriptorHandleForHeapStart();
    auto gpu = c.shown->GetGPUDescriptorHandleForHeapStart();
    const auto step = c.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) * (c.dispatched % 8);
    shown.ptr += step;
    gpu.ptr += step;
    c.device->CreateUnorderedAccessView(to, nullptr, nullptr, place);
    c.device->CreateUnorderedAccessView(to, nullptr, nullptr, shown);
    list->SetDescriptorHeaps(1, &c.shown);
    list->ClearUnorderedAccessViewFloat(gpu, place, to, color, 0, nullptr);
    // Colors with 16 bits come through as they are: the picture shows that the scene was there in time.
    if (from->GetDesc().Format == to->GetDesc().Format) {
        const auto change = [&](ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
            D3D12_RESOURCE_BARRIER b{};
            b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
            list->ResourceBarrier(1, &b);
        };
        change(from, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        change(to, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION a{}, b{};
        a.pResource = from;
        b.pResource = to;
        const D3D12_BOX box{0, 0, 0, d.renderSize.width, d.renderSize.height, 1};
        list->CopyTextureRegion(&b, 0, 0, 0, &a, &box);
        change(from, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        change(to, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
#endif
    return 0;
}
}
