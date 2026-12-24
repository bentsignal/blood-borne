// renderer_vulkan/vk_draw_prep.cpp is gpu/draw_prep.blood now: here are the threads, and the choice of the pipeline.
#include "port_gpu.h"
#include <memory>
#include <string>
#include "bbport_guest_memory.h"
#include "bbport_threads.h"
#include "command_world.h"
#include "common/thread.h"
#include "video_core/renderer_vulkan/vk_draw_prep.h"
#include <xxhash.h>

namespace Vulkan {
BLOOD(u32, gpu_prep_open, (DrawPreparation * prep, const PrepWorld *world))
BLOOD(void, gpu_prep_stop, ())
BLOOD(void, gpu_prep_close, ())
BLOOD(void, gpu_prep_scan, (AmdGpu::Regs * regs))
BLOOD(void, gpu_prep_work, (PrepHand * hand, AmdGpu::Regs *regs))
BLOOD(void, gpu_prep_release, (void *block))
BLOOD(void, gpu_prep_count, (DrawPreparation * prep))

#ifndef PORTED
/// A worker's selection for its registers, which begins with its `PrepHand`; with `old` its end (gpu/pipeline_cache.blood).
BLOOD(PrepHand *, gpu_pcache_worker, (AmdGpu::Regs * regs, PrepHand *old))
BLOOD(u64, gpu_pcache_prepare, (PrepHand * hand))
#endif

namespace {
#ifdef PORTED
// The test's own choice of pipelines (gpu_tests/ref/commands.cpp).
/// A worker: `hand` first, which is what Blood sees of it.
struct Worker {
    PrepHand hand{};
    PipelineCache *cache{};
    PipelineSelection sel{};
    PrepWorker found{};
};

u64 Prepare(PrepHand *hand) {
    auto &w = *reinterpret_cast<Worker *>(hand);
    w.found.stages.clear();
    w.found.failed = false;
    w.sel.draw_indirect_params = {};
    if (!w.cache->PrepareGraphicsPipeline(w.sel)) {
        return ~0ull;
    }
    hand->key = &w.sel.graphics_key;
    hand->stages = w.found.stages.data();
    for (size_t i = 0; i < w.found.stages.size(); ++i) {
        hand->infos[i] = &w.found.infos.at(w.found.stages[i].program);
    }
    const auto *vs = w.sel.infos[static_cast<u32>(Shader::SwStage::Vertex)];
    hand->vertex = w.sel.fetch_shader ? vs : nullptr;
    if (hand->vertex) {
        const auto &attributes = w.sel.fetch_shader->attributes;
        hand->attributes = attributes.data();
        hand->attributes_end = attributes.data() + attributes.size();
    }
    return w.found.stages.size();
}
#else
u64 Prepare(PrepHand *hand) { return gpu_pcache_prepare(hand); }
#endif

/// Puts a shared pointer's counts into the block itself, at 192 (PB_SHARED), and gives the block back when the last
/// pointer is gone.
template <typename T>
struct InBlock {
    using value_type = T;
    void *block;
    explicit InBlock(void *b) : block{b} {}
    template <typename U>
    InBlock(const InBlock<U> &other) : block{other.block} {}
    T *allocate(size_t n) {
        static_assert(sizeof(T) <= 128 && alignof(T) <= 16);
        return reinterpret_cast<T *>(static_cast<u8 *>(block) + 192);
    }
    void deallocate(T *, size_t) { gpu_prep_release(block); }
    template <typename U>
    bool operator==(const InBlock<U> &other) const { return block == other.block; }
};

thread_local bool on_worker_thread = false;
} // namespace

bool DrawPreparation::OnWorkerThread() noexcept { return on_worker_thread; }

DrawPreparation::DrawPreparation(PipelineCache &pipeline_cache_) : pipeline_cache{pipeline_cache_} {
    const PrepWorld world{
        .prepare = Prepare,
        .keep = [](void *prep, void *block) {
            static_cast<DrawPreparation *>(prep)->current = std::shared_ptr<Submission>(
                static_cast<Submission *>(block), [](Submission *) {}, InBlock<Submission>{block});
            return u64{0};
        },
        .drop = [](void *prep) { static_cast<DrawPreparation *>(prep)->current.reset(); return u64{0}; },
        .read = [](void *to, u64 from, u64 bytes) { return u64{BbGuest::Read(to, from, bytes)}; },
        .hash = [](const void *data, u64 bytes) { return u64{XXH3_64bits(data, bytes)}; },
    };
    worker_count = gpu_prep_open(this, &world);
    if (worker_count) {
        scanner = std::jthread([] {
            Common::SetCurrentThreadName("bb:DrawScan");
            BbThreads::MakeBackground();
            gpu_prep_scan(std::make_unique<AmdGpu::Regs>().get());
        });
    }
    for (u32 i = 0; i < worker_count; ++i) {
        workers.emplace_back([this, i] {
            on_worker_thread = true;
            Common::SetCurrentThreadName(("bb:DrawPrep" + std::to_string(i)).c_str());
            BbThreads::MakeBackground();
            const auto regs = std::make_unique<AmdGpu::Regs>();
#ifdef PORTED
            const auto worker = std::make_unique<Worker>();
            worker->cache = &pipeline_cache;
            worker->sel.regs = regs.get();
            worker->sel.worker = &worker->found;
            gpu_prep_work(&worker->hand, regs.get());
#else
            PrepHand *hand = gpu_pcache_worker(regs.get(), nullptr);
            gpu_prep_work(hand, regs.get());
            gpu_pcache_worker(nullptr, hand);
#endif
        });
    }
}

DrawPreparation::~DrawPreparation() {
    gpu_prep_stop();
    workers.clear();
    scanner = {};
    gpu_prep_close();
}

void DrawPreparation::Count(bool was_used) {
    ++(was_used ? used : unused);
    // The clock is read every 1024 draws: per draw it was 8% of the GPU thread.
    if (((used + unused) & 1023) == 0) {
        gpu_prep_count(this);
    }
}
} // namespace Vulkan
