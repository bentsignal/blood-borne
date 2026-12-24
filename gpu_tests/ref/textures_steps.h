// The second half of textures.h, after the cache itself: the steps, and what the tests read of the state.
using Desc = TextureCache::ImageDesc;
using Binding = TextureCache::BindingType;
static TextureCache *cache;
static u64 tex_random;
static u32 Below(u32 n) {
    tex_random ^= tex_random << 13; tex_random ^= tex_random >> 7; tex_random ^= tex_random << 17;
    return u32(tex_random >> 32) % n;
}
static bool Once(u32 in) { return Below(in) == 0; }

// The descriptions of before: most new ones are one of them, or like one in all but a little.
static Desc tex_descs[96];
static u32 tex_ids[96];
static TextureCache::ViewMemo tex_memos[96];
static u64 tex_memo_ages[96]; // the registry's state each is of: the rasterizer forgets them with it
static u32 tex_known, tex_stops;

static const struct { vk::Format format; u32 bits; bool block, depth, stencil; } FORMATS[] = {
    {vk::Format::eR8G8B8A8Unorm, 32, false, false, false}, {vk::Format::eR8G8B8A8Srgb, 32, false, false, false},
    {vk::Format::eR32Sfloat, 32, false, false, false},     {vk::Format::eD32Sfloat, 32, false, true, false},
    {vk::Format::eD32SfloatS8Uint, 32, false, true, true}, {vk::Format::eBc1RgbaUnormBlock, 64, true, false, false},
    {vk::Format::eBc1RgbaSrgbBlock, 64, true, false, false}, {vk::Format::eR16G16B16A16Sfloat, 64, false, false, false},
    {vk::Format::eBc3UnormBlock, 128, true, false, false}, {vk::Format::eR32G32B32A32Uint, 128, false, false, false},
    {vk::Format::eR8Unorm, 8, false, false, false},        {vk::Format::eD16Unorm, 16, false, true, false},
    {vk::Format::eR16Unorm, 16, false, false, false},
};
static void SetFormat(ImageInfo &i) {
    const auto &f = FORMATS[Below(std::size(FORMATS))];
    i.pixel_format = f.format; i.num_bits = f.bits; i.props.is_block = f.block; i.props.is_depth = f.depth; i.props.has_stencil = f.stencil;
}
static void SetTiles(ImageInfo &i) {
    // Linear, 1D thin; 2D thin only without blocks, as UpdateSize wants it.
    i.tile_mode = std::array{AmdGpu::TileMode::DisplayLinearAligned, AmdGpu::TileMode(13), AmdGpu::TileMode(14)}[Below(i.props.is_block ? 2 : 3)];
    i.array_mode = AmdGpu::GetArrayMode(i.tile_mode);
    i.props.is_tiled = i.tile_mode != AmdGpu::TileMode::DisplayLinearAligned;
}
static Desc NewDesc() {
    Desc d{};
    auto &i = d.info;
    i = ImageInfo{};
    SetFormat(i);
    i.type = Once(8) ? AmdGpu::ImageType::Color3D : AmdGpu::ImageType::Color2D;
    i.props.is_volume = i.type == AmdGpu::ImageType::Color3D;
    SetTiles(i);
    i.size = {8u << Below(8), 8u << Below(8), i.props.is_volume ? 1u << Below(4) : 1u};
    if (Once(12)) i.size = {1, 1, 1};
    i.pitch = std::max(i.size.width, 8u);
    i.resources = {Once(2) ? 1 : 1 + Below(4), Once(3) ? 1 + Below(4) : 1};
    if (Once(12)) i.num_samples = 4, i.resources.levels = 1;
    i.props.is_pow2 = Once(6);
    i.guest_address = tex_room + (Once(3) ? u64(Below(TEX_ROOM >> 20)) << 20 : Once(2) ? u64(Below(TEX_ROOM >> 16)) << 16 : u64(Below(TEX_ROOM >> 8)) << 8);
    if (Once(300)) i.pixel_format = vk::Format::eUndefined;
    i.UpdateSize();
    return d;
}
// Another one near `d`, as games do it: a level of it, a longer chain, the same bytes in another way.
static void Vary(Desc &d) {
    auto &i = d.info;
    switch (Below(14)) {
    case 0: case 1: { // one level, perhaps one layer
        const u32 m = Below(i.resources.levels);
        const auto mip = i.mips_layout[m];
        const u32 layers = i.resources.layers, layer = Below(layers);
        i.guest_address += mip.offset + u64(mip.size / layers) * layer;
        i.size = {std::max(i.size.width >> m, 1u), std::max(i.size.height >> m, 1u), 1};
        i.pitch = std::max(i.pitch >> m, 1u);
        i.resources = {1, Once(4) ? layers : 1};
        i.type = AmdGpu::ImageType::Color2D; i.props.is_volume = 0;
        break;
    }
    case 2: i.resources.levels = 1 + Below(6); break;
    case 3: i.resources.layers = 1 + Below(6); break;
    case 4: case 5: { // the same size of a pixel or block in another format
        const u32 bits = i.num_bits; const bool block = i.props.is_block;
        for (int n = 0; n < 40; ++n) { SetFormat(i); if (i.num_bits == bits && (i.props.is_block == block || Once(4))) break; }
        break;
    }
    case 6: SetFormat(i); break;
    case 7: SetTiles(i); break;
    case 8: i.props.is_pow2 ^= 1; break;
    case 9: i.type = i.type == AmdGpu::ImageType::Color3D ? AmdGpu::ImageType::Color2D : AmdGpu::ImageType::Color3D; i.props.is_volume = i.type == AmdGpu::ImageType::Color3D; break;
    case 10: { // blocks of a compressed one as pixels, or the other way
        if (i.props.is_block) { i.size.width = std::max(i.size.width / 4, 1u); i.size.height = std::max(i.size.height / 4, 1u); i.pitch = std::max(i.pitch / 4, 1u); }
        else { i.size.width *= 4; i.size.height *= 4; i.pitch *= 4; }
        const bool block = !i.props.is_block; const u32 bits = i.num_bits;
        for (int n = 0; n < 60; ++n) { SetFormat(i); if (i.props.is_block == block && i.num_bits == bits) break; }
        break;
    }
    case 11: i.guest_address += u64(1 + Below(8)) * (Once(2) ? 4096 : 256); break;
    case 12: i.size.height = std::max(i.size.height * (1 + Below(3)) / 2, 1u); break;
    case 13: i.guest_address = std::max(i.guest_address - u64(Below(4)) * 65536, tex_room); break;
    }
    if (i.props.is_block && AmdGpu::IsMacroTiled(i.array_mode)) SetTiles(i);
    i.UpdateSize();
}
static void Finish(Desc &d) {
    auto &i = d.info;
    while (i.guest_size > (3u << 20) || i.guest_address + i.guest_size > tex_room + TEX_ROOM) {
        if (i.guest_size > (3u << 20)) { i.size.height = std::max(i.size.height / 2, 1u); i.size.depth = std::max(i.size.depth / 2, 1u); i.pitch = std::max(i.pitch / 2, 1u); i.size.width = std::max(i.size.width / 2, 1u); i.resources.layers = std::max(i.resources.layers / 2, 1u); }
        else i.guest_address = std::max(tex_room + TEX_ROOM - i.guest_size, tex_room) & ~0xffull;
        i.UpdateSize();
    }
    i.meta_info = {};
    if (Once(3)) i.meta_info.cmask_addr = 0x100 * (1 + Below(20));
    if (Once(5)) i.meta_info.fmask_addr = 0x100 * (1 + Below(20));
    if (Once(3)) i.meta_info.htile_addr = 0x100 * (1 + Below(20));
    i.stencil_addr = i.props.has_stencil && Once(2) ? tex_room + (u64(Below(TEX_ROOM >> 16)) << 16) : 0;
    i.stencil_size = i.stencil_addr ? 1 + Below(70000) : 0;
    auto &v = d.view_info;
    v = ImageViewInfo{};
    v.type = i.type; v.format = i.pixel_format;
    v.range.base = {Once(5) ? Below(4) : 0, Once(5) ? Below(4) : 0};
    v.range.extent = {Once(3) ? i.resources.levels : 1, Once(3) ? i.resources.layers : 1};
    v.min_lod = Once(9);
    if (Once(9)) v.mapping.r = vk::ComponentSwizzle::eOne;
    d.type = Binding(i.props.is_depth ? (Once(2) ? 0 : Once(8) ? 1 : 3) : std::array{0, 0, 1, 2, 4}[Below(5)]);
    v.is_storage = d.type == Binding::Storage;
}
static u32 Known() { return Below(std::min<u32>(tex_known, 96)); }

