#!/usr/bin/env python3
"""Writes the tables of the shader recompiler in Blood from the C++ headers they come from:
   python shader/ref/gen.py [CHECKOUT_WITH_SUBMODULES]
gen_op.blood (IR opcodes), gen_gcn.blood (GCN opcodes and formats), gen_enum.blood (the other
enumerations), gen_spv.blood (SPIR-V numbers) and gen_record.blood (what bb_shader_words.h passes).
Run it again after a change there; the results are in git."""
import re, sys, pathlib
root = pathlib.Path(__file__).resolve().parents[2]
modules = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else root
sr = root / "old/gpu/shadps4/shader_recompiler"
amd = root / "old/gpu/shadps4/video_core/amdgpu"
out = root / "shader"
HEAD = "// Written by ref/gen.py from the C++ sources: change those, or the script.\n"

def text(p):
    s = p.read_text(encoding="utf-8")
    s = re.sub(r"/\*.*?\*/", "", s, flags=re.S)
    return re.sub(r"//[^\n]*", "", s)

def enum(src, name, known={}):
    """[(name, value)] of one enum; `known` has the values other enums may be named by."""
    m = re.search(r"enum(?: class)? %s\b[^{;]*\{(.*?)\};" % name, src, re.S)
    assert m, name
    values, last = [], -1
    here = dict(known)
    for item in m[1].split(","):
        item = item.strip()
        if not item: continue
        key, _, expr = item.partition("=")
        key = key.strip()
        if expr:
            e = re.sub(r"\(u32\)|static_cast<\w+>", "", expr)
            e = " ".join(re.sub(r"\b(\w+)::", "", e).split())
            e = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uU][lL]*\b", r"\1", e)
            last = eval("(" + e + ")", {}, here) & 0xFFFFFFFFFFFFFFFF
        else:
            last += 1
        here[key] = last
        values.append((key, last))
    return values

def consts(values, ty="u32"):
    return "".join(f"pub const {k}: {ty} = {v}\n" for k, v in values)

def table(name, ty, items, per_line=16):
    s = f"pub const {name}: [{ty}; {len(items)}] = [\n"
    for i in range(0, len(items), per_line):
        s += "    " + ", ".join(str(x) for x in items[i:i + per_line]) + ",\n"
    return s + "]\n"

# --- IR opcodes
types = enum(text(sr / "ir/type.h"), "Type")
tv = dict(types)
ops = []
for m in re.finditer(r"^OPCODE\((\w+),([^)]*)\)", (sr / "ir/opcodes.inc").read_text(), re.M):
    t = [x.strip() for x in m[2].split(",") if x.strip()]
    ops.append((m[1], t[0], t[1:]))
micro = text(sr / "ir/microinstruction.cpp")
side = set(re.findall(r"case Opcode::(\w+):", re.search(r"MayHaveSideEffects.*?\n}", micro, re.S)[0]))
def nargs(a):
    n = 0
    for x in a:
        if tv[x] == 0: break
        n += 1
    return n
s = HEAD + "/// The IR's instructions (ir/opcodes.inc).\nnamespace shader.op\n"
s += "".join(f"/// ({', '.join(a)}) -> {t}\npub const {n}: u32 = {i}\n" for i, (n, t, a) in enumerate(ops))
s += f"pub const COUNT: u32 = {len(ops)}\n"
s += "/// What each returns.\n" + table("TYPE", "u32", [tv[t] for _, t, _ in ops])
s += "pub const ARGS: [u8; %d] = [\n" % len(ops) + "".join("    " + ", ".join(str(nargs(a)) for _, _, a in ops[i:i+32]) + ",\n" for i in range(0, len(ops), 32)) + "]\n"
s += "/// The first arguments' types.\n" + table("ARG_TYPE", "[u32; 6]", ["[" + ", ".join(str(tv[x]) for x in (a + ["Void"] * 6)[:6]) + "]" for _, _, a in ops], 4)
s += "/// Kept by dead code elimination though nothing uses them.\n" + table("EFFECT", "bool", ["true" if n in side else "false" for n, _, _ in ops])
s += table("NAME", "str", [f'"{n}"' for n, _, _ in ops], 6)
(out / "gen_op.blood").write_text(s, newline="\n")

