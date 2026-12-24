// CUT shader_recompiler/recompiler.cpp: IR::Program TranslateProgram(
// The original's TranslateProgram, which tells replay.cpp after each stage what it left.
#include "cut/recompiler.cpp"
#include "stages.h"
namespace Shader {
void (*stage_hook)(const StageView& view) = nullptr;

IR::Program TranslateProgram(const std::span<const u32>& code, Pools& pools, Info& info,
                             RuntimeInfo& runtime_info, const Profile& profile) {
    // Ensure first instruction is expected.
    constexpr u32 token_mov_vcchi = 0xBEEB03FF;
    if (code[0] != token_mov_vcchi) {
        LOG_WARNING(Render_Recompiler, "First instruction is not s_mov_b32 vcc_hi, #imm");
    }

    Gcn::GcnCodeSlice slice(code.data(), code.data() + code.size());
    Gcn::GcnDecodeContext decoder;

    // Decode and save instructions
    IR::Program program{info};
    program.ins_list.reserve(code.size());
    while (!slice.atEnd()) {
        program.ins_list.emplace_back(decoder.decodeInstruction(slice));
    }

    // Clear any previous pooled data.
    pools.ReleaseContents();

    // Create control flow graph
    Common::ObjectPool<Gcn::Block> gcn_block_pool{64};
    Gcn::CFG cfg{gcn_block_pool, program.ins_list};
    EmitControlFlowGraph(program, pools, cfg, runtime_info, profile);

    const Optimization::ResourceDiscoveryList* resource_list{};
    const auto done = [&](Stage stage) {
        if (stage_hook) [[unlikely]] {
            stage_hook({stage, program, runtime_info, cfg, resource_list});
        }
    };
    done(Stage::Translate);

    // On NVIDIA GPUs HW interpolation of clip distance values seems broken, and we need to emulate
    // it with expensive discard in PS.
    Shader::InjectClipDistanceAttributes(program, runtime_info);
    done(Stage::ClipDistance);

    // Run optimization passes on unstructured graph
    if (!profile.support_float64) {
        Shader::Optimization::LowerFp64ToFp32(program);
        done(Stage::Fp64);
    }
    Shader::Optimization::SsaRewritePass(program);
    done(Stage::Ssa);
    Shader::Optimization::ConstantPropagationPass(program.post_order_blocks);
    done(Stage::ConstProp);
    if (info.sw_stage == SwStage::TessellationControl) {
        Shader::Optimization::TessellationPreprocess(program, runtime_info);
        Shader::Optimization::HullShaderTransform(program, runtime_info);
    } else if (info.sw_stage == SwStage::TessellationEval) {
        Shader::Optimization::TessellationPreprocess(program, runtime_info);
        Shader::Optimization::DomainShaderTransform(program, runtime_info);
    }
    done(Stage::Tessellation);
    Shader::Optimization::RingAccessElimination(program, runtime_info);
    done(Stage::Ring);
    Shader::Optimization::ReadLaneEliminationPass(program);
    done(Stage::ReadLane);
    Shader::IR::DumpProgram(program, info, "pre-res-discover.");
    auto resources = Shader::Optimization::ResourceDiscoverPass(program, profile);
    resource_list = &resources;
    done(Stage::Discover);
    Shader::Optimization::FlattenExtendedUserdataPass(program);
    done(Stage::Flatten);
    Shader::IR::DumpProgram(program, info, "pre-res-patch.");
    Shader::Optimization::ResourcePatchingPass(program.info, resources, profile);
    resource_list = nullptr;
    done(Stage::Patch);
    Shader::Optimization::LowerBufferFormatToRaw(program);
    done(Stage::BufferFormat);
    Shader::Optimization::SharedMemorySimplifyPass(program, profile);
    done(Stage::SharedSimplify);
    Shader::Optimization::SharedMemoryToStoragePass(program, runtime_info, profile);
    done(Stage::SharedStorage);
    Shader::Optimization::LowerUserClipPlanes(program, runtime_info);
    done(Stage::ClipPlanes);
    Shader::Optimization::PhiSimplificationPass(program);
    done(Stage::PhiSimplify);
    Shader::Optimization::InverseBallotEliminationPass(program);
    done(Stage::InverseBallot);
    Shader::Optimization::LowerHardwareIntrinsics(program);
    done(Stage::Intrinsics);
    Shader::IR::DumpProgram(program, info, "pre-lower-phi.");

    // Prepare for structurization by clearing flow graph and lowering phis
    for (auto* ir_block : program.blocks) {
        ir_block->imm_predecessors.clear();
        ir_block->imm_successors.clear();
        ir_block->ssa_state.Reset();
    }
    Shader::Optimization::LowerPhisToRegsPass(program);
    done(Stage::LowerPhis);

    // Structurize control flow graph and create program.
    program.syntax_list = Shader::Gcn::BuildASL(pools, cfg, info);
    program.blocks = GenerateBlocks(program.syntax_list);
    program.post_order_blocks = Shader::IR::PostOrder(program.syntax_list.front().data.block);
    done(Stage::Structure);

    // Run optimization passes on structured graph
    Shader::Optimization::SsaRepairPass(program);
    done(Stage::SsaRepair);
    Shader::Optimization::SsaRewritePass(program);
    done(Stage::SsaAgain);
    Shader::Optimization::SharedMemoryBarrierPass(program, runtime_info, profile);
    done(Stage::SharedBarrier);
    Shader::Optimization::DeadCodeEliminationPass(program);
    done(Stage::DeadCode);
    Shader::Optimization::LowerWave64BallotPass(program, runtime_info, profile);
    done(Stage::Wave64);
    Shader::Optimization::ConstantPropagationPass(program.post_order_blocks);
    done(Stage::ConstPropAgain);
    Shader::Optimization::DeadCodeEliminationPass(program);
    done(Stage::DeadCodeAgain);
    if (info.sw_stage == SwStage::Fragment && profile.needs_integer_interpolation_fix) {
        Shader::Optimization::InterpolatedIntegerPass(program);
        done(Stage::InterpInteger);
    }
    Shader::Optimization::CollectShaderInfoPass(program, profile);
    done(Stage::Collect);
    Shader::IR::DumpProgram(program, info);

    return program;
}

} // namespace Shader
