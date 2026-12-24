// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: the shader recompiler's inputs and outputs as 32-bit words, field by field. The golden
// files and the calls to the recompiler in Blood (shader/words.blood)
// use the same order. Each `Fields` both writes and reads: 64-bit fields are two words, low first,
// everything else is one.
#pragma once

#include <cstring>
#include <type_traits>
#include <vector>
#include "shader_recompiler/backend/bindings.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/runtime_info.h"

namespace BbShader {

struct WordWriter {
    static constexpr bool reading = false;
    std::vector<u32>& out;

    template <typename T>
    void operator()(const T& value) {
        static_assert(std::is_trivially_copyable_v<T> && sizeof(T) <= 8);
        if constexpr (sizeof(T) == 8) {
            u64 bits;
            std::memcpy(&bits, &value, 8);
            out.push_back(u32(bits));
            out.push_back(u32(bits >> 32));
        } else if constexpr (std::is_signed_v<T> && std::is_integral_v<T>) {
            out.push_back(u32(s32(value)));
        } else {
            u32 bits{};
            std::memcpy(&bits, &value, sizeof(T));
            out.push_back(bits);
        }
    }
};

struct WordReader {
    static constexpr bool reading = true;
    const u32* at;
    const u32* end;
    bool failed{};

    u32 Next() {
        if (at == end) {
            failed = true;
            return 0;
        }
        return *at++;
    }