# --- GCN
src = text(sr / "frontend/opcodes.h")
encs = "SOP2 SOPK SOP1 SOPC SOPP SMRD VOP2 VOP3 VOP3P VOP1 VOPC VINTRP DS MUBUF MTBUF MIMG EXP".split()
known = {}
for e in encs:
    known.update({k: v for k, v in enum(src, "Opcode" + e) if k.startswith("OP_RANGE")})
maps = enum(src, "OpcodeMap", known)
known.update(maps)
opcodes = enum(src, "Opcode", known)
s = HEAD + "/// The game's instructions: every encoding's opcodes in one row (frontend/opcodes.h).\nnamespace shader.gcn\n"
s += consts(maps) + consts(opcodes)
vop3 = dict(enum(src, "OpcodeVOP3"))
s += "/// Where the VOP3 encoding has the opcodes of VOPC, VOP2 and VOP1.\n"
s += consts([(k, v) for k, v in enum(src, "OpMapVOP3VOPX", vop3)])
s += "pub const OPCODES: u32 = %d\n" % (max(v for _, v in opcodes) + 1)
name = {}
for k, v in opcodes: name.setdefault(v, k)
s += table("NAME", "str", [f'"{name.get(i, "")}"' for i in range(max(name) + 1)], 6)
cls = dict(enum(src, "InstClass")); cat = dict(enum(src, "InstCategory")); st = dict(enum(src, "ScalarType"))
fmt = (sr / "frontend/format.cpp").read_text()
s += "/// Class, category << 8, operands read << 12, written << 16, their types << 20 and << 24.\n"
for e in encs:
    m = re.search(r"std::array<InstFormat, (\d+)> InstructionFormat%s = (.*?)\n(?:constexpr|InstFormat)" % e, fmt, re.S)
    n, body = int(m[1]), re.sub(r"//[^\n]*", "", m[2])
    rows = []
    for r in re.findall(r"\{([^{}]*)\}", body):
        f = [x.strip().split("::")[-1] for x in r.split(",") if x.strip()]
        rows.append(cls[f[0]] | cat[f[1]] << 8 | int(f[2]) << 12 | int(f[3]) << 16 | st[f[4]] << 20 | st[f[5]] << 24 if f else 0)
    assert len(rows) <= n, (e, len(rows), n)
    s += table("FORMAT_" + e, "u32", rows + [0] * (n - len(rows)))
mod = dict(enum(src, "MimgModifier"))
def mimg(n):
    m = re.fullmatch(r"IMAGE_(?:SAMPLE|GATHER4)(_C)?(_D|_CD|_L|_B|_LZ)?(_CL)?(_O)?", n)
    if not m: return 0
    kind = {"_D": "Derivative", "_CD": "CoarseDerivative", "_L": "Lod", "_B": "LodBias", "_LZ": "Level0"}
    return sum(1 << mod[x] for x in (m[1] and "Pcf", kind.get(m[2]), m[3] and "LodClamp", m[4] and "Offset") if x)
base = known["OP_MAP_MIMG"]
s += "/// What an image instruction's name says (mimg.*).\n" + table("MIMG_MODS", "u32", [mimg(name.get(base + i, "")) for i in range(known["OP_RANGE_MIMG"])])
s += "\n/// Opcodes as the VOP3 encoding numbers them.\nnamespace shader.gcn.vop3\n" + consts(list(vop3.items()))
for e, ns in (("InstEncoding", "enc"), ("InstClass", "class"), ("InstCategory", "category"), ("ScalarType", "scalar_type"),
              ("OperandField", "field"), ("SystemValue", "system_value"), ("InterpolationMode", "interp"), ("MimgModifier", "mimg")):
    s += f"\n/// {e}\nnamespace shader.gcn.{ns}\n" + consts(enum(src, e))
(out / "gen_gcn.blood").write_text(s, newline="\n")

