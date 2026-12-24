// The original's functions with C names, for gpu_tests. Goes into out/ref/bbgpuref.dll with the unchanged libbbgpu.a.
// Each piece adds a file of its own beside this one.
#include "video_core/amdgpu/liverpool.h"
#include "video_core/amdgpu/pm4_cmds.h"
#include "video_core/amdgpu/tiling.h"
#define REF extern "C" __declspec(dllexport)
using namespace AmdGpu;
/// Of the DLL whose functions are Blood's it is Blood's (glue/runtime.c).
extern "C" u64 runtime_disabled_optimizations;
extern "C" u64 *runtime_toggles() { return &runtime_disabled_optimizations; }

REF void ref_regs_defaults(Regs *regs) { regs->SetDefaults(); }
REF u64 ref_pm4_apply(Regs *regs, const u32 *packet, u64 checksum, RegDirty *dirty) {
    Liverpool::ApplyGraphicsRegisterPacket(*regs, reinterpret_cast<const PM4Header *>(packet), checksum, dirty);
    return checksum;
}
// The scanner's loop (vk_draw_prep.cpp, ForEachPacket).
REF u64 ref_pm4_replay(Regs *regs, const u32 *words, u32 count, u64 checksum, RegDirty *dirty) {
    for (u32 at = 0; at < count;) {
        const auto *header = reinterpret_cast<const PM4Header *>(words + at);
        if (header->type == 2) { ++at; continue; }
        if (header->type != 3) break;
        const u32 next = at + header->type3.NumWords() + 1;
        if (next > count) break;
        Liverpool::ApplyGraphicsRegisterPacket(*regs, header, checksum, dirty);
        at = next;
    }
    return checksum;
}
REF u32 ref_tiling(u32 what, u32 a, u32 b, u32 c, u32 d) {
    const auto t = TileMode(a); const auto m = MacroTileMode(a); const auto r = ArrayMode(a);
    switch (what) {
    case 0: return u32(GetArrayMode(t)); case 1: return u32(GetMicroTileMode(t)); case 2: return u32(GetPipeConfig(t));
    case 3: return u32(GetAltPipeConfig(t)); case 4: return GetSampleSplit(t); case 5: return GetTileSplitHw(t);
    case 6: return GetBankWidth(m); case 7: return GetBankHeight(m); case 8: return GetNumBanks(m);
    case 9: return GetMacrotileAspect(m); case 10: return GetAltBankHeight(m); case 11: return GetAltNumBanks(m);
    case 12: return GetAltMacrotileAspect(m); case 13: return IsMacroTiled(r); case 14: return IsPrt(r);
    case 15: return GetMicroTileThickness(r); case 16: return GetPipeCount(PipeConfig(a));
    case 17: return CalculateTileSplit(t, ArrayMode(b), MicroTileMode(c), d);
    case 18: return u32(CalculateMacrotileMode(t, b, c));
    }
    return 0;
}
// What a call costs here: `f` through a table, as Vulkan-Hpp's dispatcher does it.
REF void ref_calls(void (*const volatile *f)(u64, u32, u32, u32), u32 n) { for (u32 i = 0; i < n; ++i) (*f)(0, i, 1, 1); }
