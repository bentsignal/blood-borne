#!/usr/bin/env python3
"""Copies of the original's C++ files without some of their functions, which a test defines itself (shader/ref).

    python tools/cut.py ORIGINAL_ROOT OUT GLUE.cpp...

The test's file names what goes, one function a line, by the start of its definition:

    // CUT video_core/amdgpu/liverpool.cpp: void Liverpool::ApplyGraphicsRegisterPacket(

then has `#include "cut/liverpool.cpp"` and defines those functions itself. Line numbers stay the original's."""
import pathlib, re, sys
root, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]) / "cut"
files = {}
for glue in sys.argv[3:]:
    for path, start in re.findall(r"^// CUT (\S+): (.+?)\s*$", pathlib.Path(glue).read_text(encoding="utf-8"), re.M):
        files.setdefault(path, []).append(start)
for path, starts in files.items():
    source = next(p for p in (root / "gpu/shadps4" / path, root / "gpu/bbnet/vendor/shadps4" / path, root / "gpu" / path) if p.exists())
    lines = source.read_text(encoding="utf-8").splitlines()
    for start in starts:
        at = [i for i, l in enumerate(lines) if l.startswith(start)]
        if len(at) != 1: sys.exit(f"{path}: {len(at)} definitions start with {start!r}, not one")
        i = at[0]; end = i
        # The original is formatted: a body ends with a brace in the first column, or is empty.
        while lines[end] != "}" and not lines[end].endswith("{}"):
            end += 1
            if end == len(lines) or lines[end].endswith(";") and not lines[end].startswith(" "): sys.exit(f"{path}: no end of {start!r}")
        lines[i:end + 1] = [""] * (end + 1 - i)
    text = f'#line 1 "{source.resolve().as_posix()}"\n' + "\n".join(lines) + "\n"
    target = out / source.name; target.parent.mkdir(parents=True, exist_ok=True)
    if not target.exists() or target.read_text(encoding="utf-8") != text: target.write_text(text, encoding="utf-8", newline="\n")
