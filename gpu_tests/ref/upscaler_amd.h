// The part of ref/upscaler.cpp for FSR 4.1 on an AMD card, with BB_TEST_AMD=1: any other GPU says that it is one, AMD's
// DLLs are the stand-ins of gpu_tests/fsr4, and what is said to Vulkan and DirectX 12 beyond the usual is written down.
// Vulkan and DirectX 12 themselves are the real ones: memory, images and fences are really shared between them.
#pragma once
#include <d3d12.h>
#include <dxgi1_6.h>

const bool amd = std::getenv("BB_TEST_AMD") != nullptr;
constexpr u32 AmdVendor = 0x1002;
u32 vendor = AmdVendor;

// ---- Vulkan

template <typename T> const T *Next(const void *chain, VkStructureType type) {
    for (auto *n = static_cast<const VkBaseInStructure *>(chain); n; n = n->pNext) if (n->sType == type) return reinterpret_cast<const T *>(n);
    return nullptr;
}
std::string Chain(const void *chain) {
    std::string text;
    for (auto *n = static_cast<const VkBaseInStructure *>(chain); n; n = n->pNext) text += fmt::format(" {}", u32(n->sType));
    return text;
}
void Forget(u64 handle) { std::scoped_lock lock{log_mutex}; named.erase(handle); }
#define AMD_HOOKED std::scoped_lock lock{log_mutex}; if (amd && logging)

