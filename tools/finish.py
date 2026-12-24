"""Finishes a built program: icon, version, manifest and, for the launcher, no console window.

Blood's linker flags cannot set the subsystem or add resources, so this edits the .exe.
    python tools/finish.py PROGRAM.exe "Title" VERSION [--window]
"""
import ctypes, pathlib, struct, sys
from ctypes import wintypes as w

path, title, version = sys.argv[1:4]
port = pathlib.Path(__file__).resolve().parents[1]

if "--window" in sys.argv:
    with open(path, "r+b") as f:
        pe = struct.unpack_from("<I", f.read(), 0x3C)[0]
        # IMAGE_OPTIONAL_HEADER.Subsystem: 2 is a windowed program, 3 has a console.
        f.seek(pe + 24 + 68)
        f.write(struct.pack("<H", 2))

k = ctypes.WinDLL("kernel32", use_last_error=True)
k.BeginUpdateResourceW.restype = w.HANDLE
k.BeginUpdateResourceW.argtypes = [w.LPCWSTR, w.BOOL]
k.UpdateResourceW.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_void_p, w.WORD, ctypes.c_char_p, w.DWORD]
k.EndUpdateResourceW.argtypes = [w.HANDLE, w.BOOL]

def check(ok):
    if not ok: raise ctypes.WinError(ctypes.get_last_error())
    return ok

h = check(k.BeginUpdateResourceW(path, False))
def put(kind, name, blob): check(k.UpdateResourceW(h, kind, name, 0x409, blob, len(blob)))

ico = (port / "launcher/bloodborne.ico").read_bytes()
n = struct.unpack_from("<H", ico, 4)[0]
group = struct.pack("<HHH", 0, 1, n)
for i in range(n):
    entry = ico[6 + i * 16:6 + i * 16 + 16]
    size, at = struct.unpack_from("<II", entry, 8)
    put(3, i + 1, ico[at:at + size])
    group += entry[:12] + struct.pack("<H", i + 1)
put(14, 1, group)

def node(key, value=b"", children=b"", text=False):
    head = key.encode("utf-16-le") + b"\0\0"
    pad = lambda b, at: b + b"\0" * (-(at + len(b)) % 4)
    body = pad(head, 6) + value
    if children: body = pad(body, 6) + children
    out = struct.pack("<HHH", 6 + len(body), len(value) // 2 if text else len(value), int(text)) + body
    return out + b"\0" * (-len(out) % 4)

parts = ([int(p) for p in version.split(".")] + [0, 0, 0, 0])[:4]
hi, lo = parts[0] << 16 | parts[1], parts[2] << 16 | parts[3]
fixed = struct.pack("<13I", 0xFEEF04BD, 0x10000, hi, lo, hi, lo, 0x3F, 0, 0x40004, 1, 0, 0, 0)
strings = b"".join(node(a, b.encode("utf-16-le") + b"\0\0", text=True) for a, b in {
    "FileDescription": title, "FileVersion": version, "ProductName": "blood-borne", "ProductVersion": version,
    "OriginalFilename": pathlib.Path(path).name}.items())
put(16, 1, node("VS_VERSION_INFO", fixed,
    node("StringFileInfo", children=node("040904b0", children=strings), text=True)
    + node("VarFileInfo", children=node("Translation", struct.pack("<HH", 0x409, 0x4B0)), text=True)))

# The original program's manifest: UTF-8 paths, long paths and the display's real size.
put(24, 1, (port / "tools/program.manifest").read_bytes())
check(k.EndUpdateResourceW(h, False))
