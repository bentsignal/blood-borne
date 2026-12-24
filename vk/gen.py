#!/usr/bin/env python3
"""Writes vk/decl.blood: the Vulkan structures, constants and functions the renderer uses, from the registry.

    python vk/gen.py path/to/vk.xml

Which ones: every structure and function named in the C++ sources of old/gpu, plus the lists MORE_* here. The
layouts are computed here too and written as a test, and with --check FILE.c as C assertions against the real header."""
import pathlib, re, sys, xml.etree.ElementTree as ET

HERE = pathlib.Path(__file__).resolve().parent
GPU = HERE.parent / "old/gpu"
MORE_COMMANDS = """vkGetInstanceProcAddr vkGetDeviceProcAddr vkCreateInstance vkEnumerateInstanceVersion
vkDestroyInstance vkDestroyDevice vkCreateFence vkDestroyFence vkWaitForFences vkResetFences vkFreeMemory
vkGetBufferDeviceAddress vkCmdUpdateBuffer vkFlushMappedMemoryRanges vkInvalidateMappedMemoryRanges""".split()
MORE_STRUCTS = """VkFenceCreateInfo VkMappedMemoryRange VkSubmitInfo2 VkCommandBufferSubmitInfo VkSemaphoreSubmitInfo
VkImportSemaphoreWin32HandleInfoKHR VkMemoryWin32HandlePropertiesKHR""".split()
BASIC = {"uint8_t": "u8", "uint16_t": "u16", "uint32_t": "u32", "uint64_t": "u64", "int32_t": "i32", "int64_t": "i64",
         "float": "f32", "double": "f64", "size_t": "u64", "char": "u8", "int": "i32", "void": "()", "VkBool32": "u32",
         "VkDeviceSize": "u64", "VkDeviceAddress": "u64", "VkSampleMask": "u32", "VkFlags": "u32", "VkFlags64": "u64",
         "HANDLE": "u64", "HWND": "u64", "HINSTANCE": "u64", "HMONITOR": "u64", "LPCWSTR": "u64", "DWORD": "u32",
         "VkRemoteAddressNV": "u64"}
SIZE = {"u8": 1, "u16": 2, "u32": 4, "u64": 8, "i32": 4, "i64": 8, "f32": 4, "f64": 8}
# Unions, as plain words of the same size and alignment.
UNIONS = {"VkClearColorValue": ("u32", 4), "VkClearValue": ("u32", 4), "VkDeviceOrHostAddressKHR": ("u64", 1),
          "VkDeviceOrHostAddressConstKHR": ("u64", 1), "VkDescriptorDataEXT": ("u64", 1), "VkPipelineExecutableStatisticValueKHR": ("u64", 1)}
RESERVED = set("type module view region recur move mut let fn for in if else match loop break continue return pub priv struct enum "
               "trait impl test const true false service extern needs fails provide linear defer from is self namespace".split())

xml = ET.parse(sys.argv[1]).getroot()
def vulkan(e): return "vulkan" in (e.get("api") or "vulkan").split(",")
types = {}
for t in xml.iter("type"):
    name = t.get("name") or (t.findtext("name") or "")
    if name and vulkan(t): types.setdefault(name, t)
commands, alias = {}, {}
for c in xml.find("commands"):
    if not vulkan(c): continue
    if c.get("alias"): alias[c.get("name")] = c.get("alias")
    else: commands[c.find("proto/name").text] = c

def snake(s): return re.sub(r"(?<=[a-z0-9])([A-Z])|(?<=[A-Z])([A-Z])(?=[a-z])", lambda m: "_" + m[0], s).lower()
def field(s): return ("r#" if snake(s) in RESERVED else "") + snake(s)
def short(s): return re.sub(r"^(vk|VK_|Vk)", "", s)

# What the C++ names.
text = "\n".join(p.read_text("utf8", "replace") for d in ("shadps4/video_core", "shadps4/core", "shim", "fg401_dx12")
                 for p in sorted((GPU / d).rglob("*")) if p.suffix in (".cpp", ".h"))
wanted = {"Vk" + n for n in re.findall(r"\b(?:vk::|Vk)([A-Z]\w+)", text)} | set(MORE_STRUCTS)
calls = set(re.findall(r"\b(vk[A-Z]\w+)\b", text)) | set(MORE_COMMANDS)
for name in re.findall(r"(?:\.|->|vk::)([a-z]\w+)\(", text):
    name = re.sub("Unique$", "", name); cap = name[0].upper() + name[1:]
    calls |= {"vk" + cap, "vkCmd" + cap, "vkQueue" + cap, "vk" + cap + "CommandBuffer"}
    calls |= {"vk" + cap + "s", "vkGetPhysicalDevice" + cap[3:], "vkGetDevice" + cap[3:]} if name.startswith(("get", "create")) else set()
    if name.startswith("create"): calls.add("vkDestroy" + cap[6:])
