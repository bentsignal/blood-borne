// Not AMD's: a made-up amd_fidelityfx_framegeneration_dx12.dll for gpu_tests/frame_gen.sh. It writes down every call
// with all it is given and the commands of the lists it gets, and its "generated" frame is a copy of the one it was
// given: what comes back to Vulkan shows that sharing works. $FAKE_FFX: what goes wrong (see `is`).
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <d3d12.h>
#include <windows.h>
#include "ffx_api.h"
#include "ffx_framegeneration.h"
#include "dx12/ffx_api_dx12.h"

namespace {
bool is(const char *what) { const char *v = std::getenv("FAKE_FFX"); return v && std::strstr(v, what); }
constexpr uint64_t Ids[3] = {0xf600000000c00001ull, 0xf600000001000001ull, 0xf600000001000002ull};
const char *const Names[3] = {"3.0.1 (fake)", "4.0.1 (fake)", "4.0.2 (fake)"};
struct Read { ID3D12Resource *buffer; UINT64 bytes; std::string what; D3D12_PLACED_SUBRESOURCE_FOOTPRINT place; UINT rows; UINT64 row; };
struct Context { ID3D12Device *device; uint64_t provider; std::vector<Read> reads; };

// The lists' commands, seen by the functions in their table.
struct Original { void *change, *copy, *close; void **table; };
std::vector<Original> tables;
const Original &of(void *list) { for (auto &t : tables) if (t.table == *static_cast<void ***>(list)) return t; return tables[0]; }
bool own; // what this file records itself is not said
void STDMETHODCALLTYPE OnChange(ID3D12GraphicsCommandList *l, UINT n, const D3D12_RESOURCE_BARRIER *b) {
    for (UINT i = 0; !own && i < n; ++i) std::printf("  D3D12 change %d %d part %x: %x to %x\n", b[i].Type, b[i].Flags, b[i].Transition.Subresource, b[i].Transition.StateBefore, b[i].Transition.StateAfter);
    reinterpret_cast<decltype(&OnChange)>(of(l).change)(l, n, b);
}
void STDMETHODCALLTYPE OnCopy(ID3D12GraphicsCommandList *l, const D3D12_TEXTURE_COPY_LOCATION *d, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION *s, const D3D12_BOX *box) {
    if (!own) for (auto *p : {d, s}) {
        std::printf("  D3D12 copy %s type %d", p == d ? "to" : "from", p->Type);
        const auto &f = p->PlacedFootprint;
        if (p->Type == D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT) std::printf(" at %llu format %d %ux%ux%u row %u\n", f.Offset, f.Footprint.Format, f.Footprint.Width, f.Footprint.Height, f.Footprint.Depth, f.Footprint.RowPitch);
        else std::printf(" part %u\n", p->SubresourceIndex);
    }
    reinterpret_cast<decltype(&OnCopy)>(of(l).copy)(l, d, x, y, z, s, box);
}
HRESULT STDMETHODCALLTYPE OnClose(ID3D12GraphicsCommandList *l) {
    std::printf("  D3D12 close\n");
    return reinterpret_cast<decltype(&OnClose)>(of(l).close)(l);
}
void watch(void *list) {
    auto **table = *static_cast<void ***>(list);
    for (auto &t : tables) if (t.table == table) return;
    // Another program unloads this file while the table still has these functions.
    HMODULE self;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&watch), &self);
    tables.push_back({table[26], table[16], table[9], table});
    DWORD old;
    VirtualProtect(table, 64 * 8, PAGE_READWRITE, &old);
    table[26] = (void *)&OnChange; table[16] = (void *)&OnCopy; table[9] = (void *)&OnClose;
}

void resource(const char *name, const FfxApiResource &r) {
    const auto &d = r.description;
    std::printf("  %s %s type %u format %u %ux%ux%u mips %u flags %u usage %u state %u\n", name, r.resource ? "given" : "none", d.type, d.format, d.width, d.height, d.depth, d.mipCount, d.flags, d.usage, r.state);
}
void three(const char *name, const float *v) { std::printf(" %s %g %g %g", name, v[0], v[1], v[2]); }
void change(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER x{};
    x.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b};
    l->ResourceBarrier(1, &x);
}
// Kept until the context goes, which the GPU is done with then.
void keep(Context &c, ID3D12GraphicsCommandList *l, const FfxApiResource &r, const char *what) {
    auto *from = static_cast<ID3D12Resource *>(r.resource);
    const auto desc = from->GetDesc();
    Read read{nullptr, 0, what};
    c.device->GetCopyableFootprints(&desc, 0, 1, 0, &read.place, &read.rows, &read.row, &read.bytes);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC flat{};
    flat.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    flat.Width = read.bytes; flat.Height = 1; flat.DepthOrArraySize = 1; flat.MipLevels = 1; flat.SampleDesc.Count = 1; flat.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(c.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &flat, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&read.buffer)))) { std::printf("fake FFX: no room to read back\n"); return; }
    D3D12_TEXTURE_COPY_LOCATION s{}, d{};
    s.pResource = from; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    d.pResource = read.buffer; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint = read.place;
    change(l, from, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
    l->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
    change(l, from, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    c.reads.push_back(read);
}
void describe(const ffxApiHeader *h) {
    for (; h; h = h->pNext) {
        std::printf("  type %llx", (unsigned long long)h->type);
        if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION) {
            auto *c = reinterpret_cast<const ffxCreateContextDescFrameGeneration *>(h);
            std::printf(" flags %x display %ux%u render %ux%u format %u", c->flags, c->displaySize.width, c->displaySize.height, c->maxRenderSize.width, c->maxRenderSize.height, c->backBufferFormat);
        } else if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION) std::printf(" version %x", reinterpret_cast<const ffxCreateContextDescFrameGenerationVersion *>(h)->version);
        else if (h->type == FFX_API_DESC_TYPE_OVERRIDE_VERSION) std::printf(" provider %llx", (unsigned long long)reinterpret_cast<const ffxOverrideVersion *>(h)->versionId);
        else if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12) std::printf(" device %s", reinterpret_cast<const ffxCreateBackendDX12Desc *>(h)->device ? "given" : "none");
        std::printf("\n");
    }
}
} // namespace