    template <typename T>
    void operator()(T& value) {
        if constexpr (sizeof(T) == 8) {
            const u64 low = Next();
            const u64 bits = low | u64(Next()) << 32;
            std::memcpy(&value, &bits, 8);
        } else {
            const u32 bits = Next();
            std::memcpy(&value, &bits, sizeof(T));
        }
    }
};

/// A bit-field: goes through a copy.
#define BB_BITS(a, field)                                                                          \
    do {                                                                                           \
        u32 bits_ = static_cast<u32>(field);                                                       \
        a(bits_);                                                                                  \
        field = static_cast<std::remove_cvref_t<decltype(field)>>(bits_);                          \
    } while (0)

void Fields(auto& a, Shader::Profile& p) {
    a(p.max_viewport_width), a(p.max_viewport_height), a(p.max_shared_memory_size);
    a(p.supported_spirv), a(p.subgroup_size), a(p.sparse_page_shift);
    a(p.support_int8), a(p.support_int16), a(p.support_int64);
    a(p.support_float16), a(p.support_float64);
    a(p.supports_denorm_behavior_independence), a(p.supports_rounding_mode_independence);
    a(p.support_fp16_denorm_preserve), a(p.support_fp16_denorm_flush);
    a(p.support_fp16_round_to_zero);
    a(p.support_fp32_denorm_preserve), a(p.support_fp32_denorm_flush);
    a(p.support_fp32_round_to_zero);
    a(p.support_fp64_denorm_preserve), a(p.support_fp64_denorm_flush);
    a(p.support_fp64_round_to_zero);
    a(p.support_fp16_signed_zero_inf_nan_preserve);
    a(p.support_fp32_signed_zero_inf_nan_preserve);
    a(p.support_fp64_signed_zero_inf_nan_preserve);
    a(p.supports_image_load_store_lod), a(p.supports_native_cube_calc);
    a(p.supports_trinary_minmax), a(p.supports_buffer_fp32_atomic_min_max);
    a(p.supports_image_fp32_atomic_min_max), a(p.supports_buffer_int64_atomics);
    a(p.supports_shared_int64_atomics), a(p.supports_workgroup_explicit_memory_layout);
    a(p.supports_amd_shader_explicit_vertex_parameter), a(p.supports_fragment_shader_barycentric);
    a(p.supports_shader_subgroup_clock), a(p.has_broken_spirv_clamp);
    a(p.lower_left_origin_mode), a(p.needs_manual_interpolation);
    a(p.needs_integer_interpolation_fix), a(p.needs_lds_barriers), a(p.needs_buffer_offsets);
    a(p.needs_unorm_fixup), a(p.needs_clip_distance_emulation);
    a(p.supports_shader_stencil_export), a(p.gcn_float_rules), a(p.rt_nan_guard);
}

void Fields(auto& a, AmdGpu::CompMapping& m) {
    for (auto& c : m.array) {
        a(c);
    }
}

void Fields(auto& a, std::array<Shader::OutputMap, 3>& outputs) {
    for (auto& map : outputs) {
        for (auto& output : map) {
            a(output);
        }
    }
}

/// The copy shader of a geometry stage is kept outside (`vs_copy`).
void Fields(auto& a, Shader::RuntimeInfo& r, std::vector<u32>& vs_copy) {
    using namespace Shader;
    a(r.sw_stage), a(r.hw_stage);
    a(r.props.fp_denorm_mode32), a(r.props.fp_denorm_mode16_64);
    a(r.props.fp_round_mode32), a(r.props.fp_round_mode16_64);
    a(r.props.num_user_data), a(r.props.num_input_vgprs), a(r.props.num_allocated_vgprs);
    switch (r.sw_stage) {
    case SwStage::Vertex: {
        auto& vs = r.sw.vs;
        a(vs.step_rate_0), a(vs.step_rate_1), a(vs.vertex_sgpr_offset);
        a(vs.instance_sgpr_offset), a(vs.tess_emulated_primitive);
        break;
    }
    case SwStage::TessellationControl: {
        auto& tcs = r.sw.tcs;
        a(tcs.hs_output_cp_stride), a(tcs.num_input_control_points), a(tcs.num_threads);
        a(tcs.tess_type), a(tcs.offchip_lds_enable), a(tcs.ls_stride), a(tcs.hs_output_base);
        break;
    }
    case SwStage::TessellationEval: {
        auto& tes = r.sw.tes;
        a(tes.hs_output_cp_stride), a(tes.tess_type), a(tes.tess_topology);
        a(tes.tess_partitioning);
        break;
    }
    default:
        break;
    }
    switch (r.hw_stage) {
    case HwStage::Local:
        a(r.hw.ls.ls_stride);
        break;
    case HwStage::Export:
        a(r.hw.es.vertex_data_size);
        break;
    case HwStage::Vertex: {
        auto& vs = r.hw.vs;
        a(vs.num_outputs);
        Fields(a, vs.outputs);
        a(vs.emulate_depth_negative_one_to_one), a(vs.clip_disable), a(vs.user_clip_plane_mask);
        a(vs.motion_vectors);
        break;
    }
    case HwStage::Geometry: {
        auto& gs = r.hw.gs;
        a(gs.num_outputs);
        Fields(a, gs.outputs);
        a(gs.num_invocations), a(gs.output_vertices), a(gs.in_vertex_data_size);
        a(gs.out_vertex_data_size), a(gs.in_primitive);
        for (auto& type : gs.out_primitive) {
            a(type);
        }
        a(gs.mode), a(gs.vs_copy_hash);
        u32 size = u32(vs_copy.size());
        a(size);
        if constexpr (std::remove_cvref_t<decltype(a)>::reading) {
            vs_copy.resize(std::min<size_t>(size, a.end - a.at));
        }
        for (auto& word : vs_copy) {
            a(word);
        }
        break;
    }
    case HwStage::Fragment: {
        auto& fs = r.hw.fs;
        a(fs.en_flags), a(fs.addr_flags), a(fs.num_inputs);
        for (auto& input : fs.inputs) {
            a(input.param_index), a(input.is_default), a(input.is_flat), a(input.default_value);
        }
        for (auto& cb : fs.color_buffers) {
            BB_BITS(a, cb.data_format);
            BB_BITS(a, cb.num_format);
            BB_BITS(a, cb.num_conversion);
            BB_BITS(a, cb.export_format);
            BB_BITS(a, cb.blend_self_scale);
            Fields(a, cb.swizzle);
        }
        a(fs.z_export_format), a(fs.num_samples), a(fs.mrtz_mask), a(fs.front_face_all_bits);
        a(fs.dual_source_blending), a(fs.clip_distance_emulation), a(fs.motion_vectors);
        break;
    }
    case HwStage::Compute: {
        auto& cs = r.hw.cs;
        a(cs.shared_memory_size);
        for (auto& size : cs.workgroup_size) {
            a(size);
        }
        for (auto& enable : cs.tgid_enable) {
            a(enable);
        }
        break;
    }
    default:
        break;
    }
}

void Fields(auto& a, Shader::Backend::Bindings& b) {
    a(b.unified), a(b.buffer), a(b.user_data);
}

template <typename T>
void Fields(auto& a, Shader::SharpFetch<T>& fetch) {
    for (auto& word : fetch.immediates) {
        a(word);
    }
    for (auto& offset : fetch.offsets) {
        a(offset);
    }
    a(fetch.load_mask);
}

void Fields(auto& a, Shader::BufferResource& r) {
    Fields(a, r.sharp_fetch);
    a(r.used_types), a(r.buffer_type), a(r.is_written), a(r.is_formatted), a(r.post_op);
    a(r.post_op_dw1_mask);
}

void Fields(auto& a, Shader::ImageResource& r) {
    Fields(a, r.sharp_fetch);
    a(r.is_depth), a(r.is_atomic), a(r.is_array), a(r.is_written), a(r.is_r128);
    a(r.needs_native), a(r.constant_mip_index), a(r.mip_fallback_mode), a(r.post_op);
}

void Fields(auto& a, Shader::SamplerResource& r) {
    Fields(a, r.sharp_fetch);
    a(r.post_op), a(r.post_op_tsharp_dw3_off), a(r.is_depth);
}

void Fields(auto& a, Shader::FMaskResource& r) {
    a(r.sharp_idx);
}

template <typename List>
void ListFields(auto& a, List& list) {
    u32 count = u32(list.size());
    a(count);
    if constexpr (std::remove_cvref_t<decltype(a)>::reading) {
        list.resize(std::min<size_t>(count, list.capacity()));
    }
    for (auto& item : list) {
        Fields(a, item);
    }
}

/// What a translation leaves in Info. The flattened user data and its walker are apart.
void Fields(auto& a, Shader::Info& i) {
    a(i.hw_stage), a(i.sw_stage), a(i.pgm_hash);
    ListFields(a, i.buffers);
    ListFields(a, i.images);
    ListFields(a, i.samplers);
    ListFields(a, i.fmasks);
    a(i.ud_mask.mask), a(i.fetch_shader_sgpr_base), a(i.shared_memory_scratch_size);
    a(i.tess_consts_dword_offset), a(i.tess_consts_ptr_base);
    a(i.mrt_mask), a(i.has_fetch_shader), a(i.has_bitwise_xor), a(i.uses_dma);
    a(i.srt_info.flattened_bufsize_dw);
    for (auto& flag : i.loads.flags) {
        a(flag);
    }
    for (auto& flag : i.stores.flags) {
        a(flag);
    }
    a(i.readconst_types);
    a(i.gs_copy_data.num_attrs), a(i.gs_copy_data.output_vertices), a(i.gs_copy_data.num_comps);
    u32 attrs = u32(i.gs_copy_data.attr_map.size());
    a(attrs);
    if constexpr (std::remove_cvref_t<decltype(a)>::reading) {
        i.gs_copy_data.attr_map.clear();
        for (u32 n = 0; n < attrs && !a.failed; ++n) {
            u32 offset, attribute, comp;
            a(offset), a(attribute), a(comp);
            i.gs_copy_data.attr_map[offset] = {static_cast<Shader::IR::Attribute>(attribute), comp};
        }
    } else {
        for (auto& [offset, target] : i.gs_copy_data.attr_map) {
            a(offset), a(static_cast<u32>(target.first)), a(target.second);
        }
    }
    a(i.uses_patches);
    a(i.has_storage_images), a(i.has_discard), a(i.has_image_gather), a(i.has_image_query);
    a(i.has_readconst), a(i.uses_buffer_atomic_float_min_max);
    a(i.uses_image_atomic_float_min_max), a(i.uses_lane_id), a(i.uses_shader_clock);
    a(i.uses_group_quad), a(i.uses_group_shuffle), a(i.uses_group_ballot);
    a(i.shared_types), a(i.uses_fp16), a(i.uses_fp64), a(i.uses_pack_10_11_11);
    a(i.uses_unpack_10_11_11), a(i.uses_buffer_int64_atomics), a(i.uses_shared_int64_atomics);
    a(i.stores_tess_level_outer), a(i.stores_tess_level_inner), a(i.translation_failed);
    for (auto& interp : i.fs_interpolation) {
        a(interp.primary), a(interp.auxiliary);
    }
}

/// Named sections of words: the golden files, and one call to the recompiler in Blood.
struct Sections {
    static constexpr u32 Magic = 0x48534242; // "BBSH"
    static constexpr u32 Version = 1;
    std::vector<u32> words{Magic, Version, 0};

    /// `name`: up to 16 characters.
    void Add(const char* name, std::span<const u32> data) {
        char padded[16]{};
        std::strncpy(padded, name, 16);
        u32 head[4];
        std::memcpy(head, padded, 16);
        words.insert(words.end(), head, head + 4);
        words.push_back(u32(data.size()));
        words.insert(words.end(), data.begin(), data.end());
        ++words[2];
    }
};

} // namespace BbShader
