// The original's pipeline cache beside the one of gpu/pipeline_cache.blood, for gpu_tests/pipeline_cache.blood. The draws
// are made of shaders the game had (.local/golden): their code and tables at their places, and registers that say what the
// recompiler was told of them. The driver is replaced by recorders (pipelines.cpp).
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>
#include <fmt/format.h>
#include <windows.h>
#include "video_core/renderer_vulkan/vk_common.h"
#define private public
#define protected public
#include "video_core/renderer_vulkan/vk_instance.h"
#include "pipeline_cache.h"
#undef private
#undef protected
#include "bb_shader_words.h"
#include "bbport_toggles.h"
#include "common/elf_info.h"
#include "core/signals.h"
#include "pipelines_shared.h"
#include "shader_recompiler/backend/spirv/emit_spirv_discard_frag.h"
#include "shader_recompiler/backend/spirv/emit_spirv_quad_rect.h"
#include "video_core/cache_storage.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#define REF extern "C" __declspec(dllexport)
using namespace Vulkan;
using Shader::HwStage;
using Shader::SwStage;
namespace fs = std::filesystem;
namespace Core {
// A friend of ElfInfo, as in files.cpp.
class Emulator { public: static void Serial(const char *s) { auto &e = Common::ElfInfo::Instance(); e.initialized = true; e.game_serial = s; } };
} // namespace Core

void PreparedVertex(PreparedDraw &d, const Shader::Info *info, std::span<const Shader::Gcn::VertexAttribute> attributes) {
    static AmdGpu::Buffer room[2][64];
    static u32 turn;
    auto *to = room[++turn % 2];
    d.vertex = {};
    d.vertex.valid = info != nullptr;
    d.vertex.count = u32(attributes.size());
    d.vertex.buffers = to;
    for (size_t i = 0; info && i < attributes.size(); ++i) to[i] = attributes[i].GetSharp(*info);
}

static PipelineCache &Of(void *p) { return *static_cast<PipelineCache *>(p); }
static const CacheSide original{
    .make = [](const Instance &i, Scheduler &s, AmdGpu::Liverpool *l, u32 shift) -> void * { return new PipelineCache(i, s, l, shift); },
    .drop = [](void *p) { delete &Of(p); },
    .graphics = [](void *p, DrawIndirectParams params, const PreparedDraw *prepared) { return Of(p).GetGraphicsPipeline(params, prepared); },
    .compute = [](void *p) { return Of(p).GetComputePipeline(); },
    .warm_up_motion = [](void *p) { Of(p).WarmUpMotion(); },
    .profile = [](void *p) -> const Shader::Profile & { return Of(p).GetProfile(); },
    .used = [](void *p) { return Of(p).UsedPrepared(); },
    .prepare = [](void *p, AmdGpu::Regs &regs, PreparedDraw &d) {
        static void *of;
        static std::unique_ptr<PrepWorker> worker;
        static std::unique_ptr<PipelineSelection> sel;
        if (of != p) { worker = std::make_unique<PrepWorker>(); sel = std::make_unique<PipelineSelection>(); of = p; }
        worker->stages.clear();
        worker->failed = false;
        sel->regs = &regs;
        sel->worker = worker.get();
        sel->draw_indirect_params = {};
        if (!Of(p).PrepareGraphicsPipeline(*sel)) return false;
        d.key = sel->graphics_key;
        d.num_stages = u32(worker->stages.size());
        for (u32 i = 0; i < d.num_stages; ++i) {
            const auto &s = worker->stages[i];
            d.stages[i] = {.program = s.program, .hash = s.hash, .hw_stage = s.hw_stage, .pgm_base = s.pgm_base, .flat = s.flat->data(), .flat_size = u32(s.flat->size())};
        }
        const auto *vs = sel->infos[u32(SwStage::Vertex)];
        PreparedVertex(d, sel->fetch_shader ? vs : nullptr, sel->fetch_shader ? std::span<const Shader::Gcn::VertexAttribute>{sel->fetch_shader->attributes} : std::span<const Shader::Gcn::VertexAttribute>{});
        return true;
    },
};
static const CacheSide *const sides[2] = {&original, &blood_cache};

// ---- The driver's own cache