void VKAPI_CALL OnProperties(VkPhysicalDevice p, VkPhysicalDeviceProperties2 *out) {
    static const auto real = PFN_vkGetPhysicalDeviceProperties2(GetProcAddress(GetModuleHandleW(L"vulkan-1.dll"), "vkGetPhysicalDeviceProperties2"));
    real(p, out);
    out->properties.vendorID = vendor;
}
VkResult VKAPI_CALL OnBuffer(VkDevice d, const VkBufferCreateInfo *c, const VkAllocationCallbacks *a, VkBuffer *out) {
    static const auto real = Real<PFN_vkCreateBuffer>("vkCreateBuffer");
    const auto r = real(d, c, a, out);
    Forget(u64(*out));
    AMD_HOOKED Note(trace->made, "buffer {} usage {:x} flags {:x} sharing {} next{}", c->size, c->usage, c->flags, u32(c->sharingMode), Chain(c->pNext));
    return r;
}
VkResult VKAPI_CALL OnMemory(VkDevice d, const VkMemoryAllocateInfo *c, const VkAllocationCallbacks *a, VkDeviceMemory *out) {
    static const auto real = Real<PFN_vkAllocateMemory>("vkAllocateMemory");
    {
        AMD_HOOKED {
            const auto *imported = Next<VkImportMemoryWin32HandleInfoKHR>(c->pNext, VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR);
            const auto *own = Next<VkMemoryDedicatedAllocateInfo>(c->pNext, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
            Note(trace->made, "memory {} type {} next{}, imported {:x} {} {}, for image {} buffer {}", c->allocationSize, c->memoryTypeIndex, Chain(c->pNext), imported ? u32(imported->handleType) : 0,
                 imported && imported->handle, imported && imported->name, own && own->image, own && own->buffer);
        }
    }
    return real(d, c, a, out);
}
std::set<u64> fences; // the semaphores that are DirectX's
VkResult VKAPI_CALL OnSemaphore(VkDevice d, const VkSemaphoreCreateInfo *c, const VkAllocationCallbacks *a, VkSemaphore *out) {
    static const auto real = Real<PFN_vkCreateSemaphore>("vkCreateSemaphore");
    const auto r = real(d, c, a, out);
    AMD_HOOKED {
        named.erase(u64(*out));
        fences.erase(u64(*out));
        const auto *type = Next<VkSemaphoreTypeCreateInfo>(c->pNext, VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
        Note(trace->made, "semaphore type {} at {} next{}", type ? u32(type->semaphoreType) : 9, type ? type->initialValue : 0, Chain(c->pNext));
    }
    return r;
}
VkResult VKAPI_CALL OnImportSemaphore(VkDevice d, const VkImportSemaphoreWin32HandleInfoKHR *c) {
    static const auto real = Real<PFN_vkImportSemaphoreWin32HandleKHR>("vkImportSemaphoreWin32HandleKHR");
    {
        AMD_HOOKED {
            fences.insert(u64(c->semaphore));
            Note(trace->commands, "fence {} imported: flags {:x} type {:x} {} {}", Name(u64(c->semaphore)), c->flags, u32(c->handleType), c->handle != nullptr, c->name != nullptr);
        }
    }
    return real(d, c);
}
// On the scheduler's own thread: the order among the commands is not the same each time.
VkResult VKAPI_CALL OnSubmit(VkQueue q, u32 n, const VkSubmitInfo2 *s, VkFence f) {
    static const auto real = Real<PFN_vkQueueSubmit2>("vkQueueSubmit2");
    {
        AMD_HOOKED for (u32 i = 0; i < n; ++i) {
            for (u32 k = 0; k < s[i].waitSemaphoreInfoCount; ++k)
                if (const auto &w = s[i].pWaitSemaphoreInfos[k]; fences.contains(u64(w.semaphore))) Note(trace->made, "waits for DirectX's {} at {:x}", w.value, w.stageMask);
            for (u32 k = 0; k < s[i].signalSemaphoreInfoCount; ++k)
                if (const auto &w = s[i].pSignalSemaphoreInfos[k]; fences.contains(u64(w.semaphore))) Note(trace->made, "tells DirectX {} at {:x}", w.value, w.stageMask);
        }
    }
    return real(q, n, s, f);
}
VkResult VKAPI_CALL OnShader(VkDevice d, const VkShaderModuleCreateInfo *c, const VkAllocationCallbacks *a, VkShaderModule *out) {
    static const auto real = Real<PFN_vkCreateShaderModule>("vkCreateShaderModule");
    {
        AMD_HOOKED Note(trace->made, "shader {} bytes {:x}", c->codeSize, std::hash<std::string_view>{}({reinterpret_cast<const char *>(c->pCode), c->codeSize}));
    }
    return real(d, c, a, out);
}
VkResult VKAPI_CALL OnQueryPool(VkDevice d, const VkQueryPoolCreateInfo *c, const VkAllocationCallbacks *a, VkQueryPool *out) {
    static const auto real = Real<PFN_vkCreateQueryPool>("vkCreateQueryPool");
    { AMD_HOOKED Note(trace->made, "queries type {} x {}", u32(c->queryType), c->queryCount); }
    return real(d, c, a, out);
}
void VKAPI_CALL OnFromBuffer(VkCommandBuffer cmd, VkBuffer from, VkImage to, VkImageLayout l, u32 n, const VkBufferImageCopy *r) {
    static const auto real = Real<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage");
    {
        AMD_HOOKED for (u32 i = 0; i < n; ++i)
            Note(trace->commands, "from buffer {} to {} in {}: {} {} {} {} {} {} {}", Name(u64(from)), Name(u64(to)), u32(l), r[i].bufferOffset, r[i].bufferRowLength, r[i].bufferImageHeight,
                 Text(r[i].imageSubresource), Text(r[i].imageOffset), r[i].imageExtent.width, r[i].imageExtent.height);
    }
    real(cmd, from, to, l, n, r);
}
void VKAPI_CALL OnCopyBuffer(VkCommandBuffer cmd, VkBuffer from, VkBuffer to, u32 n, const VkBufferCopy *r) {
    static const auto real = Real<PFN_vkCmdCopyBuffer>("vkCmdCopyBuffer");
    { AMD_HOOKED for (u32 i = 0; i < n; ++i) Note(trace->commands, "copy buffer {} to {}: {} to {}, {}", Name(u64(from)), Name(u64(to)), r[i].srcOffset, r[i].dstOffset, r[i].size); }
    real(cmd, from, to, n, r);
}
void VKAPI_CALL OnFillBuffer(VkCommandBuffer cmd, VkBuffer to, VkDeviceSize at, VkDeviceSize size, u32 v) {
    static const auto real = Real<PFN_vkCmdFillBuffer>("vkCmdFillBuffer");
    { AMD_HOOKED Note(trace->commands, "fill {} {}+{} with {:x}", Name(u64(to)), at, size, v); }
    real(cmd, to, at, size, v);
}
void VKAPI_CALL OnOldBarrier(VkCommandBuffer cmd, VkPipelineStageFlags from, VkPipelineStageFlags to, VkDependencyFlags f, u32 m, const VkMemoryBarrier *mb, u32 b, const VkBufferMemoryBarrier *bb, u32 n,
                             const VkImageMemoryBarrier *ib) {
    static const auto real = Real<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
    {
        AMD_HOOKED {
            Note(trace->commands, "old barriers {:x} to {:x}, {:x}", from, to, f);
            for (u32 i = 0; i < m; ++i) Note(trace->commands, "  memory {:x} to {:x}", mb[i].srcAccessMask, mb[i].dstAccessMask);
            for (u32 i = 0; i < b; ++i) Note(trace->commands, "  buffer {} {:x} to {:x}, queues {} {}, {}+{}", Name(u64(bb[i].buffer)), bb[i].srcAccessMask, bb[i].dstAccessMask, bb[i].srcQueueFamilyIndex,
                bb[i].dstQueueFamilyIndex, bb[i].offset, bb[i].size);
            for (u32 i = 0; i < n; ++i) Note(trace->commands, "  image {} {:x} to {:x}, layout {} to {}, queues {} {}, {:x} {}+{} {}+{}", Name(u64(ib[i].image)), ib[i].srcAccessMask, ib[i].dstAccessMask,
                u32(ib[i].oldLayout), u32(ib[i].newLayout), ib[i].srcQueueFamilyIndex, ib[i].dstQueueFamilyIndex, ib[i].subresourceRange.aspectMask, ib[i].subresourceRange.baseMipLevel,
                ib[i].subresourceRange.levelCount, ib[i].subresourceRange.baseArrayLayer, ib[i].subresourceRange.layerCount);
        }
    }
    real(cmd, from, to, f, m, mb, b, bb, n, ib);
}
void VKAPI_CALL OnBindSets(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipelineLayout l, u32 first, u32 n, const VkDescriptorSet *s, u32 k, const u32 *offsets) {
    static const auto real = Real<PFN_vkCmdBindDescriptorSets>("vkCmdBindDescriptorSets");
    {
        AMD_HOOKED {
            Note(trace->commands, "bind sets {}+{} at {}", first, n, u32(point));
            for (u32 i = 0; i < k; ++i) Note(trace->commands, "  offset {}", offsets[i]);
        }
    }
    real(cmd, point, l, first, n, s, k, offsets);
}
void VKAPI_CALL OnUpdateSets(VkDevice d, u32 n, const VkWriteDescriptorSet *w, u32 c, const VkCopyDescriptorSet *copies) {
    static const auto real = Real<PFN_vkUpdateDescriptorSets>("vkUpdateDescriptorSets");
    {
        AMD_HOOKED for (u32 i = 0; i < n; ++i) {
            Note(trace->commands, "write {} [{}] type {} x {}", w[i].dstBinding, w[i].dstArrayElement, u32(w[i].descriptorType), w[i].descriptorCount);
            for (u32 k = 0; k < w[i].descriptorCount; ++k) {
                if (w[i].pImageInfo) Note(trace->commands, "  view {} layout {} sampler {}", Name(u64(w[i].pImageInfo[k].imageView)), u32(w[i].pImageInfo[k].imageLayout), w[i].pImageInfo[k].sampler != VK_NULL_HANDLE);
                if (w[i].pBufferInfo) Note(trace->commands, "  buffer {} {}+{}", Name(u64(w[i].pBufferInfo[k].buffer)), w[i].pBufferInfo[k].offset, w[i].pBufferInfo[k].range);
            }
        }
    }
    real(d, n, w, c, copies);
}
void VKAPI_CALL OnResetQueries(VkCommandBuffer cmd, VkQueryPool p, u32 first, u32 n) {
    static const auto real = Real<PFN_vkCmdResetQueryPool>("vkCmdResetQueryPool");
    { AMD_HOOKED Note(trace->commands, "reset queries {}+{}", first, n); }
    real(cmd, p, first, n);
}
void VKAPI_CALL OnTimestamp(VkCommandBuffer cmd, VkPipelineStageFlagBits stage, VkQueryPool p, u32 n) {
    static const auto real = Real<PFN_vkCmdWriteTimestamp>("vkCmdWriteTimestamp");
    { AMD_HOOKED Note(trace->commands, "timestamp {} at {:x}", n, u32(stage)); }
    real(cmd, stage, p, n);
}

// ---- changing other people's tables

void Patch(void **slot, void *own, void **real = nullptr) {
    if (*slot == own) return;
    if (real) *real = *slot;
    DWORD old;
    VirtualProtect(slot, 8, PAGE_READWRITE, &old);
    *slot = own;
    VirtualProtect(slot, 8, old, &old);
}
// Vulkan's functions that this DLL calls by name (fsr411.cpp and v07's C do).
template <typename F> void PatchImports(F own) {
    HMODULE self;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, LPCWSTR(&vendor), &self);
    auto *base = reinterpret_cast<u8 *>(self);
    const auto &nt = *reinterpret_cast<IMAGE_NT_HEADERS64 *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
    for (auto *i = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress); i->Name; ++i) {
        if (_stricmp(reinterpret_cast<char *>(base + i->Name), "vulkan-1.dll")) continue;
        auto *name = reinterpret_cast<IMAGE_THUNK_DATA64 *>(base + i->OriginalFirstThunk);
        auto *at = reinterpret_cast<IMAGE_THUNK_DATA64 *>(base + i->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++at)
            if (void *f = own(reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + name->u1.AddressOfData)->Name)) Patch(reinterpret_cast<void **>(&at->u1.Function), f);
    }
}