# --- other enumerations
def f(p): return text(sr / p)
def a(p): return text(amd / p)
sources = [
    ("ty", f("ir/type.h"), "Type", "u32"), ("attr", f("ir/attribute.h"), "Attribute", "u64"),
    ("patch", f("ir/patch.h"), "Patch", "u64"), ("cond", f("ir/condition.h"), "Condition", "u32"),
    ("float_class", f("ir/reg.h"), "FloatClassFunc", "u32"), ("syntax", f("ir/abstract_syntax_list.h"), "Type", "u32"),
    ("qualifier", f("info.h"), "Qualifier", "u32"), ("read_const", f("info.h"), "ReadConstType", "u32"),
    ("stage", text(root / "shader/ref/stages.h"), "Stage", "u32"), ("post_op", f("resource.h"), "SharpFetchPostOp", "u32"),
    ("buffer_type", f("resource.h"), "BufferType", "u32"), ("mip_fallback", f("resource.h"), "MipStorageFallbackMode", "u32"),
    ("hw", f("runtime_info.h"), "HwStage", "u32"), ("sw", f("runtime_info.h"), "SwStage", "u32"),
    ("output", f("runtime_info.h"), "Output", "u32"), ("mrt_swizzle", f("runtime_info.h"), "MrtSwizzle", "u32"),
    ("data_format", a("pixel_format.h"), "DataFormat", "u32"), ("number_format", a("pixel_format.h"), "NumberFormat", "u32"),
    ("number_class", a("pixel_format.h"), "NumberClass", "u32"),
    ("comp_swizzle", a("pixel_format.h"), "CompSwizzle", "u32"), ("number_conversion", a("pixel_format.h"), "NumberConversion", "u32"),
    ("round_mode", a("regs_shader.h"), "FpRoundMode", "u32"), ("denorm_mode", a("regs_shader.h"), "FpDenormMode", "u32"),
    ("export_format", a("regs_shader.h"), "ShaderExportFormat", "u32"), ("primitive", a("regs_vertex.h"), "PrimitiveType", "u32"),
    ("gs_primitive", a("regs_vertex.h"), "GsOutputPrimitiveType", "u32"), ("gs_scenario", a("regs_vertex.h"), "GsScenario", "u32"),
    ("tess_type", a("regs_vertex.h"), "TessellationType", "u32"), ("tess_partitioning", a("regs_vertex.h"), "TessellationPartitioning", "u32"),
    ("tess_topology", a("regs_vertex.h"), "TessellationTopology", "u32"), ("image_type", a("resource.h"), "ImageType", "u32"),
    ("clamp_mode", a("resource.h"), "ClampMode", "u32"), ("aniso", a("resource.h"), "AnisoRatio", "u32"),
]
s = HEAD
for ns, src_, e, ty in sources:
    s += f"\n/// {e}\nnamespace shader.{ns}\n" + consts(enum(src_, e), ty)
regs = f("ir/reg.h")
scalar = enum(regs, "ScalarReg")
s += "\n/// ScalarReg: s0 is 0.\nnamespace shader.sreg\n" + consts([(k, v) for k, v in scalar if not re.fullmatch(r"S\d+", k)])
ssa = f("ir/ssa.h").replace("NumScalarRegs", str(dict(scalar)["Max"])).replace("NumVectorRegs", "256")
s += "\n/// RegType: what an instruction was read from or written to.\nnamespace shader.reg\n" + consts(enum(ssa, "RegType"))
(out / "gen_enum.blood").write_text(s, newline="\n")

# --- SPIR-V
hdr = modules / "old/gpu/third_party/sirit/externals/SPIRV-Headers/include/spirv/unified1"
spv = text(hdr / "spirv.h")
s = HEAD + "/// SPIR-V's numbers (spirv.h, without the prefix Spv).\nnamespace shader.spv\n"
seen = set()
for m in re.finditer(r"typedef enum Spv(\w+?)_ \{(.*?)\}", spv, re.S):
    if m[1] in ("SourceLanguage", "LinkageType", "KernelProfilingInfoShift", "KernelProfilingInfoMask") or m[1].endswith("Shift"): continue
    for k, v in re.findall(r"Spv(\w+) = (0x[0-9a-fA-F]+|\d+)", m[2]):
        # INTEL's are for kernels.
        if k not in seen and not re.search(r"INTEL|ALTERA|ARM$|QCOM|HUAWEI|TileImage|CooperativeMatrix|(?<!OpAtomic[SU])Max$", k):
            seen.add(k)
            s += f"pub const {k}: u32 = {int(v, 0)}\n"