static std::string driver_data, driver_given;
static VKAPI_ATTR VkResult VKAPI_CALL NewDriverCache(VkDevice, const VkPipelineCacheCreateInfo *i, const VkAllocationCallbacks *, VkPipelineCache *out) {
    driver_given.assign(static_cast<const char *>(i->pInitialData), i->initialDataSize);
    *out = reinterpret_cast<VkPipelineCache>(0x77);
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL DriverCacheData(VkDevice, VkPipelineCache, size_t *bytes, void *data) {
    if (data) std::memcpy(data, driver_data.data(), driver_data.size());
    *bytes = driver_data.size();
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL NoDriverCache(VkDevice, VkPipelineCache, const VkAllocationCallbacks *) {}
static void *const recorders[] = {(void *)NewDriverCache, (void *)DriverCacheData, (void *)NoDriverCache};
// In the order of gpu_tests/pipeline_cache.blood's PCT_SLOTS.
REF void *ref_pcache_recorder(u32 i) { return recorders[i]; }

static LONG CALLBACK Fault(EXCEPTION_POINTERS *info) { // of a walker; behind pipelines.cpp's
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    void *address = reinterpret_cast<void *>(info->ExceptionRecord->ExceptionInformation[1]);
    return BloodCacheFault(info, address) || Core::Signals::Instance()->DispatchAccessViolation(info, address) ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

// ---- The game's shaders

using Parts = std::map<std::string, std::span<const u32>>;
struct Golden {
    std::string name;
    std::vector<u32> words;
    Parts parts;
    HwStage hw;
    SwStage sw;
    u64 hash, base;
    std::vector<u32> image; // its code, and behind it what is said of it
    std::vector<u32> copy;  // of a geometry stage: the shader that copies its vertices
    alignas(Shader::RuntimeInfo) char runtime[sizeof(Shader::RuntimeInfo)];
    const Shader::RuntimeInfo &Runtime() const { return *reinterpret_cast<const Shader::RuntimeInfo *>(runtime); }
};
struct Auxiliary {
    std::string name;
    std::vector<u32> words;
    Parts parts;
};
static std::deque<Golden> golden;
static std::deque<Auxiliary> auxiliaries;

/// The pages that hold these bytes, in the range this process has reserved for the game.
static void Commit(u64 address, u64 bytes) {
    using Alloc2 = void *(WINAPI *)(HANDLE, void *, SIZE_T, ULONG, ULONG, void *, ULONG);
    static const auto alloc2 = reinterpret_cast<Alloc2>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "VirtualAlloc2"));
    for (u64 page = address & ~0xffffull; page < address + bytes; page += 0x10000) {
        MEMORY_BASIC_INFORMATION info;
        VirtualQuery(reinterpret_cast<void *>(page), &info, sizeof info);
        if (info.State == MEM_COMMIT) continue;
        void *at = reinterpret_cast<void *>(page);
        if (info.State == MEM_RESERVE) {
            VirtualFree(at, 0x10000, MEM_RELEASE | 2 /* MEM_PRESERVE_PLACEHOLDER */);
            at = alloc2(GetCurrentProcess(), at, 0x10000, MEM_RESERVE | MEM_COMMIT | 0x4000 /* MEM_REPLACE_PLACEHOLDER */, PAGE_READWRITE, nullptr, 0);
        } else at = VirtualAlloc(at, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!at) { std::printf("no memory at %llx: error %lu\n", page, GetLastError()); std::fflush(stdout); std::abort(); }
    }
}
static std::vector<u32> Image(std::span<const u32> code, u64 hash) {
    std::vector<u32> image(code.begin(), code.end());
    size_t at = code.size();
    if (code[0] == 0xbeeb03ff) at = std::max(at, size_t(code[1] + 1) * 2);
    AmdGpu::BinaryInfo info{};
    image.resize(at + sizeof info / 4);
    info.signature = AmdGpu::BinaryInfo::signature_ref;
    info.length = u32(code.size() * 4);
    info.shader_hash = hash;
    std::memcpy(&image[at], &info, sizeof info);
    return image;
}
static void Split(const std::vector<u32> &w, Parts &to) {
    for (size_t i = 0, at = 3; i < w[2]; ++i) {
        char name[17]{};
        std::memcpy(name, &w[at], 16);
        to[name] = std::span<const u32>{w}.subspan(at + 5, w[at + 4]);
        at += 5 + w[at + 4];
    }
}
static void ReadRuntime(std::span<const u32> words, HwStage hw, SwStage sw, void *at, std::vector<u32> &copy) {
    auto &r = *static_cast<Shader::RuntimeInfo *>(at);
    r.Initialize(hw, sw);
    BbShader::WordReader reader{words.data(), words.data() + words.size()};
    BbShader::Fields(reader, r, copy);
}
static bool Load(const fs::path &folder) {
    std::vector<fs::path> files;
    std::error_code error;
    for (const auto &e : fs::directory_iterator{folder, error}) if (e.path().extension() == ".shader") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const auto &path : files) {
        std::vector<u32> words(fs::file_size(path) / 4);
        std::ifstream{path, std::ios::binary}.read(reinterpret_cast<char *>(words.data()), std::streamsize(words.size() * 4));
        // Where C++ puts what these two begin with depends on addresses (SHADER.md).
        if (const auto name = path.stem().string(); name == "000000002da7fe60_0" || name == "0000000042f2a521_0") continue;
        Parts parts;
        Split(words, parts);
        if (parts.contains("aux")) {
            auto &a = auxiliaries.emplace_back(path.stem().string(), std::move(words));
            Split(a.words, a.parts);
            continue;
        }
        auto &g = golden.emplace_back();
        g.name = path.stem().string();
        g.words = std::move(words);
        Split(g.words, g.parts);
        const auto meta = g.parts["meta"];
        g.hw = HwStage(meta[0]), g.sw = SwStage(meta[1]);
        g.hash = meta[2] | u64(meta[3]) << 32, g.base = meta[5] | u64(meta[6]) << 32;
        g.image = Image(g.parts["code"], g.hash);
        ReadRuntime(g.parts["runtime"], g.hw, g.sw, g.runtime, g.copy);
        Commit(g.base, g.image.size() * 4);
        // Whatever could be a pointer has something there.
        const auto user = g.parts["userdata"];
        for (size_t i = 0; i + 1 < user.size(); ++i) {
            const u64 at = user[i] | u64(user[i + 1] & 0xffff) << 32;
            if (at >> 32 == 0x10 || at >> 32 == 0x11) Commit(at, 0x1000);
        }
        const auto memory = g.parts["memory"];
        for (size_t i = 0, at = 1; i < memory[0]; ++i) {
            Commit(memory[at] | u64(memory[at + 1]) << 32, memory[at + 2] * 4);
            at += 3 + memory[at + 2];
        }
    }
    return !golden.empty();
}
static std::vector<const Golden *> Stage(HwStage h, SwStage s) {
    std::vector<const Golden *> all;
    for (const auto &g : golden) if (g.hw == h && g.sw == s) all.push_back(&g);
    return all;
}

// ---- Draws

struct Random {
    u64 x;
    u32 operator()() { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return u32(x >> 32); }
    u32 operator()(u32 n) { return (*this)() % n; }
};
struct Draw {
    std::vector<const Golden *> stages;
    u32 seed = 0; // 0: only what the shaders say
    bool Compute() const { return stages[0]->hw == HwStage::Compute; }
};
static AmdGpu::Liverpool *cp;
constexpr u64 CopyShaders = 0x1200000000;