// ---- DirectX 12

template <typename F> F *Table(void *object) { return *reinterpret_cast<F **>(object); }
// The real function of a hook, by its own address.
std::map<void *, void *> dx_real;
#define DX(own) (reinterpret_cast<decltype(&own)>(dx_real[reinterpret_cast<void *>(&own)]))
template <typename F> void PatchDx(void *object, u32 slot, F own) {
    void *was{};
    Patch(Table<void *>(object) + slot, reinterpret_cast<void *>(own), &was);
    if (was) dx_real[reinterpret_cast<void *>(own)] = was;
}
std::string Text(const D3D12_RESOURCE_DESC &d) {
    return fmt::format("dimension {} align {} {}x{}x{} mips {} format {} samples {} {} layout {} flags {:x}", u32(d.Dimension), d.Alignment, d.Width, d.Height, d.DepthOrArraySize, d.MipLevels, u32(d.Format),
        d.SampleDesc.Count, d.SampleDesc.Quality, u32(d.Layout), u32(d.Flags));
}
std::string Text(const D3D12_TEXTURE_COPY_LOCATION *l) {
    if (l->Type == D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX) return fmt::format("{} [{}]", Name(u64(l->pResource)), l->SubresourceIndex);
    const auto &p = l->PlacedFootprint;
    return fmt::format("{} at {} as {} {}x{}x{} rows {}", Name(u64(l->pResource)), p.Offset, u32(p.Footprint.Format), p.Footprint.Width, p.Footprint.Height, p.Footprint.Depth, p.Footprint.RowPitch);
}
HRESULT STDMETHODCALLTYPE DxDesc(IDXGIAdapter1 *a, DXGI_ADAPTER_DESC1 *out) {
    const auto r = DX(DxDesc)(a, out);
    if (vendor) out->VendorId = vendor;
    return r;
}
void PatchList(void *);
HRESULT STDMETHODCALLTYPE DxAllocator(ID3D12Device *d, D3D12_COMMAND_LIST_TYPE type, REFIID id, void **out) {
    const auto r = DX(DxAllocator)(d, type, id, out);
    Forget(u64(*out));
    return r;
}
HRESULT STDMETHODCALLTYPE DxQueue(ID3D12Device *d, const D3D12_COMMAND_QUEUE_DESC *c, REFIID id, void **out) {
    { AMD_HOOKED Note(trace->commands, "DX12 queue {} {} {:x} {}", u32(c->Type), c->Priority, u32(c->Flags), c->NodeMask); }
    return DX(DxQueue)(d, c, id, out);
}
HRESULT STDMETHODCALLTYPE DxResource(ID3D12Device *d, const D3D12_HEAP_PROPERTIES *h, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC *c, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE *clear, REFIID id,
                                     void **out) {
    const auto r = DX(DxResource)(d, h, flags, c, state, clear, id, out);
    AMD_HOOKED {
        if (out) named.erase(u64(*out));
        Note(trace->commands, "DX12 resource heap {} {} {} {} {}, {:x}, {}, state {:x} clear {}: {:x}", u32(h->Type), u32(h->CPUPageProperty), u32(h->MemoryPoolPreference), h->CreationNodeMask, h->VisibleNodeMask,
             u32(flags), Text(*c), u32(state), clear != nullptr, u32(r));
    }
    return r;
}
HRESULT STDMETHODCALLTYPE DxShare(ID3D12Device *d, ID3D12DeviceChild *o, const SECURITY_ATTRIBUTES *s, DWORD access, LPCWSTR name, HANDLE *out) {
    const auto r = DX(DxShare)(d, o, s, access, name, out);
    AMD_HOOKED Note(trace->commands, "DX12 share {} {} {:x} {}: {:x}", Name(u64(o)), s != nullptr, access, name != nullptr, u32(r));
    return r;
}
HRESULT STDMETHODCALLTYPE DxFence(ID3D12Device *d, u64 v, D3D12_FENCE_FLAGS f, REFIID id, void **out) {
    const auto r = DX(DxFence)(d, v, f, id, out);
    AMD_HOOKED {
        named.erase(u64(*out));
        Note(trace->commands, "DX12 fence {} {:x}: {:x}", v, u32(f), u32(r));
    }
    return r;
}
HRESULT STDMETHODCALLTYPE DxNewList(ID3D12Device *d, UINT node, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator *a, ID3D12PipelineState *p, REFIID id, void **out) {
    const auto r = DX(DxNewList)(d, node, type, a, p, id, out);
    PatchList(*out);
    AMD_HOOKED {
        named.erase(u64(*out));
        Note(trace->commands, "DX12 list {} {} {}: {:x}", node, u32(type), p != nullptr, u32(r));
    }
    return r;
}
HRESULT STDMETHODCALLTYPE DxClose(ID3D12GraphicsCommandList *l) {
    const auto r = DX(DxClose)(l);
    PatchList(l);
    AMD_HOOKED Note(trace->commands, "DX12 close {}: {:x}", Name(u64(l)), u32(r));
    return r;
}
HRESULT STDMETHODCALLTYPE DxReset(ID3D12GraphicsCommandList *l, ID3D12CommandAllocator *a, ID3D12PipelineState *p) {
    const auto r = DX(DxReset)(l, a, p);
    PatchList(l);
    AMD_HOOKED Note(trace->commands, "DX12 reset {} {} {}: {:x}", Name(u64(l)), Name(u64(a)), p != nullptr, u32(r));
    return r;
}
void STDMETHODCALLTYPE DxCopy(ID3D12GraphicsCommandList *l, const D3D12_TEXTURE_COPY_LOCATION *to, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION *from, const D3D12_BOX *box) {
    { AMD_HOOKED Note(trace->commands, "DX12 copy {} to {} {} {} {} box {}", Text(from), Text(to), x, y, z, box != nullptr); }
    DX(DxCopy)(l, to, x, y, z, from, box);
}
void STDMETHODCALLTYPE DxBarrier(ID3D12GraphicsCommandList *l, UINT n, const D3D12_RESOURCE_BARRIER *b) {
    {
        AMD_HOOKED for (UINT i = 0; i < n; ++i)
            Note(trace->commands, "DX12 barrier {} {:x} {} [{:x}] {:x} to {:x}", u32(b[i].Type), u32(b[i].Flags), Name(u64(b[i].Transition.pResource)), b[i].Transition.Subresource, u32(b[i].Transition.StateBefore),
                 u32(b[i].Transition.StateAfter));
    }
    DX(DxBarrier)(l, n, b);
}
void STDMETHODCALLTYPE DxExecute(ID3D12CommandQueue *q, UINT n, ID3D12CommandList *const *l) {
    { AMD_HOOKED Note(trace->commands, "DX12 execute {} {}", n, Name(u64(l[0]))); }
    DX(DxExecute)(q, n, l);
}
HRESULT STDMETHODCALLTYPE DxSignal(ID3D12CommandQueue *q, ID3D12Fence *f, u64 v) {
    { AMD_HOOKED Note(trace->commands, "DX12 signal {} {}", Name(u64(f)), v); }
    return DX(DxSignal)(q, f, v);
}
HRESULT STDMETHODCALLTYPE DxWait(ID3D12CommandQueue *q, ID3D12Fence *f, u64 v) {
    { AMD_HOOKED Note(trace->commands, "DX12 wait {} {}", Name(u64(f)), v); }
    return DX(DxWait)(q, f, v);
}
// The runtime may give a list another table when its state changes.
void PatchList(void *l) {
    if (!l) return;
    PatchDx(l, 9, &DxClose);
    PatchDx(l, 10, &DxReset);
    PatchDx(l, 16, &DxCopy);
    PatchDx(l, 26, &DxBarrier);
}
u8 adapter_luid[8];
void PatchDirectX() {
    vk::PhysicalDeviceIDProperties id;
    vk::PhysicalDeviceProperties2 all{.pNext = &id};
    instance->GetPhysicalDevice().getProperties2(&all);
    std::memcpy(adapter_luid, id.deviceLUID.data(), 8);
    LUID luid;
    std::memcpy(&luid, adapter_luid, 8);
    IDXGIFactory4 *factory;
    IDXGIAdapter1 *adapter;
    ID3D12Device *device;
    ID3D12CommandQueue *queue;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter))) ||
        FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) {
        std::printf("no DirectX 12 for this GPU\n");
        return;
    }
    const D3D12_COMMAND_QUEUE_DESC q{};
    device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue));
    PatchDx(adapter, 10, &DxDesc);
    PatchDx(device, 8, &DxQueue);
    PatchDx(device, 9, &DxAllocator);
    PatchDx(device, 12, &DxNewList);
    PatchDx(device, 27, &DxResource);
    PatchDx(device, 31, &DxShare);
    PatchDx(device, 36, &DxFence);
    PatchDx(queue, 10, &DxExecute);
    PatchDx(queue, 14, &DxSignal);
    PatchDx(queue, 15, &DxWait);
    // All of it stays until the end: the tables are the runtime's own.
}

// What the card can do in a case: letters take from it. v no fsr4vk, a no shared fences, n no 4.1.1 on DirectX 12,
// r a device without 4.1.2's features, x another vendor, d Radeon RX 9070's number.
struct Card {
    vk::PhysicalDeviceProperties was;
    bool fsr4vk;
    explicit Card(const std::string &less) : was{instance->properties}, fsr4vk{instance->fsr4vk} {
        if (!amd) return;
        const auto has = [&](char c) { return less.find(c) != std::string::npos; };
        vendor = instance->properties.vendorID = has('x') ? 0x10de : AmdVendor;
        if (has('d')) instance->properties.deviceID = 0x7550;
        if (has('v')) instance->fsr4vk = false;
        instance->native_fsr411_async = !has('a');
        instance->native_fsr411 = !has('n') && !has('a');
        instance->native_fsr411_status = has('n') ? 2 : 0;
        instance->fsr412_vulkan_device_ready = !has('r');
    }
    ~Card() { instance->properties = was; instance->fsr4vk = fsr4vk; }
};
