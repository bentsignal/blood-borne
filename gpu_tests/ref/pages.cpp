// The original's page manager with a rasterizer and an address space of the test's: protections go to a second
// block of memory, so that both sides can be asked for them.
#define Rasterizer PagesRasterizer
#define PageManager PagesPageManager
#define AddressSpace PagesAddressSpace
#define DrawPreparation PagesDrawPreparation
#include "video_core/page_manager.cpp"
#define REF extern "C" __declspec(dllexport)

static u64 pages_base, pages_mirror, pages_unmapped, pages_side;
static VideoCore::SignalImpl *pages_impl;
namespace Core {
void PagesAddressSpace::Protect(VAddr at, u64 size, MemoryPermission perms) {
    BbStats::Timer timer{BbStats::t_protect};
    const u64 pages = (size + 4095) / 4096;
    BbStats::protect_calls.fetch_add(1, std::memory_order_relaxed);
    BbStats::protect_pages.fetch_add(pages, std::memory_order_relaxed);
    if (!True(perms & MemoryPermission::Write)) {
        BbStats::protect_revoke_calls.fetch_add(1, std::memory_order_relaxed);
        BbStats::protect_revoke_pages.fetch_add(pages, std::memory_order_relaxed);
    }
    DWORD old;
    VirtualProtect(reinterpret_cast<void *>(at - pages_base + pages_mirror), size,
                   perms == MemoryPermission::None ? PAGE_NOACCESS : perms == MemoryPermission::Read ? PAGE_READONLY : PAGE_READWRITE, &old);
}
} // namespace Core
namespace Vulkan {
bool PagesRasterizer::IsGpuSideThread() const { return pages_side == 1; }
bool PagesDrawPreparation::OnWorkerThread() noexcept { return pages_side == 2; }
bool PagesRasterizer::OnWriteFault(VAddr at, bool) {
    pages_impl->UpdatePageWatchers<false, false>(at, 8);
    return true;
}
bool PagesRasterizer::ReadMemory(VAddr at, u64 size, bool) { return at % 2 == 0 && size == 8; }
bool PagesRasterizer::IsMapped(VAddr at, u64 size) { return size != 0 && at + size <= pages_unmapped; }
} // namespace Vulkan

REF void ref_pages_open(u64 base, u64 mirror, u64 unmapped) {
    pages_base = base; pages_mirror = mirror; pages_unmapped = unmapped;
    pages_impl = new VideoCore::SignalImpl(nullptr);
}
REF u8 *ref_pages_states() { return reinterpret_cast<u8 *>(pages_impl->cached_pages.data()); }
REF void ref_pages_watch(u64 at, u64 size, u32 track) {
    track ? pages_impl->UpdatePageWatchers<true, false>(at, size) : pages_impl->UpdatePageWatchers<false, false>(at, size);
}
REF void ref_pages_region(u64 base, VideoCore::RegionBits *mask, u32 track, u32 read) {
    if (read) track ? pages_impl->UpdatePageWatchersForRegion<true, true>(base, *mask) : pages_impl->UpdatePageWatchersForRegion<false, true>(base, *mask);
    else track ? pages_impl->UpdatePageWatchersForRegion<true, false>(base, *mask) : pages_impl->UpdatePageWatchersForRegion<false, false>(base, *mask);
}
REF u32 ref_pages_fault(void *info, void *at, u32 side) {
    pages_side = side;
    static sigjmp_buf recovery;
    runtime_fault_recover = side == 2 ? &recovery : nullptr;
    const u32 done = VideoCore::SignalImpl::GuestFaultSignalHandler(info, at);
    runtime_fault_recover = nullptr;
    return done;
}
REF void ref_pages_counters(u64 *out) {
    std::atomic<u64> *all[] = {&BbStats::gpu_signal_faults, &BbStats::write_faults, &BbStats::t_write_faults, &BbStats::read_faults,
        &BbStats::t_read_faults, &BbStats::t_protect, &BbStats::protect_calls, &BbStats::protect_pages, &BbStats::protect_revoke_calls, &BbStats::protect_revoke_pages};
    for (auto *c : all) *out++ = c->load();
}
REF u64 ref_pages_context(void *info, u32 what, u64 value) {
    switch (what) {
    case 0: return reinterpret_cast<u64>(Common::GetRip(info));
    case 1: Common::IncrementRip(info, value); return 0;
    case 2: Common::SetGpr(info, Common::Gpr::Rdi, value); return 0;
    case 3: Common::SetGpr(info, Common::Gpr::R10, value); return 0;
    }
    return Common::IsWriteError(info);
}