static void SetProgram(auto &program, const Golden &g) {
    program.address = g.base >> 8;
    std::copy_n(g.parts.at("userdata").begin(), 16, program.user_data.begin());
    const auto &props = g.Runtime().props;
    program.settings.num_user_regs = props.num_user_data;
    program.settings.fp_denorm_mode32 = props.fp_denorm_mode32;
    program.settings.fp_denorm_mode64 = props.fp_denorm_mode16_64;
    program.settings.fp_round_mode32 = props.fp_round_mode32;
    program.settings.fp_round_mode64 = props.fp_round_mode16_64;
}
static void SetOutputs(AmdGpu::Regs &r, const std::array<Shader::OutputMap, 3> &outputs, u32 n) {
    using Shader::Output;
    auto &c = r.vs_output_control;
    for (u32 i = 0; i < n; ++i) {
        const auto &o = outputs[i];
        u32 half = 0; // 1, 2: distances
        for (const Output v : o) {
            const u32 clip = u32(v) - u32(Output::ClipDist0), cull = u32(v) - u32(Output::CullDist0);
            if (clip < 8) { half = 1 + clip / 4; c.clip_distance_enable |= 1u << clip; }
            else if (cull < 8) { half = 1 + cull / 4; c.cull_distance_enable |= 1u << cull; }
            else if (v == Output::PointSize) c.use_vtx_point_size = 1;
            else if (v == Output::EdgeFlag) c.use_vtx_edge_flag = 1;
            else if (v == Output::GsCutFlag) c.use_vtx_gs_cut_flag = 1;
            else if (v == Output::KillFlag) c.use_vtx_kill_flag = 1;
            else if (v == Output::RenderTargetIndex) c.use_vtx_render_target_idx = 1;
            else if (v == Output::ViewportIndex) c.use_vtx_viewport_idx = 1;
        }
        if (half == 0) c.vs_out_misc_enable = 1;
        if (half == 1) c.vs_out_ccdist0_enable = 1;
        if (half == 2) c.vs_out_ccdist1_enable = 1;
    }
}
static void SetColors(AmdGpu::Regs &r, const Shader::HwFragmentRuntimeInfo &f) {
    using enum AmdGpu::DataFormat;
    for (u32 i = 0; i < 8; ++i) {
        const auto &c = f.color_buffers[i];
        r.color_export_format.raw |= u32(c.export_format) << (i * 4);
        const auto d = AmdGpu::DataFormat(c.data_format);
        if (d == FormatInvalid || f.motion_vectors && i == Shader::MotionVectors::Output) continue;
        auto &b = r.color_buffers[i];
        b.base_address = 0x1000 + i;
        b.info.format = u32(d == Format10_11_11 ? Format11_11_10 : d == Format2_10_10_10 ? Format10_10_10_2 : d == Format1_5_5_5 ? Format5_5_5_1 : d);
        // The number and the order that give what the shader was told.
        bool found = false;
        for (u32 k = 0; k < 32 && !found; ++k) {
            b.info.number_type = k / 4;
            b.info.comp_swap = AmdGpu::ColorBuffer::SwapMode(k % 4);
            found = b.GetNumberFmt() == c.num_format && b.GetNumberConversion() == c.num_conversion && b.Swizzle() == c.swizzle;
        }
        if (!found) b.info.number_type = 0;
        r.color_target_mask.SetMask(i, 15);
        r.color_shader_mask.SetMask(i, 15);
    }
}
static void Apply(const Draw &d, DrawIndirectParams &params) {
    using Factor = AmdGpu::BlendControl::BlendFactor;
    auto &r = cp->regs;
    std::memset(static_cast<void *>(&r), 0, sizeof r);
    params = {};
    r.primitive_type = AmdGpu::PrimitiveType::TriangleList;
    r.color_control.mode = AmdGpu::ColorControl::OperationMode::Normal;
    r.color_control.rop3 = AmdGpu::ColorControl::LogicOp::Copy;
    for (const Golden *g : d.stages) {
        std::memcpy(reinterpret_cast<void *>(g->base), g->image.data(), g->image.size() * 4);
        const auto memory = g->parts.at("memory");
        for (size_t i = 0, at = 1; i < memory[0]; ++i) {
            std::memcpy(reinterpret_cast<void *>(memory[at] | u64(memory[at + 1]) << 32), &memory[at + 3], memory[at + 2] * 4);
            at += 3 + memory[at + 2];
        }
        const auto &rt = g->Runtime();
        const auto graphics = [&](AmdGpu::ShaderProgram &p) {
            SetProgram(p, *g);
            p.settings.num_vgprs = rt.props.num_allocated_vgprs / 4 - 1;
            p.settings.vgpr_comp_cnt = rt.props.num_input_vgprs;
        };
        switch (g->hw) {
        case HwStage::Fragment: {
            graphics(r.ps_program);
            const auto &f = rt.hw.fs;
            r.ps_input_ena = f.en_flags, r.ps_input_addr = f.addr_flags;
            r.num_interp = f.num_inputs;
            r.barycentric_control.front_face_all_bits = f.front_face_all_bits;
            r.aa_config.msaa_num_samples = u32(std::countr_zero(u32(f.num_samples)));
            r.z_export_format = f.z_export_format;
            r.depth_shader_control.z_export_enable = f.mrtz_mask & 1;
            r.depth_shader_control.stencil_op_val_export_enable = f.mrtz_mask >> 1 & 1;
            r.depth_shader_control.mask_export_enable = f.mrtz_mask >> 2 & 1;
            r.depth_shader_control.coverage_to_mask_enable = f.mrtz_mask >> 3 & 1;
            for (u32 i = 0; i < f.num_inputs; ++i) {
                r.ps_inputs[i].input_offset = f.inputs[i].param_index;
                r.ps_inputs[i].use_default = f.inputs[i].is_default;
                r.ps_inputs[i].flat_shade = f.inputs[i].is_flat;
                r.ps_inputs[i].default_value = f.inputs[i].default_value;
            }
            SetColors(r, f);
            for (u32 i = 0; i < 8; ++i) if (f.color_buffers[i].blend_self_scale) {
                auto &b = r.blend_control[i];
                b.enable = 1;
                b.color_func = AmdGpu::BlendControl::BlendFunc::Max;
                b.color_src_factor = Factor::SrcColor, b.color_dst_factor = Factor::DstColor;
            }
            if (f.dual_source_blending) {
                auto &b = r.blend_control[0];
                b.enable = 1;
                b.color_src_factor = Factor::One, b.color_dst_factor = Factor::Src1Alpha;
            }
            if (f.motion_vectors) { r.depth_buffer.z_info.format = AmdGpu::DepthBuffer::ZFormat::Z32Float; r.depth_buffer.z_read_base = 0x5000; }
        } break;
        case HwStage::Vertex: {
            graphics(r.vs_program);
            const auto &v = rt.hw.vs;
            SetOutputs(r, v.outputs, v.num_outputs);
            r.clipper_control.user_clip_plane_enable = v.user_clip_plane_mask;
            r.clipper_control.clip_disable = v.clip_disable;
        } break;
        case HwStage::Local: graphics(r.ls_program); break;
        case HwStage::Hull: graphics(r.hs_program); break;
        case HwStage::Export: graphics(r.es_program); r.vgt_esgs_ring_itemsize = rt.hw.es.vertex_data_size; break;
        case HwStage::Geometry: {
            graphics(r.gs_program);
            const auto &v = rt.hw.gs;
            SetOutputs(r, v.outputs, v.num_outputs);
            r.vgt_gs_max_vert_out = v.output_vertices;
            r.vgt_gs_instance_cnt.enable = 1, r.vgt_gs_instance_cnt.count = v.num_invocations;
            r.primitive_type = v.in_primitive;
            r.vgt_gs_out_prim_type.outprim_type = v.out_primitive[0];
            r.vgt_esgs_ring_itemsize = v.in_vertex_data_size;
            r.vgt_gs_vert_itemsize[0] = v.out_vertex_data_size;
            r.vgt_gs_mode.mode = v.mode;
            const auto image = Image(g->copy, v.vs_copy_hash);
            Commit(CopyShaders, image.size() * 4);
            std::memcpy(reinterpret_cast<void *>(CopyShaders), image.data(), image.size() * 4);
            r.vs_program.address = CopyShaders >> 8;
            r.stage_enable.raw = AmdGpu::ShaderStageEnable::EsGs;
        } break;
        case HwStage::Compute: {
            auto &c = cp->mapped_queues[0].cs_state;
            std::memset(static_cast<void *>(&c), 0, sizeof c);
            SetProgram(c, *g);
            c.settings.num_vgprs = rt.props.num_allocated_vgprs / 4;
            const auto &w = rt.hw.cs;
            c.settings.lds_dwords = w.shared_memory_size / 512;
            c.num_thread_x.full = u16(w.workgroup_size[0]), c.num_thread_y.full = u16(w.workgroup_size[1]), c.num_thread_z.full = u16(w.workgroup_size[2]);
            c.settings.tgid_enable = w.tgid_enable[0] | w.tgid_enable[1] << 1 | w.tgid_enable[2] << 2;
        } break;
        default: break;
        }
        if (g->sw == SwStage::Vertex) {
            const auto &v = rt.sw.vs;
            r.vgt_instance_step_rate_0 = v.step_rate_0, r.vgt_instance_step_rate_1 = v.step_rate_1;
            params = {v.vertex_sgpr_offset, v.instance_sgpr_offset};
            if (v.tess_emulated_primitive) r.primitive_type = AmdGpu::PrimitiveType::RectList;
        }
        if (g->sw == SwStage::TessellationControl) {
            const auto &t = rt.sw.tcs;
            r.ls_hs_config.hs_input_control_points = t.num_input_control_points, r.ls_hs_config.hs_output_control_points = t.num_threads;
            r.hs_program.settings.oc_lds_en = t.offchip_lds_enable;
            r.primitive_type = AmdGpu::PrimitiveType::PatchPrimitive;
        }
        if (g->sw == SwStage::TessellationEval) {
            const auto &t = rt.sw.tes;
            r.tess_config.type = t.tess_type, r.tess_config.topology = t.tess_topology, r.tess_config.partitioning = t.tess_partitioning;
            r.stage_enable.raw = AmdGpu::ShaderStageEnable::LsHs;
        }
    }
    if (d.seed == 0) return;
    // What a pipeline is made of besides its shaders.
    Random n{d.seed * 0x9e3779b97f4a7c15ull | 1};
    if (n(3)) {
        r.depth_buffer.z_info.format = n(2) ? AmdGpu::DepthBuffer::ZFormat::Z16 : AmdGpu::DepthBuffer::ZFormat::Z32Float;
        r.depth_buffer.z_read_base = n(8) ? 0x5000 : 0;
        r.depth_buffer.z_info.num_samples = n(4) ? 0 : n(3);
    }
    if (n(3) == 0) { r.depth_buffer.stencil_info.format = AmdGpu::DepthBuffer::StencilFormat::Stencil8; r.depth_buffer.stencil_read_base = n(8) ? 0x6000 : 0; }
    r.depth_render_override.disable_viewport_clamp = n(2);
    r.clipper_control.zclip_near_disable = n(4) == 0, r.clipper_control.zclip_far_disable = n(4) == 0;
    r.polygon_control.provoking_vtx_last = AmdGpu::ProvokingVtxLast(n(2));
    r.polygon_control.enable_polygon_mode = n(4) == 0, r.polygon_control.polygon_mode_front = AmdGpu::PolygonMode(n(3));
    if (n(8) == 0) r.color_control.mode = AmdGpu::ColorControl::OperationMode::Disable;
    for (u32 i = 0; i < 8; ++i) {
        auto &b = r.blend_control[i];
        if (b.enable) continue;
        b.color_src_factor = Factor(n(11)), b.color_dst_factor = Factor(n(11));
        b.color_func = AmdGpu::BlendControl::BlendFunc(n(2)), b.enable = n(3) == 0;
        r.color_buffers[i].info.blend_bypass = n(8) == 0;
        r.color_buffers[i].attrib.num_fragments_log2 = n(6) ? 0 : n(3);
        if (n(8) == 0) r.color_target_mask.SetMask(i, n(16));
    }
}
static std::vector<Draw> Draws(bool motion) {
    const auto ps = Stage(HwStage::Fragment, SwStage::Fragment), vs = Stage(HwStage::Vertex, SwStage::Vertex);
    std::vector<Draw> all;
    for (size_t i = 0; i < vs.size(); ++i) all.push_back({{ps[i * 7 % ps.size()], vs[i]}});
    for (size_t i = 0; i < ps.size(); ++i) all.push_back({{ps[i], vs[i * 5 % vs.size()]}});
    if (motion) return all;
    for (size_t i = 0; i < vs.size(); i += 3) all.push_back({{vs[i]}});
    for (const auto *g : Stage(HwStage::Compute, SwStage::Compute)) all.push_back({{g}});
    const auto hs = Stage(HwStage::Hull, SwStage::TessellationControl), tes = Stage(HwStage::Vertex, SwStage::TessellationEval), ls = Stage(HwStage::Local, SwStage::Vertex);
    for (size_t i = 0; i < hs.size() && !tes.empty() && !ls.empty(); ++i) all.push_back({{ps[i * 3], hs[i], tes[i % tes.size()], ls[i % ls.size()]}});
    const auto es = Stage(HwStage::Export, SwStage::Vertex), gs = Stage(HwStage::Geometry, SwStage::Geometry);
    for (size_t i = 0; i < es.size() && i < gs.size(); ++i) all.push_back({{ps[i * 3 + 1], es[i], gs[i]}});
    Random r{12345};
    const u32 plain = u32(all.size());
    for (u32 i = 0; i < 1500; ++i) {
        Draw d = all[r(plain)];
        if (d.Compute()) continue;
        d.seed = i + 1;
        all.push_back(d);
    }
    return all;
}

