#!/usr/bin/env python3
"""The emulator's own shaders for Blood: compiles gpu/host_shaders/*.{vert,frag,comp} to SPIR-V and
writes gpu/shaders.blood, which is in git, so that a build needs no compiler of shaders.

    python tools/shaders.py [GLSLANG]    after a change to a shader or to the list below (glslang of MSYS2 CLANG64)
    python tools/shaders.py --check      says whether that file is what these sources give; no compiler needed"""
import hashlib, pathlib, re, subprocess, sys, tempfile
blood = pathlib.Path(__file__).resolve().parent.parent
sources, out = blood / "gpu/host_shaders", blood / "gpu/shaders.blood"
OPTIONS = ["--target-env", "vulkan1.3"]
# (group, what it is for, [(source, definitions)]): the group's constant is the number of its first shader.
LIST = [
    ("BLITS", "The triangle that covers a picture, then the copies between colour and depth, and of images with samples.", [("fs_tri.vert", ""), ("color_to_ms_depth.frag", ""),
        ("ms_image_blit.frag", "SRC_MSAA=1"), ("ms_image_blit.frag", "")]),
    ("TILING", "Micro tiles, then macro tiles, of 8, 16, 32, 64, 96 and 128 bits.", [("tiling.comp", f"BITS_PER_PIXEL={bits} IS_MACRO_TILED={macro}") for macro in (0, 1) for bits in (8, 16, 32, 64, 96, 128)]),
    ("GUARD", "", [("indirect_dispatch_guard.comp", "")]),
    ("FAULTS", "", [("fault_buffer_process.comp", "")]),
    ("COPIES", "", [("buffer_multi_copy.comp", "")]),
    ("CAMERA", "Motion of the camera, then how to look at it.", [("camera_motion.comp", ""), ("camera_motion.comp", "DEBUG_OVERLAY=1")]),
    ("RESAMPLE", "Depth, depth and stencil, the bits of stencil: pixel shaders for the scene's proxies.",
        [("depth_resample.frag", ""), ("depth_resample.frag", "HAS_STENCIL=1"), ("depth_resample.frag", "STENCIL_BITS=1")]),
    ("PRESENT", "The picture's last pass, FSR 1 and its sharpening; the triangle before them is that of SHADER_BLITS.",
        [("post_process.frag", ""), ("fsr.comp", "SAMPLE_EASU=1"), ("fsr.comp", "SAMPLE_RCAS=1")]),
    ("FRAME_GEN", "Frame generation's copy of the depth, the UI over a frame, and both that and a copy.",
        [("frame_gen_inputs.comp", ""), ("frame_gen_ui.comp", ""), ("frame_gen_fused_ui.comp", "")]),
    ("MERGE", "The upscaler's.", [("upscale_merge.comp", "")]),
    ("REACTIVE", "", [("upscale_reactive.comp", "")]),
    ("MOTION_DEBUG", "", [("upscale_motion_debug.comp", "")]),
    ("TAA", "", [("taa.comp", "")]),
    ("SHARPEN", "After TAA; with a picture that is shown as it is; from half floats; and both, to the game's own image.", [("taa_sharpen.comp", ""), ("taa_sharpen.comp", "LDR_OUTPUT=1"),
        ("taa_sharpen.comp", "DIRECT_HALF_INPUT=1"), ("taa_sharpen.comp", "DIRECT_HALF_INPUT=1 LDR_OUTPUT=1 FUSED_LDR_OUTPUT=1")]),
    ("FSR4_PREPARE", "The scene as FSR 4 wants it.", [("fsr4vk_prepare.comp", "")]),
]


def main():
    text = "".join(f"{name} {source} {defines}\n" for name, _, all in LIST for source, defines in all) + " ".join(OPTIONS)
    files = sorted({s for _, _, all in LIST for s, _ in all})
    for source in files: # which grows by what these include
        content = (sources / source).read_bytes().replace(b"\r", b"")
        text += source + " " + hashlib.sha256(content).hexdigest() + "\n"
        for name in re.findall(rb'^\s*#\s*include\s*"([^"]+)"', content, re.M):
            name = (pathlib.PurePosixPath(source).parent / name.decode()).as_posix()
            if name not in files: files.append(name)
    made_of = "// Made of: " + hashlib.sha256(text.encode()).hexdigest()
    if sys.argv[1:] == ["--check"]:
        if not out.exists() or made_of not in out.read_text(encoding="utf-8"):
            sys.exit("gpu/shaders.blood is not what the shaders' sources give: python tools/shaders.py")
        return
    glslang = sys.argv[1] if len(sys.argv) > 1 else "glslang"
    head, code, cases, n = [], [], [], 0
    with tempfile.TemporaryDirectory() as folder:
        for name, about, all in LIST:
            if about: head.append(f"/// {about}\n")
            head.append(f"pub const SHADER_{name}: u32 = {n}\n")
            for source, defines in all:
                to = pathlib.Path(folder) / f"{n}.spv"
                made = subprocess.run([glslang, *OPTIONS, "-o", str(to), *("-D" + d for d in defines.split()), str(sources / source)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                if not to.exists(): sys.exit(made.stdout)
                words = [int.from_bytes(w, "little") for w in zip(*[iter(to.read_bytes())] * 4)]
                code.append(f"// {source} {defines}".rstrip() + f"\nconst SPIRV_{n}: [u32; {len(words)}] = [\n" +
                    "".join("    " + ", ".join(f"{w:#x}" for w in words[i:i + 16]) + ",\n" for i in range(0, len(words), 16)) + "]\n")
                cases.append(f"        {n} => shader_at(SPIRV_{n}, mut bytes),\n")
                n += 1
    licences = sorted({m for s in files for m in re.findall(r"SPDX-FileCopyrightText: *(.*)", (sources / s).read_text(encoding="utf-8"))})
    out.write_text(f"""// Generated by tools/shaders.py from gpu/host_shaders. Do not edit.
{made_of}
// {"; ".join(l.strip() for l in licences)}. GPL-2.0-or-later but for AMD's FSR 1 (MIT).
/// The emulator's own shaders as SPIR-V.
namespace gpu

{"".join(head)}const SHADER_COUNT: u32 = {n}

/// The address and size of a shader's code. It is part of the program and stays.
pub fn shader_code(which: u32, mut bytes: u64) -> u64 needs {{ ShaderCode }} {{
    match which {{
{"".join(cases)}        _ => 0,
    }}
}}
priv fn shader_at(code: [u32], mut bytes: u64) -> u64 needs {{ ShaderCode }} {{
    bytes = code.len() * 4
    ShaderCode.address(code, 0, 0)
}}
@target(os: "windows")
pub shareable extern service ShaderCode {{
    /// Moves nothing and gives where that would have gone.
    fn address(@ptr code: [u32], from: u64, bytes: u64) -> u64 = "memmove";
}}

""" + "\n".join(code), encoding="utf-8", newline="\n")
    print(f"gpu/shaders.blood: {n} shaders, {out.stat().st_size} bytes")


main()