#define FAKE extern "C" __declspec(dllexport)
FAKE ffxReturnCode_t ffxCreateContext(ffxContext *context, ffxCreateContextDescHeader *desc, const ffxAllocationCallbacks *) {
    std::printf("fake FFX: create\n");
    describe(desc);
    if (is("create")) return 4;
    auto *c = new Context{};
    for (auto *h = desc; h; h = h->pNext) {
        if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12) c->device = reinterpret_cast<ffxCreateBackendDX12Desc *>(h)->device;
        if (h->type == FFX_API_DESC_TYPE_OVERRIDE_VERSION) c->provider = reinterpret_cast<ffxOverrideVersion *>(h)->versionId;
    }
    *context = c;
    return 0;
}
FAKE ffxReturnCode_t ffxDestroyContext(ffxContext *context, const ffxAllocationCallbacks *) {
    auto *c = static_cast<Context *>(*context);
    std::printf("fake FFX: destroy after %zu pictures\n", c->reads.size());
    for (auto &r : c->reads) {
        void *data{};
        if (SUCCEEDED(r.buffer->Map(0, nullptr, &data))) {
            uint64_t h = 1;
            bool flat = true;
            double sums[2]{}; // of the motion, by place: the GPU does not round it the same way every time
            for (UINT y = 0; y < r.rows; ++y) {
                const auto *at = static_cast<const uint8_t *>(data) + y * r.place.Footprint.RowPitch;
                for (UINT64 x = 0; x < r.row; ++x) { h = (h ^ at[x]) * 0x100000001b3ull; if (x >= 8 && at[x] != at[x - 8]) flat = false; }
                for (UINT64 x = 0; r.what == "motion" && x < r.row / 2; ++x) {
                    const uint16_t v = reinterpret_cast<const uint16_t *>(at)[x];
                    sums[x & 1] += std::ldexp((v & 1023) + (v >> 10 & 31 ? 1024 : 0), (v >> 10 & 31 ? v >> 10 & 31 : 1) - 25) * (v >> 15 ? -1 : 1) * (1 + 0.001 * double(x) + 0.003 * y);
                }
            }
            if (r.what == "motion") std::printf("  motion sums %.4g %.4g%s\n", sums[0], sums[1], flat ? ", FLAT" : "");
            else std::printf("  %s hash %016llx%s\n", r.what.c_str(), (unsigned long long)h, flat ? ", FLAT" : "");
            r.buffer->Unmap(0, nullptr);
        }
        r.buffer->Release();
    }
    delete c;
    *context = nullptr;
    return 0;
}
FAKE ffxReturnCode_t ffxConfigure(ffxContext *context, const ffxConfigureDescHeader *desc) {
    std::printf("fake FFX: configure %s type %llx next %d\n", context && *context ? "it" : "all", (unsigned long long)desc->type, desc->pNext != nullptr);
    if (desc->type == FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG) {
        auto *d = reinterpret_cast<const ffxConfigureDescGlobalDebug *>(desc);
        std::printf("  effect %llx level %x\n", (unsigned long long)d->effectId, d->debugLevel);
        std::fflush(stdout);
        d->fpMessage(1, L"watch out");
        d->fpMessage(0, nullptr);
        return is("debug") ? 3 : 0;
    }
    if (desc->type == FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION) {
        auto *d = reinterpret_cast<const ffxConfigureDescFrameGeneration *>(desc);
        const auto &r = d->generationRect;
        std::printf("  chain %d calls %d %d %d %d enabled %d async %d flags %x only %d part %d %d %d %d frame %llu\n", d->swapChain != nullptr, d->presentCallback != nullptr, d->presentCallbackUserContext != nullptr,
                    d->frameGenerationCallback != nullptr, d->frameGenerationCallbackUserContext != nullptr, d->frameGenerationEnabled, d->allowAsyncWorkloads, d->flags, d->onlyPresentGenerated, r.left, r.top, r.width, r.height, (unsigned long long)d->frameID);
        resource("hudless", d->HUDLessColor);
        if (is("setup") && d->frameID == 1) return 5;
    }
    return 0;
}
FAKE ffxReturnCode_t ffxQuery(ffxContext *context, ffxQueryDescHeader *desc) {
    std::printf("fake FFX: query %s type %llx\n", context && *context ? "it" : "all", (unsigned long long)desc->type);
    if (desc->type == FFX_API_QUERY_DESC_TYPE_GET_VERSIONS) {
        auto *q = reinterpret_cast<ffxQueryDescGetVersions *>(desc);
        std::printf("  of %llx device %s room %llu ids %d names %d\n", (unsigned long long)q->createDescType, q->device ? "given" : "none", (unsigned long long)*q->outputCount, q->versionIds != nullptr, q->versionNames != nullptr);
        if (is("query1") && !q->versionIds) return 2;
        if (is("query2") && q->versionIds) return 2;
        if (is("none")) { *q->outputCount = 0; return 0; }
        if (is("many")) { *q->outputCount = 65; return 0; }
        const uint64_t n = is("absent") ? 1 : 3;
        for (uint64_t i = 0; q->versionIds && i < n && i < *q->outputCount; ++i) { q->versionIds[i] = Ids[i] | (is("driver") ? 0x80000000ull : 0); q->versionNames[i] = i == 0 && is("null") ? nullptr : Names[i]; }
        *q->outputCount = is("more") && q->versionIds ? n + 1 : n;
        return 0;
    }
    if (desc->type == FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION) {
        auto *q = reinterpret_cast<ffxQueryGetProviderVersion *>(desc);
        const auto id = static_cast<Context *>(*context)->provider;
        q->versionId = is("other") ? Ids[0] : id;
        q->versionName = (id & 0xffff) == 2 ? Names[2] : (id & 0xffffff) == 1 ? Names[1] : Names[0];
        return 0;
    }
    if (desc->type == FFX_API_QUERY_DESC_TYPE_FRAMEGENERATION_GPU_MEMORY_USAGE) {
        auto *q = reinterpret_cast<ffxQueryDescFrameGenerationGetGPUMemoryUsage *>(desc);
        *q->gpuMemoryUsageFrameGeneration = {123456789012ull, 345678ull};
        return is("memory") ? 6 : 0;
    }
    return 2;
}
FAKE ffxReturnCode_t ffxDispatch(ffxContext *context, const ffxDispatchDescHeader *desc) {
    auto &c = *static_cast<Context *>(*context);
    std::printf("fake FFX: dispatch type %llx next %d\n", (unsigned long long)desc->type, desc->pNext != nullptr);
    if (desc->type == FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2) {
        auto *d = reinterpret_cast<const ffxDispatchDescFrameGenerationPrepareV2 *>(desc);
        auto *l = static_cast<ID3D12GraphicsCommandList *>(d->commandList);
        watch(l);
        std::printf("  frame %llu flags %x render %ux%u jitter %g %g scale %g %g time %s reset %d near %g far %g fov %g meters %g\n", (unsigned long long)d->frameID, d->flags, d->renderSize.width, d->renderSize.height,
                    d->jitterOffset.x, d->jitterOffset.y, d->motionVectorScale.x, d->motionVectorScale.y, d->frameTimeDelta > 0 && d->frameTimeDelta < 200 ? "given" : "wrong", d->reset, d->cameraNear, d->cameraFar,
                    d->cameraFovAngleVertical, d->viewSpaceToMetersFactor);
        three(" position", d->cameraPosition); three("up", d->cameraUp); three("right", d->cameraRight); three("forward", d->cameraForward);
        std::printf("\n");
        resource("depth", d->depth);
        resource("motion", d->motionVectors);
        own = true;
        keep(c, l, d->depth, "depth");
        keep(c, l, d->motionVectors, "motion");
        own = false;
        return is("prepare") && d->frameID == 1 ? 7 : 0;
    }
    if (desc->type == FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION) {
        auto *d = reinterpret_cast<const ffxDispatchDescFrameGeneration *>(desc);
        auto *l = static_cast<ID3D12GraphicsCommandList *>(d->commandList);
        const auto &r = d->generationRect;
        std::printf("  frame %llu count %u reset %d transfer %u light %g %g part %d %d %d %d\n", (unsigned long long)d->frameID, d->numGeneratedFrames, d->reset, d->backbufferTransferFunction, d->minMaxLuminance[0], d->minMaxLuminance[1],
                    r.left, r.top, r.width, r.height);
        resource("color", d->presentColor);
        for (auto &o : d->outputs) resource("output", o);
        auto *from = static_cast<ID3D12Resource *>(d->presentColor.resource), *to = static_cast<ID3D12Resource *>(d->outputs[0].resource);
        own = true;
        change(l, from, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        change(l, to, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
        l->CopyResource(to, from);
        change(l, from, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        change(l, to, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        own = false;
        return is("generate") && d->frameID == 1 ? 9 : 0;
    }
    return 2;
}
