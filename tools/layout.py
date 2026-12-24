#!/usr/bin/env python3
"""Where the fields of the graphics' C++ classes lie, as constants for Blood, so that Blood can work on objects that
C++ still uses too.

    python tools/layout.py gpu/layouts/NAME.txt [BUILT]     writes gpu/layout_NAME.blood
    python tools/layout.py net/layouts/NAME.txt [BUILT]     the online side's: writes net/layout_NAME.blood

The list has `#include "..."` lines, then a class and its prefix on each line: `VideoCore::ImageInfo INFO`. That gives
INFO_BYTES (its size) and INFO_GUEST_ADDRESS, INFO_RESOURCES_LEVELS and so on; bit fields also have .._BIT and .._BITS. Types of
std, Vulkan-Hpp and other libraries are one field, as are classes with a prefix of their own; the comment names the
C++ type. A class with `-` for its prefix is one field too, without
constants of its own. A class belongs in one list only. The compiler itself says where
they are (-fdump-record-layouts-complete), private or not. BUILT is a checkout with a full build."""
import os, pathlib, re, subprocess, sys, tempfile
here = pathlib.Path(__file__).resolve().parent.parent
listing = pathlib.Path(sys.argv[1]).resolve()
package = listing.parent.parent.name
built = pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else os.environ.get("BB_BUILT", "S:/dev/blood-borne"))
clang = os.environ.get("BB_CLANG", str(built / ".local/toolchain/msys64/clang64/bin"))
OUTSIDE = re.compile(r"^(const )?(class |struct |union |enum )?(const )?(std|vk|tsl|boost|tracy|fmt|xxh)::")

ninja = (built / "out/host/build.ninja").read_text()
any_file = {"gpu": "bbgpu.dir/shadps4/video_core/amdgpu/tiling", "net": "bbnet.dir/bbnet/vendor/shadps4/shadnet/server_probe"}[package]
rule = ninja[ninja.index(f"build gpu/CMakeFiles/{any_file}.cpp.obj"):].split("\n\n")[0]
flags = " ".join(re.search(rf"^  {k} = *(.*)$", rule, re.M)[1] for k in ("DEFINES", "FLAGS", "INCLUDES")).replace("$:", ":")
lines = [l.strip() for l in listing.read_text().splitlines()]
classes = [l.rsplit(" ", 1) for l in lines if l and l[0] != "#"]
source = "\n".join(l for l in lines if l.startswith("#include"))
# Naming a class's size makes a template complete.
source += "".join(f"\nstatic_assert(sizeof({c}) > 0);" for c, _ in classes if "<" in c)
with tempfile.TemporaryDirectory() as t:
    t = pathlib.Path(t)
    (t / "a.cpp").write_text(source + "\n"); (t / "flags").write_text(flags)
    r = subprocess.run([f"{clang}/clang++", f"@{(t / 'flags').as_posix()}", "-w", "-fsyntax-only", "-Xclang", "-fdump-record-layouts-complete", str(t / "a.cpp")],
                       capture_output=True, text=True, env={**os.environ, "PATH": clang + os.pathsep + os.environ["PATH"]})
if r.returncode: sys.exit(r.stderr)
found = {}
for block in r.stdout.split("*** Dumping AST Record Layout\n"):
    m = re.match(r"\s*0 \| (?:class|struct|union) (.+?)(?: \(empty\))?\n", block)
    if m: found.setdefault(m[1], block.splitlines()[1:])

listed = {c for c, _ in classes}
classes = [(c, p) for c, p in classes if p != "-"]
out = [f"/// Made by tools/layout.py from {package}/layouts/{listing.name}: do not edit.", f"namespace {package}", ""]
def snake(n):
    n = n.rstrip("_")
    if n.startswith("m_"): n = n[2:]
    return re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", n).upper()
for name, prefix in classes:
    if name not in found: sys.exit(f"no class {name}; has the list its header?")
    body = found[name]; path = []; skip = None; seen = set()
    size = int(re.search(r"sizeof=(\d+)", "\n".join(body))[1])
    out += [f"// {name}", f"pub const {prefix}_BYTES: u64 = {size}"]
    for l in body:
        m = re.match(r"\s*(\d+)(?::(\d+)-(\d+))? \| ( *)(.*)$", l)
        if not m: continue
        at, lo, hi, indent, text = int(m[1]), m[2], m[3], len(m[4]) // 2, m[5]
        if skip is not None and indent > skip: continue
        skip = None
        path = path[:indent - 1]
        text = re.sub(r"\((unnamed|anonymous)[^)]*\)", "(unnamed)", text)
        if text.endswith("(empty)") or "vtable pointer" in text: continue
        if text.endswith("base)"):
            path += [""]
            if OUTSIDE.match(text): skip = indent
            continue
        # The last word is the field, unless this is an unnamed union or structure.
        kind, _, field = text.rpartition(" ")
        if not re.fullmatch(r"[A-Za-z_]\w*", field): kind, field = text, ""
        path += [snake(field)] if field else [""]
        if OUTSIDE.match(kind) or field and re.sub(r'^(class|struct|union) ', '', kind) in listed or re.search(r"\[\d+\]$", kind): skip = indent
        if not field: continue
        const = "_".join([prefix] + [p for p in path if p])
        while const in seen: const += "_"
        seen.add(const)
        out.append(f"pub const {const}: u64 = {at} // {kind if len(kind) < 90 else kind[:87] + '...'}")
        if lo is not None: out += [f"pub const {const}_BIT: u32 = {lo}", f"pub const {const}_BITS: u32 = {int(hi) - int(lo) + 1}"]
    out.append("")
target = here / package / f"layout_{listing.stem}.blood"
target.write_text("\n".join(out), encoding="utf-8", newline="\n")
print(f"{target}: {len(classes)} classes, {sum(l.startswith('pub const') for l in out)} constants")