static void RunPending(u64 done) {
    auto &s = *reinterpret_cast<Vulkan::Scheduler *>(fake->scheduler);
    while (!s.pending_ops.empty() && s.pending_ops.front().gpu_tick <= done) {
        auto op = std::move(s.pending_ops.front().callback);
        s.pending_ops.pop();
        op();
    }
}
static u64 &Tick() { return reinterpret_cast<u64 &>(reinterpret_cast<Vulkan::Scheduler *>(fake->scheduler)->work_semaphore.current_tick); }

static void Begin() {
    fake = new (std::align_val_t{64}) Fake;
    std::memset(fake, 0, sizeof(*fake));
    auto &scheduler = *reinterpret_cast<Vulkan::Scheduler *>(fake->scheduler);
    new (&scheduler.pending_ops) decltype(scheduler.pending_ops);
    new (&scheduler.pending_ops_mutex) decltype(scheduler.pending_ops_mutex);
    Tick() = 1;
    auto &instance = *reinterpret_cast<Vulkan::Instance *>(fake->instance);
    instance.supports_memory_budget = !Once(5);
    instance.total_memory_budget = std::array<u64, 6>{700, 3000, 5000, 7900, 9000, 16000}[Below(6)] << 20;
    instance.properties.deviceType = Once(4) ? vk::PhysicalDeviceType::eIntegratedGpu : vk::PhysicalDeviceType::eDiscreteGpu;
    instance.properties.limits.maxSamplerAllocationCount = std::array{40, 200, 4000}[Below(3)];
    auto &buffers = *reinterpret_cast<BufferCache *>(fake->buffers);
    buffers.arena_backed = u64(900) << 20; buffers.reserve_size = u64(512) << 20; buffers.reserve_used = Once(2) ? 0 : u64(100) << 20;
    tex_usage = u64(500) << 20; tex_budget_now = u64(6000) << 20; tex_front = Once(2); tex_no_memory = 0;
    runtime_disabled_optimizations = Once(4) ? BbToggle::FindImageCache : Once(4) ? BbToggle::UpdateImageFastPath : Once(4) ? BbToggle::TextureViewMemo : Once(4) ? BbToggle::GcRelievable : 0;
    for (auto &m : tex_memos) m = {};
    tex_known = 0;
    const bool read_back = Once(4);
    cache = new TextureCache(instance, scheduler, *reinterpret_cast<Vulkan::Runtime *>(fake->runtime), nullptr, buffers, *reinterpret_cast<PageManager *>(fake->tracker));
    const_cast<bool &>(cache->readback_linear_images) = read_back;
    Say("marks {} {} {} {} {} {}", cache->trigger_gc_memory, cache->pressure_gc_memory, cache->critical_gc_memory, cache->trigger_gc_samplers, cache->pressure_gc_samplers, cache->critical_gc_samplers);
}
static void End() {
    RunPending(~0ull);
    const size_t start = tex_lines.size();
    delete cache;
    cache = nullptr;
    // The samplers go in the order of a hash map, or of their last use.
    std::vector<std::string> gone;
    std::string line;
    for (std::istringstream text{tex_lines.substr(start)}; std::getline(text, line);) gone.push_back(line + "\n");
    std::ranges::sort(gone);
    tex_lines.resize(start);
    for (const auto &one : gone) tex_lines += one;
    Say("end {} images", tex_uid);
}