used = sorted(c for c in calls if (c in commands or alias.get(c) in commands) and not re.search("Metal|Xlib|Wayland", c))
used = sorted({alias.get(c, c) if alias.get(c, c) in commands else c for c in used})
# A function that exists only with an extension keeps the extension's name; an alias resolves to the core one.

def dims(e):
    s = "".join(e.itertext())
    out = [int(x) if x.isdigit() else consts[x] for x in re.findall(r"\[(\w+)\]", re.sub(r"/\*.*?\*/", "", s))]
    return out
consts = {}
for e in xml.iter("enums"):
    if e.get("type") == "constants":
        for v in e:
            if v.get("value", "").isdigit(): consts[v.get("name")] = int(v.get("value"))

enums_used = set()
def resolve(name):
    """The Blood type of a C type, or None for a structure."""
    if name in BASIC: return BASIC[name]
    t = types.get(name)
    if t is None: raise KeyError(name)
    if t.get("alias"): return resolve(t.get("alias"))
    c = t.get("category")
    if c == "handle": return "u64"
    if c == "funcpointer": return "u64"
    if c == "enum": enums_used.add(name); return "i32" if name == "VkResult" else "u32"
    if c == "bitmask":
        bits = t.get("requires") or t.get("bitvalues")
        if bits: enums_used.add(bits)
        return "u64" if t.findtext("type") == "VkFlags64" else "u32"
    if c == "basetype": return BASIC.get(t.findtext("type"), "u64")
    if c in ("struct", "union"): return None
    return "u64"

