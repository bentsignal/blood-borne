// SPDX-License-Identifier: GPL-2.0-or-later
// A view of the C++ recompiler's work after each stage, for replay.cpp.
#pragma once
#include "shader_recompiler/ir/passes/resource_pass.h"
#include "shader_recompiler/recompiler.h"

namespace Shader {

namespace Gcn {
class CFG;
}

/// When `stage_hook` is set, it is called after every stage of a translation, by its number. Stages that do not run
/// for a shader are left out. gen.py makes shader/gen_enum.blood's `stage` of this.
enum class Stage : u32 {
    Translate,
    ClipDistance,
    Fp64,
    Ssa,
    ConstProp,
    Tessellation,
    Ring,
    ReadLane,
    Discover,
    Flatten,
    Patch,
    BufferFormat,
    SharedSimplify,
    SharedStorage,
    ClipPlanes,
    PhiSimplify,
    InverseBallot,
    Intrinsics,
    LowerPhis,
    Structure,
    SsaRepair,
    SsaAgain,
    SharedBarrier,
    DeadCode,
    Wave64,
    ConstPropAgain,
    DeadCodeAgain,
    InterpInteger,
    Collect,
};
struct StageView {
    Stage stage;
    const IR::Program& program;
    const RuntimeInfo& runtime_info;
    Gcn::CFG& cfg;
    const Optimization::ResourceDiscoveryList* resources;
};
extern void (*stage_hook)(const StageView& view);

} // namespace Shader
