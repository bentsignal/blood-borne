#!/usr/bin/env python3
"""Copies the DLLs that programs need: those they import, and those that these import, as far as the folder has them.
The folder may have more, for the tests.

    python tools/dlls.py FROM TO PROGRAM..."""
import pathlib, shutil, struct, sys

def imports(path):
    d = path.read_bytes()
    pe = struct.unpack_from("<I", d, 0x3c)[0]
    sections, optional = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    def at(rva):
        for i in range(sections):
            size, start, raw_size, raw = struct.unpack_from("<4I", d, pe + 24 + optional + i * 40 + 8)
            if start <= rva < start + max(size, raw_size): return rva - start + raw
        sys.exit(f"{path}: no section has {rva:#x}")
    # 64 bit: the data directories begin at 112, 8 bytes each. 1 is imports; 13 is what loads at its first call.
    for directory, step, name in ((1, 20, 12), (13, 32, 4)):
        rva = struct.unpack_from("<I", d, pe + 24 + 112 + directory * 8)[0]
        if not rva: continue
        entry = at(rva)
        while text := struct.unpack_from("<I", d, entry + name)[0]:
            start = at(text)
            yield d[start:d.index(b"\0", start)].decode().lower()
            entry += step

source, target = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
have = {p.name.lower(): p for p in source.glob("*.dll")}
todo, seen = [pathlib.Path(p) for p in sys.argv[3:]], {}
while todo:
    for name in imports(todo.pop()):
        if name in have and name not in seen:
            seen[name] = have[name]
            todo.append(have[name])
for p in seen.values(): shutil.copy2(p, target / p.name)
print(f"{len(seen)} of the {len(have)} DLLs in {source}")
