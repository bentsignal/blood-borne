"""The game's shader binaries: every one in the shader archives and in the programs, once each, with what their
headers say. Sony's compiler writes `Shdr`, the registers the driver sets, which descriptors are in the user data,
the vertex's inputs, then the code, which ends in `OrbShdr`, its length and its hash."""
import hashlib
import struct
import zlib
from pathlib import Path

VS, PS, GS, CS, ES, LS, HS = 1, 2, 3, 4, 5, 6, 7
NAMES = {VS: 'vertex', PS: 'pixel', GS: 'geometry', CS: 'compute', ES: 'export', LS: 'local', HS: 'hull'}


def archive(data):
    """(name, bytes) of a BND4's files."""
    count, size = struct.unpack_from('<I', data, 0xC)[0], struct.unpack_from('<Q', data, 0x20)[0]
    wide = data[0x30]
    for i in range(count):
        e = 0x40 + i * size
        length, offset, name = struct.unpack_from('<Q', data, e + 8)[0], *struct.unpack_from('<I4xI', data, e + 0x18)
        end = name
        if wide:
            while data[end:end + 2] != b'\0\0':
                end += 2
            text = data[name:end].decode('utf-16le')
        else:
            text = data[name:data.index(b'\0', name)].decode('shift-jis', 'replace')
        yield text, data[offset:offset + length]


def words(data, at, n):
    return list(struct.unpack_from(f'<{n}I', data, at))


class Shader:
    """`at` is where `Shdr` is."""

    def __init__(self, data, at, name):
        self.name = name
        self.type = data[at + 8]
        # The compiler's own header before it says what the shader was written as: a domain shader is a vertex shader here.
        self.domain = data[at - 0x24 + 12] == 5
        common = at + 16
        first = words(data, common, 2)
        self.srt, slots = first[0] >> 23 & 1, first[0] >> 24
        r = words(data, common + 8, 24)
        code = common + r[0]
        self.rsrc1, self.rsrc2 = r[2], r[3]
        self.inputs = self.exports = 0
        self.copy = None
        self.regs = r[4:]
        if self.type == VS:
            self.inputs, self.exports = r[7] & 0xFF, r[7] >> 8 & 0xFF
            rest = common + 8 + 8 * 4
        elif self.type == PS:
            self.inputs, rest = r[12] & 0xFF, common + 8 + 13 * 4
        elif self.type == CS:
            rest = common + 8 + 8 * 4
        elif self.type == ES:
            self.inputs, rest = r[4] & 0xFF, common + 8 + 6 * 4
        elif self.type == LS:
            self.inputs, rest = r[4] & 0xFF, common + 8 + 6 * 4
        elif self.type == HS:
            rest = code - slots * 4
        else:
            rest = None
        self.rest = data[common + 8 + 16:code]
        self.slots = [tuple(data[rest + i * 4:rest + i * 4 + 4]) for i in range(slots)] if rest else []
        at2 = rest + slots * 4 if rest else 0
        self.semantics = []
        if self.type in (VS, ES, LS):
            self.semantics = [tuple(data[at2 + i * 4:at2 + i * 4 + 4]) for i in range(self.inputs)]
            at2 += self.inputs * 4
            self.export_semantics = [tuple(data[at2 + i * 2:at2 + i * 2 + 2]) for i in range(self.exports)]
        elif self.type == PS:
            self.semantics = [struct.unpack_from('<H', data, at2 + i * 2)[0] for i in range(self.inputs)]
        self.code, self.hash, end = program(data, code)
        if self.type == GS:
            # Behind its descriptors is the vertex shader that copies what it wrote, with a header of its own.
            rest = common + 14 * 4
            self.slots = [tuple(data[rest + i * 4:rest + i * 4 + 4]) for i in range(slots)]
            self.copy_regs = words(data, rest + slots * 4, 10)
            self.copy, self.copy_hash, end = program(data, common + self.copy_regs[2])
        self.reflection = data[end:end + 0x4000]

    def key(self):
        return hashlib.sha1(repr((self.type, self.domain, self.code, self.copy, self.rsrc1, self.rsrc2, self.rest)).encode()).digest()


def program(data, at):
    """The words the driver finds as the code, its hash, and where all of it ends."""
    end = data.index(b'OrbShdr', at)
    length = struct.unpack_from('<I', data, end + 8)[0] >> 8
    return words(data, at, length // 4), struct.unpack_from('<Q', data, end + 16)[0], end + 28


def all_shaders(game):
    """Distinct ones: {key: Shader}; how many there were by source; how many hashes, the driver's names for them."""
    found, counts, hashes = {}, {}, set()
    sources = []
    for path in sorted((game / 'dvdroot_ps4' / 'shader').glob('*.dcx')):
        for name, body in archive(zlib.decompress(path.read_bytes()[0x4C:])):
            sources.append((path.name, name, body))
    for path in [game / 'eboot.bin', *sorted((game / 'sce_module').iterdir())]:
        sources.append((path.name, '', path.read_bytes()))
    exported = {}  # what a vertex shader hands to a geometry shader, by the name without VS_ and GS_
    for where, name, body in sources:
        at = body.find(b'Shdr\x07\x00')
        while at >= 0:
            # A program is long: only what is around it.
            start = at - 0x24
            s = Shader(body[start:start + (1 << 20)], 0x24, f'{where}:{name or hex(at)}')
            hashes.add(s.hash)
            if s.type == ES:
                exported[name[2:].rsplit('.')[0]] = s.regs[1]
            counts[where] = counts.get(where, 0) + 1
            found.setdefault(s.key(), s)
            at = body.find(b'Shdr\x07\x00', at + 4)
    for s in found.values():
        # Too much does no harm.
        s.from_export = exported.get(s.name.split(':', 1)[1][2:].rsplit('.')[0], 0x80)
    return found, counts, len(hashes)


if __name__ == '__main__':
    import collections
    import sys
    found, counts, hashes = all_shaders(Path(sys.argv[1]))
    kinds = collections.Counter('domain' if s.domain else NAMES[s.type] for s in found.values())
    print(sum(counts.values()), counts)
    print(f'{hashes} hashes, {len(found)} distinct, {len({(s.type, tuple(s.code)) for s in found.values()})} by code alone:', dict(kinds))