// ---- Both sides

static PipelinesShared *shared;
static std::string InfoText(const Shader::Info *info) {
    if (!info) return "no stage\n";
    std::vector<u32> words;
    BbShader::WordWriter w{words};
    auto &i = const_cast<Shader::Info &>(*info);
    // Of use to the recompiler alone: Blood does not keep it.
    auto map = std::exchange(i.gs_copy_data.attr_map, {});
    BbShader::Fields(w, i);
    i.gs_copy_data.attr_map = std::move(map);
    std::string text;
    for (size_t i = 0; i < words.size(); ++i) text += fmt::format("{:x}{}", words[i], i % 16 == 15 ? '\n' : ' ');
    text += fmt::format("\nbase {:x} flat", info->pgm_base);
    for (const u32 v : info->flattened_ud_buf) text += fmt::format(" {:x}", v);
    return text + '\n';
}
static std::string KeyText(const GraphicsPipelineKey &key) {
    std::string text = "key";
    u32 words[sizeof key / 4];
    std::memcpy(words, &key, sizeof words);
    for (const u32 v : words) text += fmt::format(" {:x}", v);
    return text + '\n';
}
static std::string FetchText(const Shader::Gcn::FetchShaderData &f) {
    std::string text = fmt::format("fetch {} {} {}", f.size, f.vertex_offset_sgpr, f.instance_offset_sgpr);
    for (const auto &a : f.attributes) {
        u8 b[sizeof a];
        std::memcpy(b, &a, sizeof a);
        for (const u8 v : b) text += fmt::format(" {:x}", v);
    }
    return text + '\n';
}
static std::string Text(const GraphicsPipeline *p) {
    if (!p) return "no pipeline\n";
    std::string text = KeyText(p->key) + fmt::format("handle {:x}\n", u64(static_cast<VkPipeline>(p->Handle())));
    for (const auto *info : p->stages) text += InfoText(info);
    if (p->fetch_shader) text += FetchText(*p->fetch_shader);
    return text;
}
static std::string Text(const ComputePipeline *p) {
    if (!p) return "no pipeline\n";
    std::string text = fmt::format("handle {:x}\n", u64(static_cast<VkPipeline>(p->Handle())));
    for (const auto *info : p->stages) if (info) text += InfoText(info);
    return text;
}
static std::string Text(bool found, const PreparedDraw &d) {
    if (!found) return "nothing\n";
    std::string text = KeyText(d.key);
    for (u32 i = 0; i < d.num_stages; ++i) {
        const auto &s = d.stages[i];
        text += fmt::format("stage {:x} {} {:x} flat", s.hash, u32(s.hw_stage), s.pgm_base);
        for (u32 k = 0; k < s.flat_size; ++k) text += fmt::format(" {:x}", s.flat[k]);
        text += '\n';
    }
    text += fmt::format("vertex {} {}", d.vertex.valid, d.vertex.count);
    for (u32 i = 0; i < d.vertex.count; ++i) { u64 w[2]; std::memcpy(w, &d.vertex.buffers[i], 16); text += fmt::format(" {:x} {:x}", w[0], w[1]); }
    return text + '\n';
}
static void Setting(const std::string &text) { _putenv(text.c_str()); }
static u32 Count(const std::string &text, const char *what) {
    u32 n = 0;
    for (size_t at = 0; (at = text.find(what, at)) != std::string::npos; ++at) ++n;
    return n;
}