glsl = text(hdr / "GLSL.std.450.h")
s += "\n/// GLSL.std.450's instructions.\nnamespace shader.glsl\n"
s += "".join(f"pub const {k}: u32 = {v}\n" for k, v in re.findall(r"GLSLstd450(\w+) = (\d+)", glsl) if k not in ("Bad", "Count"))
(out / "gen_spv.blood").write_text(s, newline="\n")

# --- records: "name" is a u32, "name?" a bool, "name:u64" two words, "name:T" a record, [N] an array, * a list
def field(f):
    m = re.fullmatch(r"(\w+)(\?)?(?::(\w+))?(?:\[(\w+)\])?(\*)?(?:=(\w+))?", f)
    return m[1], "bool" if m[2] else m[3] or "u32", m[4], bool(m[5]), m[6]
def one(ty):
    return {"u32": "next_word(w, mut at)", "bool": "next_word(w, mut at) != 0", "u64": "next_long(w, mut at)"}.get(ty, f"{ty}.read(w, mut at)")
def put(ty, e):
    return {"u32": f"out.push({e})", "bool": f"out.push(bit({e}))", "u64": f"push_long(mut out, {e})"}.get(ty, f"{ty}.write({e}, mut out)")
def record(name, spec, doc, eq=False):
    fs = [field(x) for x in spec.split()]
    lists = any(f[3] for f in fs)
    s = f"\n/// {doc}\n" + ("@derive(Copy)\n" if not lists and len(fs) < 12 else "") + f"pub struct {name} {{\n"
    for n, ty, size, many, dflt in fs:
        base = dflt or {"u32": "0", "bool": "false", "u64": "0"}.get(ty, f"{ty} {{}}")
        if many: s += f"    pub {n}: Vec<{ty}> = []\n"
        elif size and ty not in ("u32", "bool", "u64"): s += f"    pub {n}: [{ty}; {size}] = [{', '.join([base] * int(size))}]\n"
        elif size: s += f"    pub {n}: [{ty}; {size}] = [{base}; {size}]\n"
        else: s += f"    pub {n}: {ty} = {base}\n"
    s += "}\n" + f"pub fn {name}.read(w: [u32], mut at: u64) -> {name} {{\n    let r = {name} {{}}\n"
    for n, ty, size, many, _ in fs:
        if many: s += f"    for _ in 0..next_word(w, mut at) {{ if at > w.len() {{ break }}; r.{n}.push({one(ty)}) }}\n"
        elif size: s += f"    for i in 0..{size}u32 {{ r.{n}[i] = {one(ty)} }}\n"
        else: s += f"    r.{n} = {one(ty)}\n"
    s += "    r\n}\n" + f"pub fn {name}.write(r: {name}, mut out: Vec<u32>) {{\n"
    for n, ty, size, many, _ in fs:
        if many: s += f"    out.push(r.{n}.len().to_u32())\n    for i in 0..r.{n}.len() {{ {put(ty, f'r.{n}[i]')} }}\n"
        elif size: s += f"    for i in 0..{size}u32 {{ {put(ty, f'r.{n}[i]')} }}\n"
        else: s += f"    {put(ty, f'r.{n}')}\n"
    return s + "}\n"