static void Bind(u32 k) {
    auto &d = tex_descs[k];
    const ImageId id{tex_ids[k]};
    if (!cache->slot_images.is_allocated(id) || False(cache->slot_images[id].flags & ImageFlagBits::Registered)) return;
    auto &image = cache->slot_images[id];
    if (!image.backing) return;
    if (Once(9)) image.usage.texture = 1;
    if (Once(40)) image.usage.vo_surface = 1;
    if (Once(40)) image.scene_proxy = !image.scene_proxy;
    if (Once(9)) image.binding.is_bound ^= 1;
    if (Once(20)) image.binding.is_target ^= 1;
    if (Once(30)) image.backing->subresource_states.resize(Below(2));
    if (tex_memo_ages[k] != cache->RegistryGeneration()) { tex_memos[k] = {}; tex_memo_ages[k] = cache->RegistryGeneration(); }
    ImageView *view = nullptr;
    if (d.type == Binding::RenderTarget) view = &cache->FindRenderTarget(id, d);
    else if (d.type == Binding::DepthTarget) view = &cache->FindDepthTarget(id, d);
    else if (Once(2)) view = &cache->FindTexture(id, d, &tex_memos[k], !Once(5));
    else view = &cache->FindTexture(id, d);
    Say("view {} of {}, last {}, memo {} {}", view - &cache->slot_image_views[ImageViewId{0}], id.index, image.backing->last_view, tex_memos[k].image_id.index, tex_memos[k].view_id.index);
    if (Once(12)) cache->GetAssociatedDepth(image);
}