struct Both {
    void *cache[2]{};
    u64 handles[2]{0x1000, 0x1000};
    std::string text[2];
    u32 modules = 0, pipelines = 0;

    /// What happens on one side goes to `text`.
    void Run(u32 side, auto &&what) {
        shared->seen.clear();
        shared->next_handle = handles[side];
        what();
        handles[side] = shared->next_handle;
        text[side] = std::move(shared->seen);
        shared->seen.clear();
    }
    void Open(u32 side, const fs::path &folder) {
        Setting("BB_CACHE_DIR=" + folder.string());
        Run(side, [&] { cache[side] = sides[side]->make(PipelinesDevice(), shared->scheduler, cp, 16); });
    }
    void Close(u32 side) {
        sides[side]->drop(cache[side]);
        // C++ forgets what still waits when it closes.
        if (!side) std::this_thread::sleep_for(std::chrono::seconds(2));
        if (side) return BloodCacheFilesClose();
        // C++'s writer counts its files down without the lock (cache_storage.cpp, ProcessIO). About once in ten runs it
        // loses one, waits for a file that never comes, and Close waits for it for ever.
        std::atomic<bool> closed = false;
        std::jthread watch{[&] {
            for (u32 i = 0; i < 300 && !closed; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (closed) return;
            std::printf("STOP: the original's cache writer hangs, a race of its own (see Both::Close): run the test again\n");
            std::fflush(stdout);
            TerminateProcess(GetCurrentProcess(), 3);
        }};
        Storage::DataBase::Instance().Close();
        closed = true;
    }
    void DoOne(u32 side, const Draw &d, DrawIndirectParams params, const PreparedDraw *prepared = nullptr) {
        Run(side, [&] { shared->seen += d.Compute() ? Text(sides[side]->compute(cache[side])) : Text(sides[side]->graphics(cache[side], params, prepared)); });
    }
    /// The same draw on both sides.
    void Do(const std::string &name, const Draw &d) {
        DrawIndirectParams params{};
        Apply(d, params);
        for (u32 side = 0; side < 2; ++side) DoOne(side, d, params);
        shared->same(name, text[1], text[0]);
        modules += Count(text[1], "vkCreateShaderModule");
        pipelines += Count(text[1], "vkCreateGraphicsPipelines") + Count(text[1], "vkCreateComputePipelines");
    }
};
static std::string Name(const char *what, size_t i, const Draw &d) {
    std::string name = fmt::format("{}, draw {} ({}):", what, i, d.seed);
    for (const auto *g : d.stages) name += " " + g->name;
    return name;
}

static std::map<std::string, std::string> Files(const fs::path &folder) {
    std::map<std::string, std::string> all;
    for (const auto &e : fs::directory_iterator{folder / "CUSA00900"}) {
        std::ifstream f{e.path(), std::ios::binary};
        all[e.path().filename().string()] = {std::istreambuf_iterator<char>{f}, {}};
    }
    return all;
}
/// A shader's record without what is of no use: the free places of Info's lists and the gaps between its fields, which C++
/// leaves unset, and the walker's address. Says where what is said of the walker begins, and then the walker.
static size_t Clean(std::string &d) {
    size_t at = 24 + 12 + sizeof(Shader::RuntimeInfo) + 8 + Shader::StageSpecialization::MaxStageResources;
    const auto number = [&](size_t i) { u64 n; std::memcpy(&n, &d.at(i), 8); return size_t(n); };
    const bool fetch = number(at) != 0;
    at += 8;
    if (fetch) at += 6, at += 8 + number(at) * sizeof(Shader::Gcn::VertexAttribute);
    for (const size_t bytes : {sizeof(Shader::VsAttribSpecialization), sizeof(Shader::BufferSpecialization), sizeof(Shader::ImageSpecialization), sizeof(Shader::FMaskSpecialization),
                               sizeof(Shader::SamplerSpecialization)}) at += 8 + number(at) * bytes;
    const size_t info = at;
    const auto list = [&](auto &all, const Shader::Info &i) {
        const size_t first = size_t(reinterpret_cast<const char *>(&all) - reinterpret_cast<const char *>(&i));
        using T = typename std::remove_cvref_t<decltype(all)>::value_type;
        const size_t n = number(info + first + all.static_capacity * sizeof(T));
        std::memset(&d.at(info + first + n * sizeof(T)), 0, (all.static_capacity - n) * sizeof(T));
    };
    alignas(Shader::Info) static char room[sizeof(Shader::Info)];
    const auto &i = *reinterpret_cast<const Shader::Info *>(room);
    list(i.buffers, i), list(i.images, i), list(i.samplers, i), list(i.fmasks, i);
    for (size_t k = 0; k < i.buffers.static_capacity; ++k) std::memset(&d[at + k * sizeof(Shader::BufferResource) + sizeof(AmdGpu::Buffer) / 2 * 3 + 1], 0, 3);
    for (size_t k = 0; k < i.images.static_capacity; ++k) d[at + offsetof(Shader::Info, images) + k * sizeof(Shader::ImageResource) + offsetof(Shader::ImageResource, constant_mip_index) + 1] = 0;
    std::memset(&d[at + offsetof(Shader::Info, pgm_hash) - 4], 0, 4);
    std::memset(&d[at + offsetof(Shader::Info, user_data) - 4], 0, 4);
    at += sizeof(Shader::InfoPersistent);
    at += 8 + number(at) * 4;
    std::memset(&d.at(at), 0, 8);
    std::memset(&d.at(at + offsetof(Shader::PersistentSrtInfo, flattened_bufsize_dw) + 4), 0, 4);
    return at;
}
/// The same for a pipeline's, whose lists of vertex inputs have free places.
static void CleanKey(std::string &d) {
    size_t at = 8 + sizeof(GraphicsPipelineKey);
    for (const size_t bytes : {sizeof(vk::VertexInputAttributeDescription), sizeof(vk::VertexInputBindingDescription), sizeof(vk::VertexInputBindingDivisorDescriptionEXT)}) {
        u64 n;
        std::memcpy(&n, &d.at(at + MaxVertexBufferCount * bytes), 8);
        std::memset(&d.at(at + n * bytes), 0, (MaxVertexBufferCount - n) * bytes);
        at += MaxVertexBufferCount * bytes + 8;
    }
    std::memset(&d.at(at + 4), 0, 4); // behind the multisampling's sType
}
/// The files of both folders.
static void SameFiles(const fs::path &a, const fs::path &b) {
    auto theirs = Files(a), ours = Files(b);
    std::string names[2];
    for (const auto &[n, d] : theirs) names[0] += fmt::format("{} {}\n", n, d.size());
    for (const auto &[n, d] : ours) names[1] += fmt::format("{} {}\n", n, d.size());
    shared->same("files", names[1], names[0]);
    for (auto &[n, d] : theirs) {
        const auto o = ours.find(n);
        if (o == ours.end() || o->second.size() != d.size()) continue;
        if (n.ends_with(".meta")) Clean(d), Clean(o->second);
        if (n.starts_with("g_")) CleanKey(d), CleanKey(o->second);
        // Behind its last field.
        if (n == "profile.bin") for (auto *x : {&d, &o->second}) for (size_t i = offsetof(Shader::Profile, rt_nan_guard) + 1; i < sizeof(Shader::Profile); ++i) (*x)[i] = 0;
        shared->same("file " + n, o->second == d ? "same" : "differs", "same");
    }
    std::printf("  %zu files\n", theirs.size());
}

static bool Begin(const fs::path &folder) {
    static auto once = SharePipelines();
    shared = &once;
    shared->checks = shared->bad = 0;
    if (cp) return !golden.empty();
    AddVectoredExceptionHandler(0, Fault);
    Core::Emulator::Serial("CUSA00900");
    cp = static_cast<AmdGpu::Liverpool *>(calloc(1, sizeof(AmdGpu::Liverpool)));
    auto &d = VULKAN_HPP_DEFAULT_DISPATCHER;
    d.vkCreatePipelineCache = NewDriverCache;
    d.vkGetPipelineCacheData = DriverCacheData;
    d.vkDestroyPipelineCache = NoDriverCache;
    // A cache of this card's driver.
    const auto &p = PipelinesDevice().properties;
    const u32 head[4] = {32, 1, p.vendorID, p.deviceID};
    driver_data.assign(reinterpret_cast<const char *>(head), 16);
    driver_data.append(reinterpret_cast<const char *>(p.pipelineCacheUUID.data()), 16);
    driver_data += "what the driver built";
    Setting("BB_ASYNC_PIPELINES=0");
    Setting("BB_PRELOAD_THREADS=1");
    return Load(folder);
}
static void Motion(bool on, bool storage) {
    Shader::MotionVectors::positions_address = on ? 0x123456000 : 0;
    Shader::MotionVectors::params_address = on ? 0x123457000 : 0;
    Shader::MotionVectors::storage_buffers = storage;
    BloodCacheMotion(storage, Shader::MotionVectors::params_address, Shader::MotionVectors::positions_address);
}

/// Modules that belong to no pipeline of the preload are made in the order of a map, which is each side's own.
static std::string Sorted(const std::string &text) {
    const std::string start = "vkCreateShaderModule\n";
    size_t at = text.rfind("vkCreateGraphicsPipelines");
    at = text.find(start, at == std::string::npos ? 0 : at);
    if (at == std::string::npos) return text;
    std::multiset<std::string> all;
    for (size_t end; at < text.size(); at = end) { end = std::min(text.find(start, at + 1), text.size()); all.insert(text.substr(at, end - at)); }
    std::string sorted = text.substr(0, text.find(start, text.rfind("vkCreateGraphicsPipelines") == std::string::npos ? 0 : text.rfind("vkCreateGraphicsPipelines")));
    for (const auto &one : all) sorted += one;
    return sorted;
}

/// Draws from empty folders and then from full ones, each side with the files the other wrote.
static void Sessions(const fs::path &root, bool motion) {
    fs::remove_all(root);
    const auto draws = Draws(motion);
    for (u32 session = 0; session < (motion ? 4 : 3); ++session) {
        // With motion: twice addresses, then twice storage buffers. Their buffers are there after the first preload.
        Motion(false, false);
        const std::string name = fmt::format("{}session {}", motion ? "motion " : "", session);
        const fs::path folders[2] = {root / (session % 2 ? "blood" : "original"), root / (session % 2 ? "original" : "blood")};
        Both both;
        std::string given[2];
        for (u32 side = 0; side < 2; ++side) { both.Open(side, folders[side]); given[side] = driver_given; }
        shared->same(name + ", preload", both.text[1], both.text[0]);
        const u32 loaded = Count(both.text[1], "Pipelines ");
        for (const auto &g : given) shared->same(name + ", the driver's cache", g, session == 0 ? "" : driver_data);
        if (motion) Motion(true, session >= 2);
        for (u32 side = 0; side < 2; ++side) both.Run(side, [&] { sides[side]->warm_up_motion(both.cache[side]); });
        shared->same(name + ", preload of motion", Sorted(both.text[1]), Sorted(both.text[0]));
        const u32 moving = Count(both.text[1], "Pipelines ");
        for (size_t i = 0; i < draws.size(); ++i) both.Do(Name(name.c_str(), i, draws[i]), draws[i]);
        std::printf("  %s: %u and %u pipelines preloaded; %zu draws made %u shaders and %u pipelines\n", name.c_str(), loaded, moving, draws.size(), both.modules, both.pipelines);
        std::fflush(stdout);
        for (u32 side = 0; side < 2; ++side) both.Close(side);
        SameFiles(folders[0], folders[1]);
    }
    Motion(false, false);
}

/// What a worker prepares ahead of the draw, and what comes of it.
static void Prepared(const fs::path &root) {
    Both both;
    for (u32 side = 0; side < 2; ++side) both.Open(side, root / (side ? "blood" : "original"));
    const auto draws = Draws(false);
    u32 ready = 0, used = 0;
    for (size_t i = 0; i < draws.size(); ++i) {
        const auto &d = draws[i];
        if (d.Compute()) continue;
        const std::string name = Name("prepared", i, d);
        DrawIndirectParams params{};
        // First nothing is known; then all is; then something changed since.
        for (u32 turn = 0; turn < 3; ++turn) {
            Apply(d, params);
            cp->gfx_reg_checksum = i * 4 + 1;
            PreparedDraw prepared[2];
            bool found[2];
            std::string texts[2];
            for (u32 side = 0; side < 2; ++side) {
                found[side] = sides[side]->prepare(both.cache[side], cp->regs, prepared[side]);
                texts[side] = Text(found[side], prepared[side]);
                prepared[side].state = found[side] ? PreparedDraw::Ready : PreparedDraw::Unavailable;
                prepared[side].reg_checksum = cp->gfx_reg_checksum;
            }
            shared->same(name + ", what is prepared", texts[1], texts[0]);
            ready += found[1];
            if (turn == 2) {
                if (i % 3 == 0) ++cp->gfx_reg_checksum;
                else if (i % 3 == 1) { auto &user = cp->regs.ps_program.user_data; user[i % user.size()] ^= 0x10; } // a vertex shader's may point to its fetch shader
                else for (const auto *g : d.stages) if (d.stages.size() < 3) {
                    // Another descriptor behind the same user data.
                    const auto memory = g->parts.at("memory");
                    if (memory[0]) { auto *at = reinterpret_cast<u32 *>(memory[1] | u64(memory[2]) << 32); at[3 % memory[3]] ^= 1 << 12; }
                }
            }
            for (u32 side = 0; side < 2; ++side) {
                both.DoOne(side, d, params, &prepared[side]);
                both.text[side] += sides[side]->used(both.cache[side]) == &prepared[side] ? "used" : "not used";
            }
            shared->same(name + ", with what was prepared", both.text[1], both.text[0]);
            used += both.text[1].ends_with("\nused");
        }
    }
    std::printf("  %u draws prepared, %u used\n", ready, used);
    for (u32 side = 0; side < 2; ++side) both.Close(side);
}

/// The driver takes some pipelines and not others.
static void Refused(const fs::path &root) {
    const auto draws = Draws(false);
    Random r{99};
    for (u32 session = 0; session < 2; ++session) {
        Both both;
        if (session) shared->make_fails = VK_ERROR_OUT_OF_DEVICE_MEMORY;
        for (u32 side = 0; side < 2; ++side) both.Open(side, root / (side ? "blood" : "original"));
        shared->same("refused, preload", both.text[1], both.text[0]);
        for (size_t i = 0; i < draws.size(); i += 3) {
            shared->make_fails = r(3) ? VK_SUCCESS : r(2) ? VK_ERROR_UNKNOWN : VK_ERROR_OUT_OF_DEVICE_MEMORY;
            both.Do(Name("refused", i, draws[i]), draws[i]);
            both.Do(Name("refused, again", i, draws[i]), draws[i]);
        }
        shared->make_fails = VK_SUCCESS;
        for (u32 side = 0; side < 2; ++side) both.Close(side);
        SameFiles(root / "original", root / "blood");
    }
}

static void Auxiliaries() {
    using namespace Shader::Backend::SPIRV;
    u32 n = 0;
    for (const auto &g : golden) {
        const auto check = [&](u32 kind, const std::vector<u32> &theirs) {
            std::vector<u32> ours;
            BloodCacheAuxiliary(kind, g.Runtime(), ours);
            shared->same(fmt::format("auxiliary {} of {}", kind, g.name), ours == theirs ? "same" : "differs", "same");
            ++n;
        };
        if (g.sw == SwStage::Fragment) for (u32 kind = 0; kind < 3; ++kind) check(kind, EmitAuxilaryTessShader(AuxShaderType(kind), g.Runtime().hw.fs));
        else if (g.hw == HwStage::Vertex) check(3, EmitDiscardFragmentShader(g.Runtime().hw.vs.outputs));
    }
    std::printf("  %u auxiliary shaders\n", n);
}

/// Records that are cut short or hold something else: Blood must leave them out and go on. What C++ asserts on is not asked.
static void Damaged(const fs::path &root) {
    const auto all = Draws(false);
    const fs::path whole = root / "whole", folder = root / "damaged";
    const auto play = [&](const fs::path &at) {
        Setting("BB_CACHE_DIR=" + at.string());
        void *cache = blood_cache.make(PipelinesDevice(), shared->scheduler, cp, 16);
        for (size_t i = 0; i < all.size(); i += 47) {
            DrawIndirectParams params{};
            Apply(all[i], params);
            const bool made = all[i].Compute() ? blood_cache.compute(cache) != nullptr : blood_cache.graphics(cache, params, nullptr) != nullptr;
            ++shared->checks;
            if (!made && shared->bad++ < 6) std::printf("  damaged: draw %zu has no pipeline\n", i);
        }
        blood_cache.drop(cache);
        BloodCacheFilesClose();
    };
    shared->quiet = true;
    play(whole);
    auto files = Files(whole);
    Random r{4711};
    constexpr u32 rounds = 80;
    for (u32 round = 0; round < rounds; ++round) {
        fs::remove_all(folder);
        fs::copy(whole, folder, fs::copy_options::recursive);
        for (const auto &[name, data] : files) {
            if (r(4)) continue;
            std::string d = data;
            const bool meta = name.ends_with(".meta");
            // Other numbers in a key end in an assertion of the pipeline's constructor, and the walker is code: as it always was.
            if (!meta || r(3) == 0) d.resize(r(u32(d.size()) + 1));
            else {
                std::string copy = d;
                const u32 end = u32(Clean(copy));
                for (u32 k = 0, n = 1 + r(6); k < n; ++k) {
                    const u32 value = r(3) ? 0xffffffff >> r(32) : r(256);
                    std::memcpy(&d[8 + r((end - 8) / 4) * 4], &value, 4);
                }
            }
            std::ofstream{folder / "CUSA00900" / name, std::ios::binary} << d;
        }
        play(folder);
    }
    shared->quiet = false;
    std::printf("  %u folders with damaged files, %zu files each\n", rounds, files.size());
}

/// Built in the background: a draw goes without until its pipeline is there.
static void Later(const fs::path &root) {
    shared->quiet = true;
    Setting("BB_ASYNC_PIPELINES=1");
    Setting("BB_PRELOAD_THREADS=4");
    const auto draws = Draws(false);
    for (u32 session = 0; session < 4; ++session) {
        Setting("BB_CACHE_DIR=" + (root / "later").string());
        void *cache = blood_cache.make(PipelinesDevice(), shared->scheduler, cp, 16);
        u32 late = 0, never = 0;
        const auto draw = [&](const Draw &d) {
            DrawIndirectParams params{};
            Apply(d, params);
            return d.Compute() ? blood_cache.compute(cache) != nullptr : blood_cache.graphics(cache, params, nullptr) != nullptr;
        };
        // The last session but one closes while they are built.
        const size_t n = session < 2 ? 800 : draws.size();
        for (size_t i = 0; i < n; ++i) late += !draw(draws[i]);
        if (session != 2) {
            for (u32 turn = 0; turn < 200; ++turn) {
                never = 0;
                for (size_t i = 0; i < n; ++i) never += !draw(draws[i]);
                if (!never) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            ++shared->checks;
            shared->bad += never != 0 || (session == 1 && late != 0);
        }
        std::printf("  in the background: %u of %zu draws had to wait, %u for ever\n", late, n, never);
        blood_cache.drop(cache);
        BloodCacheFilesClose();
    }
    Setting("BB_ASYNC_PIPELINES=0");
    Setting("BB_PRELOAD_THREADS=1");
    shared->quiet = false;
}

/// What a draw pays for a pipeline that is known.
/// Fetch shaders that cannot be read, with Blood alone: C++ ends the game there. Such a draw has no pipeline, and one again as
/// soon as its fetch shader is there. A shader that is new then stays left out.
static void Unreadable(const fs::path &root) {
    shared->quiet = true;
    constexpr u64 nowhere = 0x9'5000'0000, apart = 0x10000, most = 256; // the last: bytes of a fetch shader that count here
    const auto draws = Draws(false);
    u32 bad = 0, known = 0;
    for (u32 session = 0; session < 2; ++session) {
        Setting("BB_CACHE_DIR=" + (root / ("unreadable" + std::to_string(session))).string());
        void *cache = blood_cache.make(PipelinesDevice(), shared->scheduler, cp, 16);
        auto &user = cp->regs.vs_program.user_data;
        const auto draw = [&](const Draw &d, bool works, auto &&change) {
            DrawIndirectParams params{};
            Apply(d, params);
            change();
            const auto *p = blood_cache.graphics(cache, params, nullptr);
            ++shared->checks;
            bad += (p != nullptr) != works;
            return p;
        };
        for (u32 n = 0; const auto &d : draws) {
            if (d.Compute() || d.stages.size() != 2 || n == 40) continue;
            u32 at = 0;
            const auto address = [&] { return reinterpret_cast<u8 *>(user[at] | u64(user[at + 1]) << 32); };
            const auto point = [&](u64 to) { user[at] = u32(to), user[at + 1] = u32(to >> 32); };
            const auto spoil = [&] { std::memset(address(), 0xff, 16); };
            const auto *p = draw(d, true, [] {});
            const auto *vs = p ? p->stages[u32(SwStage::Vertex)] : nullptr;
            if (!vs || !vs->has_fetch_shader) continue;
            at = vs->fetch_shader_sgpr_base;
            const u64 later = nowhere + (session * 40 + n++) * apart;
            for (u32 turn = 0; turn < 2; ++turn) {
                draw(d, false, spoil);
                draw(d, false, [&] { point(0); });
                draw(d, false, [&] { point(later); });
            }
            draw(d, true, [&] {
                Commit(later, most);
                std::memcpy(reinterpret_cast<void *>(later), address(), most);
                point(later);
            });
            draw(d, true, [] {});
            ++known;
        }
        blood_cache.drop(cache);
        BloodCacheFilesClose();
    }
    ++shared->checks;
    shared->bad += bad + !known;
    std::printf("  fetch shaders that cannot be read: %u, %u draws wrong\n", known, bad);
    shared->quiet = false;
}

static void Times(const fs::path &root) {
    Both both;
    for (u32 side = 0; side < 2; ++side) both.Open(side, root / (side ? "blood" : "original"));
    shared->quiet = true;
    std::vector<Draw> graphics, compute;
    for (const auto &d : Draws(false)) if (!d.seed) (d.Compute() ? compute : graphics).push_back(d);
    const auto time = [&](u32 side, u32 n, auto &&what) {
        double best = 1e9;
        for (u32 turn = 0; turn < 5; ++turn) {
            const auto start = std::chrono::steady_clock::now();
            for (u32 i = 0; i < n; ++i) what(i);
            best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / n);
        }
        return best;
    };
    double sums[4][2]{};
    u32 counts[4]{};
    for (const auto *list : {&graphics, &compute}) for (size_t i = 0; i < list->size(); i += 5) {
        const auto &d = (*list)[i];
        DrawIndirectParams params{};
        Apply(d, params);
        double now[4][2]{};
        bool has[4]{!d.Compute(), !d.Compute(), !d.Compute(), d.Compute()};
        for (const u32 side : {0u, 1u}) {
            auto *cache = both.cache[side];
            const auto *s = sides[side];
            if (d.Compute()) { now[3][side] = time(side, 2000, [&](u32) { s->compute(cache); }); continue; }
            now[0][side] = time(side, 2000, [&](u32) { s->graphics(cache, params, nullptr); });
            // Two pipelines in turn.
            now[1][side] = time(side, 2000, [&](u32 k) {
                cp->regs.primitive_type = k & 1 ? AmdGpu::PrimitiveType::TriangleStrip : AmdGpu::PrimitiveType::TriangleList;
                s->graphics(cache, params, nullptr);
            });
            cp->regs.primitive_type = AmdGpu::PrimitiveType::TriangleList;
            PreparedDraw p;
            has[2] = has[2] && s->prepare(cache, cp->regs, p);
            p.state = PreparedDraw::Ready;
            p.reg_checksum = cp->gfx_reg_checksum;
            if (has[2]) now[2][side] = time(side, 2000, [&](u32) { s->graphics(cache, params, &p); });
        }
        for (u32 k = 0; k < 4; ++k) if (has[k]) { ++counts[k]; for (u32 side = 0; side < 2; ++side) sums[k][side] += now[k][side]; }
    }
    shared->quiet = false;
    const char *names[] = {"a draw's pipeline, the same again", "two in turn", "prepared", "a dispatch's"};
    for (u32 k = 0; k < 4; ++k) std::printf("  %s: Blood %.0f ns, C++ %.0f ns (%u shaders)\n", names[k], sums[k][1] / counts[k], sums[k][0] / counts[k], counts[k]);
    for (u32 side = 0; side < 2; ++side) both.Close(side);
}

REF u64 ref_pcache_run(u32 what, const char *shaders, u64 *out) {
    out[0] = out[1] = 0;
    if (!Begin(fs::path{shaders} / "shaders")) return 0;
    out[1] = golden.size();
    const fs::path root = fs::absolute("test-pipelines");
    fs::remove_all(root);
    switch (what) {
    case 0: case 1: Sessions(root, what == 1); break;
    case 2: Prepared(root); break;
    case 3: Refused(root); break;
    case 4: Auxiliaries(); break;
    case 5: Damaged(root); break;
    case 6: Later(root); break;
    case 7: Times(root); break;
    case 8: Unreadable(root); break;
    }
    std::fflush(stdout);
    fs::remove_all(root);
    out[0] = shared->checks;
    return shared->bad;
}
