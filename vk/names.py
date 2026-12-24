#!/usr/bin/env python3
"""Writes vk/names.blood: what vulkan.hpp's to_string calls the values that log lines name, from the registry.

    python vk/names.py path/to/vk.xml [path/to/vulkan_to_string.hpp, to compare the names with]"""
import pathlib, re, sys, xml.etree.ElementTree as ET
xml = ET.parse(sys.argv[1]).getroot()
def vulkan(e): return "vulkan" in (e.get("api") or "vulkan").split(",")
tags = {t.get("name") for t in xml.find("tags")}
# (enumeration, start of its values' names, C++'s type, Blood's function, what it is)
ENUMS = [("VkResult", "VK_", "Result", "result_text", "i32"), ("VkFormat", "VK_FORMAT_", "Format", "format_name", "u32"),
         ("VkImageType", "VK_IMAGE_TYPE_", "ImageType", "image_type_name", "u32"),
         ("VkDeviceFaultAddressTypeKHR", "VK_DEVICE_FAULT_ADDRESS_TYPE_", "DeviceFaultAddressTypeKHR", "fault_address_name", "u32"),
         ("VkPipelineStageFlagBits", "VK_PIPELINE_STAGE_", "PipelineStageFlagBits", "pipeline_stage_name", "u32")]
FLAGS = [("VkImageCreateFlagBits", "VK_IMAGE_CREATE_", "ImageCreateFlags", "image_create_names", "u32"),
         ("VkImageUsageFlagBits", "VK_IMAGE_USAGE_", "ImageUsageFlags", "image_usage_names", "u32"),
         ("VkFormatFeatureFlagBits2", "VK_FORMAT_FEATURE_2_", "FormatFeatureFlags2", "format_feature_names", "u64")]


def number(e, ext):
    if e.get("alias"): return None
    if e.get("bitpos"): return 1 << int(e.get("bitpos"))
    if e.get("value"): return int(re.sub("U?L*$", "", e.get("value")), 0)
    v = 1000000000 + (int(e.get("extnumber") or ext) - 1) * 1000 + int(e.get("offset"))
    return -v if e.get("dir") == "-" else v


def values(enum):
    found = {}
    for block in xml.iter("enums"):
        if block.get("name") == enum:
            for e in block.findall("enum"):
                if vulkan(e): found.setdefault(number(e, 0), e.get("name"))
    for holder in [e for e in xml.iter("feature") if vulkan(e)] + [e for e in xml.iter("extension") if "vulkan" in e.get("supported").split(",")]:
        for e in holder.iter("enum"):
            if e.get("extends") == enum and vulkan(e): found.setdefault(number(e, holder.get("number") or 0), e.get("name"))
    found.pop(None, None)
    return found


def called(name, start, enum):
    words = name.removeprefix(start).split("_")
    if "BIT" in words: words.remove("BIT")
    if "BIT2" in words: words.remove("BIT2")
    tag = words.pop() if words[-1] in tags else ""
    return "".join(re.sub("[A-Za-z]+", lambda m: m[0][0] + m[0][1:].lower(), w) for w in words) + ("" if tag and enum.endswith(tag) else tag)


out = ['''/// Written by vk/names.py from the Vulkan registry; do not edit. What the C++ library vulkan.hpp calls values, as the
/// original's log lines have them.
namespace vk

priv fn unknown_name(v: u32) -> str { "invalid ( ${std.text.fmt_hex_u64(v.to_u64(), 1)} )" }
priv fn names_of(v: u64, bits: [u64], names: [str]) -> str {
    let all: Vec<str> = []
    for i in 0..bits.len() { if v & bits[i] != 0 { all.push(names[i].clone()) } }
    if all.is_empty() { "{}" } else { "{ ${std.text.join(all, " | ")} }" }
}
''']
theirs = pathlib.Path(sys.argv[2]).read_text("utf8") if len(sys.argv) > 2 else None
def compare(of, mine):
    if theirs is None: return
    body = re.search(r"to_string\( " + of + r" value \)\s*\{(.*?)\n  \}", theirs, re.S).group(1)
    have = re.findall(r'(?:::e(\w+)\s*: return "(\w+)"|result \+= " (\w+) \|")', body)
    have = [b or c for _, b, c in have]
    if have != mine and sorted(have) != sorted(mine): sys.exit(f"{of}: not the header's: {sorted(set(have) ^ set(mine))}")
    if have != mine and of.endswith(("Flags", "Flags2")): sys.exit(f"{of}: another order than the header's: {have} {mine}")
for enum, start, of, function, kind in ENUMS:
    all = {v: called(n, start, enum) for v, n in values(enum).items()}
    compare(of, list(all.values()))
    out.append(f"pub fn {function}(v: {kind}) -> str {{\n    match v {{\n" + "".join(f'        {v} => "{n}",\n' for v, n in all.items()) +
               f"        _ => unknown_name({'std.i32.cast_unsigned(v)' if kind == 'i32' else 'v'}),\n    }}\n}}\n")
for enum, start, of, function, kind in FLAGS:
    all = [(v, called(n, start, enum)) for v, n in values(enum).items() if v and v & (v - 1) == 0]
    compare(of, [n for _, n in all])
    out.append(f"pub fn {function}(v: {kind}) -> str {{\n    names_of(v{'.to_u64()' if kind == 'u32' else ''},\n        [" + ", ".join(f"{v:#x}" for v, _ in all) + "],\n        [" +
               ", ".join(f'"{n}"' for _, n in all) + "])\n}\n")
(pathlib.Path(__file__).resolve().parent / "names.blood").write_text("\n".join(out), "utf8", newline="\n")