static size_t tex_reading = ~size_t{0}; // where the lines of images read back begin

static void Step() {
    const u32 what = Below(100);
    if (what < 45 || !tex_known) {
        u32 k = tex_known % 96;
        bool again = false;
        if (tex_known && Once(2)) k = Known(), again = Once(2); // again as it was, or changed
        if (!again) {
            Desc d = tex_known && !Once(3) ? tex_descs[Known()] : NewDesc();
            if (d.info.mips_layout[0].size) Vary(d);
            Finish(d);
            if (k == tex_known % 96) ++tex_known;
            tex_descs[k] = d;
            tex_memos[k] = {};
        }
        auto &d = tex_descs[k];
        if (Once(150)) tex_no_memory = 1 + Below(4);
        const ImageId id = cache->FindImage(d, Once(6));
        tex_ids[k] = id.index;
        Say("find {:x} {} {} {}x{}x{} {}/{} -> {} level {} layer {} {} {}", d.info.guest_address, d.info.guest_size, vk::to_string(d.info.pixel_format), d.info.size.width, d.info.size.height,
            d.info.size.depth, d.info.resources.levels, d.info.resources.layers, id.index, d.view_info.range.base.level, d.view_info.range.base.layer, d.view_info.range.extent.levels, d.view_info.range.extent.layers);
        Bind(k);
        tex_no_memory = 0;
    } else if (what < 60) {
        Bind(Known());
    } else if (what < 72) {
        // The game writes: into an image, beside one, anywhere.
        const auto &i = tex_descs[Known()].info;
        u64 at = Once(3) ? tex_room + Below(TEX_ROOM - 4096) : Once(2) ? i.guest_address + Below(i.guest_size) : i.guest_address + i.guest_size + Below(4096);
        if (Once(4)) at = std::max(i.guest_address - Below(4096), tex_room);
        at = std::min(at, tex_room + TEX_ROOM - 8);
        const u64 size = Once(8) ? 1 + Below(1 << 20) : 1 + Below(8);
        Say("write {:x} {}", at, size);
        cache->InvalidateMemory(at, size);
    } else if (what < 75) {
        const auto &i = tex_descs[Known()].info;
        cache->InvalidateMemoryFromGPU(i.guest_address + (Once(4) ? 256 : 0), 1 + Below(i.guest_size * 2));
    } else if (what < 77) {
        const u64 at = tex_room + Below(TEX_ROOM), size = Once(4) ? Below(3 << 20) + 1 : Below(1 << 17) + 1;
        Say("unmap {:x} {}", at, size);
        cache->UnmapMemory(at, size);
    } else if (what < 82) {
        const auto &i = tex_descs[Known()].info;
        Say("range -> {}", cache->FindImageFromRange(i.guest_address, Once(2) ? i.guest_size : 1 + Below(1 << 20), !Once(2)).index);
    } else if (what < 86) {
        AmdGpu::Sampler s{};
        std::memset(&s, 0, sizeof(s));
        s.raw0 = Below(Once(6) ? 4000 : 60);
        const float bias = Once(3) ? -0.5f * Below(4) : 0.0f;
        const auto handle = cache->GetSampler(s, std::bit_cast<AmdGpu::BorderColorBuffer>(u64(0x1234)), Once(4), bias);
        Say("sampler {}", reinterpret_cast<u64>(VkSampler(handle)) / 16);
    } else if (what < 88) {
        // C++ goes through them in the order of a hash set, Blood in the order they came: their lines in one order.
        // Where one of them ends the game, how many went before it depends on that order.
        const size_t start = tex_reading = tex_lines.size();
        cache->ProcessDownloadImages();
        std::vector<std::string> images;
        std::string line;
        for (std::istringstream text{tex_lines.substr(start)}; std::getline(text, line);)
            if (line.starts_with("staging") || images.empty()) images.push_back(line + "\n"); else images.back() += line + "\n";
        tex_reading = ~size_t{0};
        std::ranges::sort(images);
        tex_lines.resize(start);
        for (const auto &image : images) tex_lines += image;
    } else if (what < 89) {
        Say("reclaimed {}", cache->ReclaimMemory(u64(1 + Below(8)) << 20));
    } else if (what < 90) {
        const ImageId id{tex_ids[Known()]};
        if (cache->slot_images.is_allocated(id) && True(cache->slot_images[id].flags & ImageFlagBits::Registered)) cache->GetImage(id), cache->TryGetImage(id, 0);
    } else {
        // The end of a submission.
        Tick() += 1 + Below(3);
        if (Once(30)) Tick() += 100;
        RunPending(Tick() - 2);
        tex_time += Once(15) ? u64(Below(90)) * 1'000'000'000 : Below(400'000'000);
        if (Once(6)) tex_usage = u64(Below(9000)) << 20;
        if (Once(20)) tex_budget_now = u64(Below(12000)) << 20;
        cache->RunGarbageCollector();
    }
}