layouts, order = {}, []
def struct(name):
    t = types[name]
    if t.get("alias"): return struct(t.get("alias"))
    if name in layouts: return name
    at, align, fields = 0, 1, []
    for m in t.findall("member"):
        if not vulkan(m): continue
        cname, ctype = m.findtext("name"), m.findtext("type")
        whole = re.sub(r"<comment>.*", "", "".join(m.itertext()))
        default = None
        if "*" in whole: ty, size, al = "u64", 8, 8
        elif ctype in UNIONS:
            w, n = UNIONS[ctype]; ty, size, al = (f"[{w}; {n}]" if n > 1 else w), SIZE[w] * n, SIZE[w]
            default = f"[0{w}; {n}]" if n > 1 else "0"
        else:
            if re.search(r":\s*\d+\s*$", whole.strip()): raise ValueError(f"{name}.{cname} is a bit field")
            ty = resolve(ctype)
            if ty is None:
                inner = struct(ctype); size, al = layouts[inner][0], layouts[inner][1]; ty = short(inner); default = f"{ty} {{}}"
            else: size = al = SIZE[ty]
            for n in reversed(dims(m)):
                zero = default or ("0.0" + ty if ty[0] == "f" else "0" + ty)
                default, ty, size = f"[{zero}; {n}]", f"[{ty}; {n}]", size * n
        if m.get("values") and cname == "sType": default = str(stype[m.get("values")])
        at = (at + al - 1) // al * al
        fields.append((cname, field(cname), ty, default or ("0.0" if ty[0] == "f" else "0"), at))
        at += size; align = max(align, al)
    layouts[name] = ((at + align - 1) // align * align, align, fields); order.append(name)
    return name

# Values of the enumerations, extensions included.
values, stype = {}, {}
def put(enum, name, v): (stype if enum == "VkStructureType" else values.setdefault(enum, {})).setdefault(name, v)
def number(e, ext):
    if e.get("bitpos"): return 1 << int(e.get("bitpos"))
    if e.get("value"): return int(e.get("value"), 0)
    if e.get("offset"):
        v = 1000000000 + (int(e.get("extnumber") or ext) - 1) * 1000 + int(e.get("offset"))
        return -v if e.get("dir") == "-" else v
for block in xml.iter("enums"):
    if block.get("type") in ("enum", "bitmask"):
        for e in block.findall("enum"):
            v = number(e, 0)
            if v is not None and vulkan(e): put(block.get("name"), e.get("name"), v)
for holder in [e for e in xml.iter("feature") if vulkan(e)] + [e for e in xml.iter("extension") if "vulkan" in e.get("supported").split(",")]:
    for e in holder.iter("enum"):
        if e.get("extends") and vulkan(e):
            v = number(e, holder.get("number") or 0)
            if v is not None: put(e.get("extends"), e.get("name"), v)

skipped = []
def one(e):
    """A parameter's type for `extern service`."""
    if "*" in "".join(e.itertext()): return "u64"
    t = resolve(e.findtext("type"))
    return "u64" if t is None or dims(e) else t
functions = []
for c in used:
    e = commands[c]
    try:
        params = [(field(p.findtext("name")), one(p)) for p in e.findall("param") if vulkan(p)]
        functions.append((c, params, resolve(e.findtext("proto/type"))))
    except (KeyError, ValueError) as x: skipped.append(f"{c}: {x}")
for name in sorted(n for n in wanted if not re.search("Metal|Xlib|Wayland", n)):
    if name in types and types[name].get("category") == "struct":
        try: struct(name)
        except (KeyError, ValueError) as x: skipped.append(f"{name}: {x}")

out = ["/// Written by vk/gen.py from the Vulkan registry; do not edit. Pointers, handles and C strings are plain `u64`.",
       "/// Structures have Vulkan's layout and names in snake case, and start as zero with the right `s_type`.",
       "namespace vk", ""]
for name in order:
    size, align, fields = layouts[name]
    out.append(f"@repr(C) @derive(Copy)\npub struct {short(name)} {{")
    out += [f"    pub {f}: {ty} = {d}" for _, f, ty, d, _ in fields]
    out.append("}\n")
seen = set()
for enum in sorted(enums_used):
    ty = "i32" if enum == "VkResult" else "u64" if types.get(enum) is not None and types[enum].get("bitwidth") == "64" else "u32"
    if any(v >= 1 << 32 for v in values.get(enum, {}).values()) or enum in ("VkAccessFlagBits2", "VkPipelineStageFlagBits2", "VkFormatFeatureFlagBits2"): ty = "u64"
    for n, v in values.get(enum, {}).items():
        if n not in seen: seen.add(n); out.append(f"pub const {short(n)}: {ty} = {v}")
out.append("")
out.append("/// The functions' places in the table at `TABLE` (`open` in vk.blood fills it).")
for i, (c, _, _) in enumerate(functions): out.append(f"pub const AT_{snake(short(c)).upper()}: u64 = {i}")
out.append(f"pub const COUNT: u64 = {len(functions)}\n")
out.append("@target(os: \"windows\")\npub shareable extern service Api {")
for c, ps, r in functions:
    sig = ", ".join(["fp: u64"] + [f"{n}: {t}" for n, t in ps])
    out.append(f"    @indirect fn i_{snake(short(c))}({sig}){'' if r == '()' else ' -> ' + r};")
out.append("}\n\npub bundle Vk = { Api, std.Unsafe }\n")
for c, ps, r in functions:
    s = snake(short(c))
    out.append(f"@inline pub fn {s}({', '.join(f'{n}: {t}' for n, t in ps)}){'' if r == '()' else ' -> ' + r} needs {{ Vk }} {{ "
               f"Api.i_{s}({', '.join([f'entry(AT_{s.upper()})'] + [n for n, _ in ps])}) }}")
also = {}
for a, c in alias.items(): also.setdefault(c, []).append(a)
out.append("\n/// The names, in the order of the table. Behind a space, what older versions and extensions call it.\npub fn names() -> Vec<str> {\n    [")
out += [f'        "{" ".join([c] + also.get(c, []))}"' for c, _, _ in functions]
out.append("    ]\n}")
(HERE / "decl.blood").write_text("\n".join(out) + "\n", "utf8", newline="\n")

test = ["/// Written by vk/gen.py: the sizes the C compiler gives (vk/gen.py --check proves them against the header).", "namespace vk", "",
        'test "structures have Vulkan\'s sizes" {']
test += [f"    assert std.mem.size_of<{short(n)}>() == {layouts[n][0]}" for n in order] + ["}"]
(HERE / "decl_tests.blood").write_text("\n".join(test) + "\n", "utf8", newline="\n")
if "--check" in sys.argv:
    c = ["#define VK_NO_PROTOTYPES", "#define VK_ENABLE_BETA_EXTENSIONS", "#define VK_USE_PLATFORM_WIN32_KHR", "#include <windows.h>", "#include <vulkan/vulkan.h>", "#include <stddef.h>"]
    for n in order:
        c.append(f"_Static_assert(sizeof({n}) == {layouts[n][0]}, \"{n}\");")
        c += [f"_Static_assert(offsetof({n}, {m}) == {at}, \"{n}.{m}\");" for m, _, _, _, at in layouts[n][2]]
    c += [f"_Static_assert({n} == {v}{'ull' if v > 0x7fffffff else ''}, \"{n}\");" for en in sorted(enums_used) for n, v in values.get(en, {}).items() if "_2_" not in n]
    pathlib.Path(sys.argv[sys.argv.index("--check") + 1]).write_text("\n".join(c) + "\nint main(void){return 0;}\n")
print(len(order), "structures,", len(functions), "functions,", len(seen), "constants" + "".join("\n  skipped " + s for s in skipped))