num_attrs = dict(enum(f("ir/attribute.h"), "Attribute"))["Max"]
s = HEAD + "/// What goes in and out of a translation, in the order of shader/ref/bb_shader_words.h.\nnamespace shader\n"
s += record("Profile", """max_viewport_width max_viewport_height max_shared_memory_size supported_spirv subgroup_size sparse_page_shift
 support_int8? support_int16? support_int64? support_float16? support_float64? supports_denorm_behavior_independence?
 supports_rounding_mode_independence? support_fp16_denorm_preserve? support_fp16_denorm_flush? support_fp16_round_to_zero?
 support_fp32_denorm_preserve? support_fp32_denorm_flush? support_fp32_round_to_zero? support_fp64_denorm_preserve?
 support_fp64_denorm_flush? support_fp64_round_to_zero? support_fp16_signed_zero_inf_nan_preserve?
 support_fp32_signed_zero_inf_nan_preserve? support_fp64_signed_zero_inf_nan_preserve? supports_image_load_store_lod?
 supports_native_cube_calc? supports_trinary_minmax? supports_buffer_fp32_atomic_min_max? supports_image_fp32_atomic_min_max?
 supports_buffer_int64_atomics? supports_shared_int64_atomics? supports_workgroup_explicit_memory_layout?
 supports_amd_shader_explicit_vertex_parameter? supports_fragment_shader_barycentric? supports_shader_subgroup_clock?
 has_broken_spirv_clamp? lower_left_origin_mode? needs_manual_interpolation? needs_integer_interpolation_fix? needs_lds_barriers?
 needs_buffer_offsets? needs_unorm_fixup? needs_clip_distance_emulation? supports_shader_stencil_export? gcn_float_rules?
 rt_nan_guard?""", "What the graphics card can do (profile.h).")
s += record("Bindings", "unified buffer user_data", "The next free binding numbers, over the stages of a pipeline.")
s += record("SwVertex", "step_rate_0 step_rate_1 vertex_sgpr_offset instance_sgpr_offset tess_emulated_primitive?", "SwVertexRuntimeInfo.")
s += record("SwTessControl", "hs_output_cp_stride num_input_control_points num_threads tess_type offchip_lds_enable? ls_stride hs_output_base", "SwTessControlRuntimeInfo.")
s += record("SwTessEval", "hs_output_cp_stride tess_type tess_topology tess_partitioning", "SwTessEvalRuntimeInfo.")
s += record("HwVertex", "num_outputs outputs[12] emulate_depth_negative_one_to_one? clip_disable? user_clip_plane_mask motion_vectors?", "HwVertexRuntimeInfo; `outputs`: 3 of 4 each.")
s += record("HwGeometry", "num_outputs outputs[12] num_invocations output_vertices in_vertex_data_size out_vertex_data_size in_primitive out_primitive[4] mode vs_copy_hash:u64 vs_copy*", "HwGeometryRuntimeInfo; `vs_copy`: the copy shader's code.")
s += record("PsInput", "param_index is_default? is_flat? default_value", "One input of a fragment shader.")
s += record("PsColorBuffer", "data_format num_format num_conversion export_format blend_self_scale swizzle[4]", "One color target of a fragment shader.")
s += record("HwFragment", "en_flags addr_flags num_inputs inputs:PsInput[32] color_buffers:PsColorBuffer[8] z_export_format num_samples=1 mrtz_mask front_face_all_bits? dual_source_blending? clip_distance_emulation? motion_vectors?", "HwFragmentRuntimeInfo.")
s += record("HwCompute", "shared_memory_size workgroup_size[3] tgid_enable?[3]", "HwComputeRuntimeInfo.")
s += """
/// The registers a shader depends on (runtime_info.h). Of the parts, only those of its stages count.
pub struct Runtime {
    pub sw_stage: u32 = 0
    pub hw_stage: u32 = 0
    pub fp_denorm_mode32: u32 = 0
    pub fp_denorm_mode16_64: u32 = 0
    pub fp_round_mode32: u32 = 0
    pub fp_round_mode16_64: u32 = 0
    pub num_user_data: u32 = 0
    pub num_input_vgprs: u32 = 0
    pub num_allocated_vgprs: u32 = 0
    pub sw_vs: SwVertex = SwVertex {}
    pub sw_tcs: SwTessControl = SwTessControl {}
    pub sw_tes: SwTessEval = SwTessEval {}
    pub ls_stride: u32 = 0
    pub es_vertex_data_size: u32 = 0
    pub vs: HwVertex = HwVertex {}
    pub gs: HwGeometry = HwGeometry {}
    pub fs: HwFragment = HwFragment {}
    pub cs: HwCompute = HwCompute {}
}
pub fn Runtime.read(w: [u32], mut at: u64) -> Runtime {
    let r = Runtime {}
"""
props = "sw_stage hw_stage fp_denorm_mode32 fp_denorm_mode16_64 fp_round_mode32 fp_round_mode16_64 num_user_data num_input_vgprs num_allocated_vgprs".split()
s += "".join(f"    r.{p} = next_word(w, mut at)\n" for p in props)
sws = [("sw.Vertex", "SwVertex", "sw_vs"), ("sw.TessellationControl", "SwTessControl", "sw_tcs"), ("sw.TessellationEval", "SwTessEval", "sw_tes")]
hws = [("hw.Local", "", "ls_stride"), ("hw.Export", "", "es_vertex_data_size"), ("hw.Vertex", "HwVertex", "vs"), ("hw.Geometry", "HwGeometry", "gs"), ("hw.Fragment", "HwFragment", "fs"), ("hw.Compute", "HwCompute", "cs")]
for what, rows in (("sw_stage", sws), ("hw_stage", hws)):
    s += f"    match r.{what} {{\n" + "".join(f"        {k} => {{ r.{f_} = {one(t or 'u32')} }}\n" for k, t, f_ in rows) + "        _ => {}\n    }\n"