// ---- for the tests ----

REF void SIDE(begin)(u64 seed, u64 room) {
    tex_random = seed * 0x9e3779b97f4a7c15ull | 1; tex_room = room; tex_lines.clear();
    tex_time = 5'000'000'000'000 + seed * 100'000'000'000'000; tex_uid = tex_sampler_handles = 0;
    Begin();
}
// 1 where an assertion ended it; then there is no cache any more.
[[gnu::noinline]] static u32 StepOrStop(u64 seed) {
    tex_random = seed | 1;
    if (__builtin_setjmp(tex_way_out)) {
        if (tex_reading != ~size_t{0}) tex_lines.resize(tex_reading);
        tex_reading = ~size_t{0};
        tex_lines += "stopped\n";
        ++tex_stops;
        cache = nullptr;
        return 1;
    }
    Step();
    return 0;
}
// The way out leaves xmm6 to xmm15 as the functions it skipped had them; the caller's have to come back. A step that
// returns must have kept them itself.
#define TEX_XMM "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15"
#define TEX_KEEP(at) asm volatile("movups %%xmm6, (%0)\n movups %%xmm7, 16(%0)\n movups %%xmm8, 32(%0)\n movups %%xmm9, 48(%0)\n movups %%xmm10, 64(%0)\n" \
    "movups %%xmm11, 80(%0)\n movups %%xmm12, 96(%0)\n movups %%xmm13, 112(%0)\n movups %%xmm14, 128(%0)\n movups %%xmm15, 144(%0)" : : "r"(at) : "memory")
REF u32 SIDE(step)(u64 seed) {
    char before[160], after[160];
    TEX_KEEP(before);
    const u32 stopped = StepOrStop(seed);
    TEX_KEEP(after);
    asm volatile("" : : : TEX_XMM);
    if (!stopped && std::memcmp(before, after, sizeof(before))) Say("{} changed the caller's registers", __func__);
    return stopped;
}
REF void SIDE(finish)() { if (cache) End(); }
REF const char *SIDE(lines)(u64 *n) {
    // Uploads of the same size come in the order of a hash map in C++'s log: a block of them in one order. At most
    // eight are logged, and which of the smallest size among them is open too.
    if (tex_lines.contains("Refresh: ")) {
        std::vector<std::string> lines, block;
        std::string line;
        const auto size = [](const std::string &l) { return l.substr(l.find(" uploads, "), 18); };
        const auto done = [&] {
            if (block.size() == 8) { const auto least = size(block.back()); std::erase_if(block, [&](const auto &l) { return size(l) == least; }); }
            std::ranges::sort(block);
            lines.insert(lines.end(), block.begin(), block.end());
            block.clear();
        };
        for (std::istringstream text{tex_lines}; std::getline(text, line);) {
            if (line.contains("Refresh: ")) { block.push_back(line + "\n"); continue; }
            done();
            lines.push_back(line + "\n");
        }
        done();
        tex_lines.clear();
        for (const auto &one : lines) tex_lines += one;
    }
    *n = tex_lines.size(); return tex_lines.data(); }
