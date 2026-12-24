// The original's formats and enumerations with C names, for gpu_tests/formats.blood.
#include <windows.h>
#include "common/number_utils.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#define REF extern "C" __declspec(dllexport)
using namespace AmdGpu;
using namespace Vulkan;

// The numbers of gpu/formats.blood, then the headers' functions.
REF u32 ref_formats_map(u32 what, u32 v, u32 df) {
    namespace L = LiverpoolToVK;
    const auto d = DataFormat(df);
    const auto n = NumberFormat(v);
    CompMapping m;
    std::memcpy(&m, &v, 4);
    const auto word = [](CompMapping m) { u32 w; std::memcpy(&w, &m, 4); return w; };
    switch (what) {
    case 0: return u32(L::StencilOp(StencilFunc(v)));
    case 1: return u32(L::CompareOp(CompareFunc(v)));
    case 2: return L::IsPrimitiveCulled(PrimitiveType(v));
    case 3: return u32(L::PrimitiveType(PrimitiveType(v)));
    case 4: return u32(L::PolygonMode(PolygonMode(v)));
    case 5: return u32(L::CullMode(CullMode(v)));
    case 6: return u32(L::FrontFace(FrontFace(v)));
    case 7: return u32(L::BlendFactor(BlendControl::BlendFactor(v)));
    case 8: return L::IsDualSourceBlendFactor(BlendControl::BlendFactor(v));
    case 9: return u32(L::BlendOp(BlendControl::BlendFunc(v)));
    case 10: return u32(L::LogicOp(ColorControl::LogicOp(v)));
    case 11: return u32(L::ClampMode(ClampMode(v)));
    case 12: return u32(L::DepthCompare(DepthCompare(v)));
    case 13: return u32(L::Filter(Filter(v)));
    case 14: return u32(L::FilterMode(FilterMode(v)));
    case 15: return u32(L::MipFilter(MipFilter(v)));
    case 16: return u32(L::BorderColor(BorderColor(v)));
    case 17: return u32(L::ComponentSwizzle(CompSwizzle(v)));
    case 18: return NumComponents(DataFormat(v));
    case 19: return NumBitsPerBlock(DataFormat(v));
    case 20: return NumBitsPerElement(DataFormat(v));
    case 30: return u32(RemapDataFormat(DataFormat(v)));
    case 31: return u32(RemapNumberFormat(n, d));
    case 32: return u32(MapNumberConversion(n, d));
    case 33: return u32(GetNumberClass(n));
    case 34: return IsInteger(n);
    case 35: return IsBlockCoded(DataFormat(v));
    case 36: return IsFmask(DataFormat(v));
    case 37: return word(RemapSwizzle(d, m));
    case 38: return word(m.Inverse());
    case 39: return m.ApplyMask(df);
    case 40: return IsRgb(CompSwizzle(v));
    case 41: return L::IsFormatDepthCompatible(vk::Format(v));
    case 42: return L::IsFormatStencilCompatible(vk::Format(v));
    case 44: return u32(L::SurfaceFormat(DataFormat(v), NumberFormat(df)));
    case 45: return u32(L::DepthFormat(DepthBuffer::ZFormat(v), DepthBuffer::StencilFormat(df)));
    case 46: return u32(L::NumSamples(v, vk::SampleCountFlags(df)));
    case 43: return u32(L::PromoteFormatToDepth(vk::Format(v)));
    }
    return 0;
}
REF u32 ref_formats_surface(u32 df, u32 nf) { return u32(LiverpoolToVK::SurfaceFormat(DataFormat(df), NumberFormat(nf))); }
REF u32 ref_formats_try_surface(u32 df, u32 nf) { return u32(LiverpoolToVK::TrySurfaceFormat(DataFormat(df), NumberFormat(nf))); }
REF u32 ref_formats_depth(u32 z, u32 s) { return u32(LiverpoolToVK::DepthFormat(DepthBuffer::ZFormat(z), DepthBuffer::StencilFormat(s))); }
REF u32 ref_formats_samples(u32 n, u32 supported) { return u32(LiverpoolToVK::NumSamples(n, vk::SampleCountFlags(supported))); }
REF void ref_formats_clear(const ColorBuffer *buffer, vk::ClearValue *out) { *out = LiverpoolToVK::ColorBufferClearValue(*buffer); }
REF const void *ref_formats_list(u32 depth, u64 *n) {
    if (depth) { const auto all = LiverpoolToVK::DepthFormats(); *n = all.size(); return all.data(); }
    const auto all = LiverpoolToVK::SurfaceFormats(); *n = all.size(); return all.data();
}
// Everything of a V# or of a color buffer that formats.blood reads.
REF void ref_formats_vsharp(const Buffer *b, u32 *out) {
    out[0] = u32(LiverpoolToVK::VertexInputFormat(*b)); out[1] = LiverpoolToVK::VertexInputStride(*b);
    out[2] = u32(b->GetDataFmt()); out[3] = u32(b->GetNumberFmt()); out[4] = u32(b->GetNumberConversion());
    const auto s = b->DstSelect(); std::memcpy(&out[5], &s, 4);
}
REF void ref_formats_color(const ColorBuffer *b, u32 *out) {
    out[0] = b->info.format; out[1] = u32(b->GetFixedNumberFormat()); out[2] = u32(b->GetDataFmt()); out[3] = u32(b->GetNumberFmt());
    out[4] = u32(b->GetNumberConversion());
    const auto s = b->Swizzle(); std::memcpy(&out[5], &s, 4);
}
// 0 data format, 1 number format, 2 Vulkan format.
REF void ref_formats_name(u32 which, u32 v, char *out) {
    const std::string s = which == 0 ? std::string(NameOf(DataFormat(v))) : which == 1 ? std::string(NameOf(NumberFormat(v))) : vk::to_string(vk::Format(v));
    std::memcpy(out, s.c_str(), s.size() + 1);
}
REF u32 ref_formats_float(u32 what, u32 v) {
    using namespace NumberUtils;
    return std::bit_cast<u32>(what == 0 ? Uf11ToF32(u16(v)) : what == 1 ? Uf10ToF32(u16(v)) : what == 2 ? Uf16ToF32(u16(v)) : what == 3 ? U16ToUnorm(u16(v)) : S16ToSnorm(s16(v)));
}
// Lookups in a row, as a C++ caller has them.
REF u64 ref_formats_time(const u32 *pairs, u32 n) {
    u64 sum = 0;
    for (u32 i = 0; i < n; ++i) sum += u32(LiverpoolToVK::SurfaceFormat(DataFormat(pairs[i * 2]), NumberFormat(pairs[i * 2 + 1])));
    return sum;
}
REF u64 ref_formats_time_stencil(const u32 *pairs, u32 n) {
    u64 sum = 0;
    for (u32 i = 0; i < n; ++i) sum += u32(LiverpoolToVK::StencilOp(StencilFunc(pairs[i * 2] & 1))) + u32(LiverpoolToVK::CompareOp(CompareFunc(pairs[i * 2 + 1] & 7)));
    return sum;
}
// Catches what either side writes to stderr: `ref_said(1, ...)` begins, 0 ends it, 2 gives what came since the last time.
REF void ref_said(u32 what, char *out, u32 room) {
    static HANDLE read, write, old;
    if (what == 1) { CreatePipe(&read, &write, nullptr, 0x10000); old = GetStdHandle(STD_ERROR_HANDLE); SetStdHandle(STD_ERROR_HANDLE, write); }
    else if (what == 0) SetStdHandle(STD_ERROR_HANDLE, old);
    else {
        DWORD n = 0, done = 0;
        PeekNamedPipe(read, nullptr, 0, nullptr, &n, nullptr);
        if (n) ReadFile(read, out, std::min<DWORD>(n, room - 1), &done, nullptr);
        out[done] = 0;
    }
}

// vulkan.hpp's names (vk/names.blood).
REF void ref_vulkan_name(u32 kind, u64 value, char *to) {
    const std::string text = kind == 0   ? vk::to_string(vk::Result(s32(value)))
                             : kind == 1 ? vk::to_string(vk::Format(value))
                             : kind == 2 ? vk::to_string(vk::ImageType(value))
                             : kind == 3 ? vk::to_string(vk::DeviceFaultAddressTypeEXT(value))
                             : kind == 4 ? vk::to_string(vk::PipelineStageFlagBits(value))
                             : kind == 5 ? vk::to_string(vk::ImageCreateFlags(u32(value)))
                             : kind == 6 ? vk::to_string(vk::ImageUsageFlags(u32(value)))
                                         : vk::to_string(vk::FormatFeatureFlags2(value));
    std::memcpy(to, text.c_str(), text.size() + 1);
}