s += "    r\n}\npub fn Runtime.write(r: Runtime, mut out: Vec<u32>) {\n" + "".join(f"    out.push(r.{p})\n" for p in props)
for what, rows in (("sw_stage", sws), ("hw_stage", hws)):
    s += f"    match r.{what} {{\n" + "".join(f"        {k} => {{ {put(t or 'u32', 'r.' + f_)} }}\n" for k, t, f_ in rows) + "        _ => {}\n    }\n"
s += "}\n"
s += record("BufferResource", "immediates[4] offsets[4] load_mask used_types buffer_type is_written? is_formatted? post_op post_op_dw1_mask", "A buffer a shader uses, and where its descriptor comes from (resource.h).")
s += record("ImageResource", "immediates[8] offsets[8] load_mask is_depth? is_atomic? is_array? is_written? is_r128? needs_native? constant_mip_index mip_fallback_mode post_op", "An image a shader uses.")
s += record("SamplerResource", "immediates[4] offsets[4] load_mask post_op post_op_tsharp_dw3_off is_depth?", "A sampler a shader uses.")
s += record("CopyAttribute", "offset attribute comp", "One output of a geometry stage's copy shader.")
s += record("Interpolation", "primary auxiliary", "How a fragment shader's input is interpolated (qualifier.*).")
s += record("Info", f"""hw_stage sw_stage pgm_hash:u64 buffers:BufferResource* images:ImageResource* samplers:SamplerResource* fmasks*
 ud_mask fetch_shader_sgpr_base shared_memory_scratch_size tess_consts_dword_offset=0xffff_ffff tess_consts_ptr_base={dict(scalar)['Max']} mrt_mask has_fetch_shader?
 has_bitwise_xor? uses_dma? flattened_bufsize_dw loads[{num_attrs}] stores[{num_attrs}] readconst_types copy_num_attrs copy_output_vertices
 copy_num_comps copy_attrs:CopyAttribute* uses_patches has_storage_images? has_discard? has_image_gather? has_image_query?
 has_readconst? uses_buffer_atomic_float_min_max? uses_image_atomic_float_min_max? uses_lane_id? uses_shader_clock?
 uses_group_quad? uses_group_shuffle? uses_group_ballot? shared_types uses_fp16? uses_fp64? uses_pack_10_11_11?
 uses_unpack_10_11_11? uses_buffer_int64_atomics? uses_shared_int64_atomics? stores_tess_level_outer?
 stores_tess_level_inner? translation_failed? fs_interpolation:Interpolation[32]""", "What a translation found out about its shader (info.h).")
(out / "gen_record.blood").write_text(s, newline="\n")
print("wrote", *sorted(p.name for p in out.glob("gen_*.blood")))