REF void SIDE(clear)() { tex_lines.clear(); }

// All of the state the cache keeps in its object, as lines.
REF void SIDE(state)() {
    auto &c = *cache;
    Say("used {} evictions {} {} {} kept {} {} images {} {} second {} samplers {} tick {} generation {} metas {} stats {} {} {}", c.total_used_memory, c.gc_evictions, c.gc_downloads,
        c.gc_dropped, c.gc_kept, c.gc_kept_bytes, c.image_count, c.image_bytes, c.gc_second, c.total_used_samplers, c.gc_tick, c.registry_generation.load(), METAS(c),
        BbStats::images_registered.load(), BbStats::image_upload_bytes.load(), BbStats::fault_tex_skips.load());
    for (u32 n = 0; n < c.slot_images.values_capacity; ++n) {
        if (!c.slot_images.is_allocated(ImageId{n})) continue;
        const auto &i = c.slot_images[ImageId{n}];
        Say("{}: uid {} flags {:x} binding {:x} usage {:x} track {:x} {:x} tick {} {} depth {} {} hash {:x} {:x} {} {} clear {} last view {}", n, i.image_uid, u32(i.flags), std::bit_cast<u32>(i.binding),
            std::bit_cast<u32>(i.usage), i.track_addr, i.track_addr_end, i.lru_touched_tick, i.tick_accessed_last, i.depth_id.index, i.depth_uid, i.hash,
            XXH3_64bits(i.mip_hashes.data(), i.mip_hashes.size() * 8), i.info.guest_size, i.info.resources.layers, i.info.meta_info.htile_clear_mask, i.backing ? i.backing->last_view : 0);
    }
    for (const auto &found : c.find_image_cache)
        if (found.address) Say("found {:x} {} {} {} {} {}", found.address, found.size, found.generation, found.image_id.index, found.view_mip, found.view_slice);
}
REF u64 SIDE(object)() { return reinterpret_cast<u64>(cache); }

// For the measurements: a cache with `n` textures, each looked up and bound `times` times. What: 0 FindTexture with
// a memo, 1 without, 2 FindImage, 3 GetSampler, 4 InvalidateMemory where no image is, 5 UpdateImage, 6 GetImage, 7 FindImage
// remembered, 8 FindImage with the whole search.
REF void SIDE(prepare)(u32 n) {
    for (u32 k = 0; k < n; ++k) {
        auto &d = tex_descs[k];
        d = Desc{};
        d.info = ImageInfo{};
        d.info.pixel_format = vk::Format::eR8G8B8A8Unorm; d.info.num_bits = 32; d.info.type = AmdGpu::ImageType::Color2D;
        d.info.size = {64, 64, 1}; d.info.pitch = 64; d.info.guest_address = tex_room + k * 0x10000;
        d.info.UpdateSize();
        d.view_info = ImageViewInfo{};
        tex_ids[k] = cache->FindImage(d).index;
        cache->FindTexture(ImageId{tex_ids[k]}, d, &tex_memos[k]);
    }
}
REF u64 SIDE(repeat)(u32 what, u32 n, u32 times) {
    u64 sum = 0;
    AmdGpu::Sampler s[8]{};
    for (u32 i = 0; i < 8; ++i) s[i].raw0 = i * 77;
    for (u32 t = 0; t < times; ++t)
        for (u32 k = 0; k < n; ++k) {
            const ImageId id{tex_ids[k]};
            switch (what) {
            case 0: sum += u64(&cache->FindTexture(id, tex_descs[k], &tex_memos[k])); break;
            case 1: sum += u64(&cache->FindTexture(id, tex_descs[k])); break;
            case 2: sum += cache->FindImage(tex_descs[k]).index; break;
            case 3: sum += u64(VkSampler(cache->GetSampler(s[k % 8], {}, false, 0.0f))); break;
            case 4: cache->InvalidateMemory(tex_room + TEX_ROOM + (k << 20), 8); break;
            case 5: cache->UpdateImage(id); break;
            case 6: sum += u64(&cache->GetImage(id)); break;
            case 7: sum += cache->FindImage(tex_descs[t & 1]).index; break;
            case 8: // the whole search
                runtime_disabled_optimizations = BbToggle::FindImageCache;
                sum += cache->FindImage(tex_descs[k]).index;
                break;
            }
        }
    runtime_disabled_optimizations = 0;
    return sum;
}
