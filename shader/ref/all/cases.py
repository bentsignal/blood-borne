"""Inputs for a shader of the game that was never seen in play: everything the recompiler reads besides the code. What
the shader's header says is taken from there (registers, which descriptors lie where, the vertex's inputs), the kind of
each texture from the compiler's description behind the code. The rest is what the captured shaders have (`plain`), or
drawn at random from what the hardware knows (`mixed`)."""
import struct

from game import CS, ES, GS, HS, LS, PS, VS

ARENA = 0x30_0000_0000
FETCH, VERTICES, EXTENDED, IMAGES, SAMPLERS, CONSTANTS, INTERNAL, TESSELLATION, OTHER = (
    ARENA + 0x1000 * i for i in range(1, 10))
PROGRAM = ARENA + 0x100000
DATA = 0x31_0000_0000

# Slots of the user data (Sony's ShaderInputUsageType).
RESOURCE, SAMPLER, CONSTANT, VERTEX, RW = 0, 1, 2, 3, 4
SUB_FETCH, T_RESOURCES, T_INTERNAL, T_SAMPLERS, T_CONSTANTS, T_VERTICES, T_STREAMOUT, T_RW, T_GLOBAL, T_EXTENDED = range(0x12, 0x1C)

# (data format, number format): what images, buffers and render targets can have.
WHOLE = (0, 1, 4, 5)
IMAGE_FORMATS = ([(d, n) for d in (1, 2, 3, 5, 10, 12) for n in WHOLE] + [(d, 7) for d in (2, 5, 12, 4, 11, 14, 6, 7)] +
                 [(d, n) for d in (4, 11, 14) for n in (4, 5)] + [(9, 0), (9, 4), (8, 0), (1, 9), (3, 9), (10, 9), (16, 0),
                  (17, 0), (18, 0), (19, 0), (20, 0), (34, 7)] + [(d, n) for d in (35, 36, 37, 41) for n in (0, 9)] +
                 [(38, 0), (38, 1), (39, 0), (39, 1), (40, 7), (40, 10), (10, 2), (10, 3), (5, 6), (12, 10)])
BUFFER_FORMATS = ([(d, n) for d in (1, 2, 3, 5, 10, 12) for n in (0, 1, 2, 3, 4, 5)] + [(d, 7) for d in (2, 5, 12, 4, 11, 13, 14, 6)] +
                  [(d, n) for d in (4, 11, 13, 14) for n in (4, 5)] + [(9, n) for n in (0, 1, 2, 3, 4)] + [(6, 7), (7, 7), (8, 0), (5, 6)])
VERTEX_FORMATS = {1: [(4, 7), (4, 4), (1, 0), (2, 7), (2, 0)], 2: [(11, 7), (5, 7), (5, 0), (5, 1), (5, 3), (3, 0)],
                  3: [(13, 7), (14, 7), (10, 0), (6, 7)], 4: [(10, 0), (10, 1), (10, 4), (12, 1), (12, 7), (14, 7), (9, 1), (10, 2), (12, 3), (12, 5)]}
TARGETS = [((10, 0), 0, (4, 5, 6, 7)), ((6, 7), 0, (4, 5, 6, 0)), ((12, 7), 0, (4, 5, 6, 7)), ((10, 9), 0, (4, 5, 6, 7)),
           ((10, 0), 0, (6, 5, 4, 7)), ((5, 7), 0, (4, 5, 0, 0)), ((4, 7), 0, (4, 0, 0, 0))]
MORE_TARGETS = TARGETS + [((14, 7), 0, (4, 5, 6, 7)), ((10, 4), 0, (4, 5, 6, 7)), ((10, 5), 0, (4, 5, 6, 7)), ((2, 7), 0, (4, 0, 0, 0)),
                          ((1, 0), 0, (4, 0, 0, 0)), ((1, 0), 0, (0, 0, 0, 4)), ((9, 0), 0, (4, 5, 6, 7)), ((9, 0), 0, (6, 5, 4, 7)), ((10, 9), 0, (6, 5, 4, 7)),
                          ((11, 7), 0, (4, 5, 0, 0)), ((12, 4), 1, (4, 5, 6, 7)), ((12, 5), 2, (4, 5, 6, 7)), ((10, 5), 4, (4, 5, 6, 7)),
                          ((12, 5), 5, (4, 5, 6, 7)), ((4, 4), 6, (4, 0, 0, 0)), ((10, 0), 3, (4, 5, 6, 7)), ((10, 0), 7, (7, 6, 5, 4)), ((3, 1), 0, (4, 5, 0, 0))]
D1, D2, D3, CUBE, D1A, D2A, MS, MSA = range(8, 16)
# The compiler's kinds of resource, as image types.
KINDS = {1: D1, 2: D2, 3: D3, 4: CUBE, 5: D1A, 6: D2A, 8: MS, 9: MSA, 13: D1, 14: D2, 15: D3, 16: D1A, 17: D2A}
SECTIONS = ('meta', 'code', 'profile', 'runtime', 'binding', 'userdata', 'memory')

# That of the PC the captures come from, and the places of what differs elsewhere.
PROFILE = [32768, 32768, 49152, 67072, 32, 16, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 1,
           0, 1, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1]


def resources(shader):
    """{register of the shader's language: (kind, stride)} of what is read, and of what is written."""
    read, written = {}, {}
    r = shader.reflection
    if len(r) < 52:
        return read, written
    n, = struct.unpack_from('<I', r)
    if n > 100 or 28 + n * 24 > len(r):
        return read, written
    for i in range(n):
        register, stride, kind = struct.unpack_from('<3I', r, 28 + i * 24)
        kind &= 0xFF
        if kind != 0x16:
            (written if 12 <= kind < 0x16 else read).setdefault(register, (kind, stride))
    return read, written


class Maker:
    def __init__(self, shader, rng, plain):
        self.s, self.rng, self.plain = shader, rng, plain
        self.read, self.written = resources(shader)
        self.memory = {}

    def chance(self, p):
        return not self.plain and self.rng.random() < p

    def put(self, at, words):
        for i, w in enumerate(words):
            self.memory[at + i * 4] = w & 0xFFFFFFFF

    # Descriptors

    def buffer(self, stride=None, formats=BUFFER_FORMATS, records=None):
        r = self.rng
        if self.chance(0.02):
            return [0, 0, 0, 0]
        stride = stride or 16
        if self.chance(0.25):
            stride = r.choice([0, 1, 2, 4, 8, 12, 16, 20, 24, 32, 64, 1024, 0x3FFF])
        data, number = (4, 7) if self.plain else r.choice(formats)
        records = records if records is not None else r.choice([1, 16, 0x400, 0x4000, 0x100000]) if not self.plain else 0x400
        select = (4, 5, 6, 7)
        if self.chance(0.2):
            select = [r.choice([0, 1, 4, 5, 6, 7]) for _ in range(4)]
        w3 = sum(c << i * 3 for i, c in enumerate(select)) | number << 12 | data << 15 | 1 << 25
        w1 = stride << 16
        if self.chance(0.08):
            w1 |= 1 << 31
            w3 |= r.randrange(4) << 19 | r.randrange(4) << 21
        if self.chance(0.04):
            w3 |= 1 << 23
        at = DATA + r.randrange(1 << 20) * (r.choice([1, 4, 16]) if not self.plain else 256)
        return [at & 0xFFFFFFFF, at >> 32 | w1, records, w3]

    def image(self, kind, storage=False):
        r = self.rng
        if self.chance(0.03):
            return [0] * 8
        kind = KINDS.get(kind, D2)
        if self.chance(0.3):
            kind = r.randrange(8, 16)
        data, number = (10, 0) if self.plain else r.choice(IMAGE_FORMATS)
        if storage and not self.plain and r.random() < 0.7:
            data, number = r.choice(IMAGE_FORMATS[:40])
        if self.chance(0.25):
            data, number = r.choice([(4, 7), (2, 0)])
        select = (4, 5, 6, 7)
        if self.chance(0.25):
            select = [r.choice([0, 1, 4, 5, 6, 7]) for _ in range(4)]
        at = DATA >> 8 | r.randrange(1 << 16)
        base, last = (0, 8) if self.plain else sorted((r.randrange(12), r.randrange(12)))
        depth = {D3: 31, D2A: 3, D1A: 3, CUBE: 0, MSA: 3}.get(kind, 0)
        return [at & 0xFFFFFFFF, at >> 32 | data << 20 | number << 26, 1023 | 511 << 14,
                sum(c << i * 3 for i, c in enumerate(select)) | base << 12 | last << 16 | 14 << 20 | kind << 28, depth | 1023 << 13, depth << 13, 0, 0]

    def sampler(self):
        w = [0x92, 0xFFF000, 0x5000000, 0x80000000]
        if not self.plain:
            w[0] = self.rng.getrandbits(32)
        return w

    def resource(self, register, written=False):
        kind, stride = (self.written if written else self.read).get(register, (None, 0))
        return kind, stride

    # Tables

    def user_data(self):
        """The user data's 16 words and more behind a pointer; fills the tables."""
        words = [0] * 64
        for kind, register, at, flags in self.s.slots:
            if kind == RESOURCE or kind == RW:
                what, stride = self.resource(register, kind == RW)
                value = self.image(what, kind == RW) if flags & 2 else self.buffer(stride)
            elif kind == SAMPLER:
                value = self.sampler()
            elif kind == CONSTANT:
                value = self.tess_constants() if register == 19 and self.s.type in (HS, VS) else \
                    self.buffer(16, records=None if not self.plain else 0x40)
            elif kind == VERTEX:
                value = self.buffer(16)
            elif kind == SUB_FETCH:
                value = self.pointer(self.fetch_shader())
            elif kind == T_VERTICES:
                value = self.pointer(self.vertices())
            elif kind == T_EXTENDED:
                value = self.pointer(EXTENDED)
            elif kind == T_RESOURCES:
                value = self.pointer(self.table(IMAGES, 8, lambda i: self.of_table(i)))
            elif kind == T_RW:
                value = self.pointer(self.table(OTHER, 8, lambda i: self.of_table(i, True)))
            elif kind == T_SAMPLERS:
                value = self.pointer(self.table(SAMPLERS, 4, lambda i: self.sampler()))
            elif kind == T_CONSTANTS:
                value = self.pointer(self.table(CONSTANTS, 4, lambda i: self.buffer(16)))
            elif kind in (T_GLOBAL, T_INTERNAL):
                value = self.pointer(self.table(INTERNAL, 4, lambda i: self.buffer(4)))
            else:
                value = [self.rng.getrandbits(12)]
            words[at:at + len(value)] = value
        self.put(EXTENDED, words[16:])
        return words[:16]

    def of_table(self, register, written=False):
        kind, stride = self.resource(register, written)
        if kind is None and register not in (self.written if written else self.read):
            return self.image(2, written)
        return self.image(kind, written) if kind in KINDS else self.buffer(stride) + [0] * 4

    def pointer(self, at):
        return [0, 0] if self.chance(0.01) else [at & 0xFFFFFFFF, at >> 32]

    def table(self, at, size, make):
        for i in range(40 if size == 8 else 24):
            self.put(at + i * size * 4, make(i))
        return at

    def tess_constants(self):
        r = self.rng
        stride, patches, points = (128, 15, 1) if self.plain else (r.choice([16, 32, 64, 128, 144]), r.randrange(1, 40), r.randrange(1, 5))
        cp = stride if not self.chance(0.1) else r.choice([0, 16, 48, 128])
        base = 0 if not self.chance(0.2) else points * stride * patches
        self.put(TESSELLATION, [stride, cp, patches, base, 0x60, base + points * cp * patches, points * cp, 0x44000000, 0])
        return [TESSELLATION & 0xFFFFFFFF, TESSELLATION >> 32 | 0x100000, 3, 0x20077FAC]

    # The vertex's inputs

    def fetch_shader(self):
        """As the driver writes it: loads of the descriptors, six at a time, then of the attributes."""
        r, code = self.rng, []
        if self.chance(0.1):
            code.append(0x4A000000 | r.choice([4, 5, 10]))  # v_add_i32 v0, vcc, s?, v0
        if self.chance(0.1):
            code.append(0x4A060600 | r.choice([4, 5, 11]))  # and v3, the instance
        inputs = self.s.semantics
        for first in range(0, len(inputs), 6):
            some = inputs[first:first + 6]
            for i in range(len(some)):
                code.append(0xC0800300 | (16 + i * 4) << 15 | (first + i) * 4)
            code.append(0xBF8C007F)
            for i, (_, vgpr, size, _) in enumerate(some):
                index = r.choice([0, 0, 0, 1, 2, 3]) if not self.plain else 0
                offset = r.choice([0, 0, 0, 4, 12]) if not self.plain else 0
                if self.chance(0.05):  # tbuffer_load_format with formats of its own
                    data, number = r.choice(VERTEX_FORMATS[size])
                    code.append(0xE8002000 | (size - 1) << 16 | data << 19 | number << 23 | offset)
                else:
                    code.append(0xE0002000 | (size - 1) << 18 | offset)
                code.append(0x80000000 | (4 + i) << 16 | vgpr << 8 | index)
        code += [0xBF8C0000, 0xBE802000]
        self.put(FETCH, code)
        return FETCH

    def vertices(self):
        r = self.rng
        for i, (_, _, size, _) in enumerate(self.s.semantics):
            formats = VERTEX_FORMATS.get(size, [(14, 7)])
            v = self.buffer(44, [formats[0]] if self.plain else formats if r.random() < 0.8 else BUFFER_FORMATS)
            if self.plain:
                data, number = formats[0]
                v[3] = v[3] & ~(0x7F << 12) | number << 12 | data << 15
            self.put(VERTICES + i * 16, v)
        return VERTICES

    # The registers

    def runtime(self):
        s, r = self.s, self.rng
        a, b = s.rsrc1, s.rsrc2
        hw, sw = self.stages()
        vgprs = ((a & 63) + (s.type != CS)) * 4
        inputs = a >> 24 & 3
        if s.type in (VS, ES, LS):
            inputs = r.choice([0, 3, 3, 1, 2]) if not self.plain else 3
            if s.domain:
                inputs = 2 if self.plain else r.choice([2, 3])
        w = [sw, hw, a >> 16 & 3, a >> 18 & 3, a >> 12 & 3, a >> 14 & 3, b >> 1 & 31, inputs, vgprs]
        if self.chance(0.05):
            w[2:6] = [r.randrange(4) for _ in range(4)]
        if sw == 3:
            w += [r.choice([0, 1, 1, 2]), r.choice([0, 1]), *((0, 0) if not self.chance(0.03) else (r.randrange(16), r.randrange(16))),
                  int(self.chance(0.1))] if not self.plain else [0] * 5
        elif sw == 1:
            config = s.regs[0]
            points = [s.regs[3], s.regs[4]] if not self.chance(0.3) else [r.randrange(1, 5), r.randrange(1, 5)]
            w += [0, *[p if 0 < p <= 32 else 1 for p in points], config & 3 if not self.chance(0.1) else r.randrange(3), b >> 7 & 1, 0, 0]
        elif sw == 2:
            w += [0, 2, 2, 0] if self.plain else [0, r.randrange(3), r.randrange(4), r.randrange(4)]
        if hw == 5:
            w.append(s.regs[1] if self.plain or r.random() < 0.7 else 64)
        elif hw == 3:
            w.append(s.regs[1])
        elif hw == 1:
            w += self.outputs(s.regs[2])
            w += [int(self.chance(0.1)), int(self.chance(0.2)), r.randrange(64) if self.chance(0.12) else 0,
                  int(r.random() < 0.4) if not self.plain else 0]
        elif hw == 2:
            w += self.outputs(s.copy_regs[8])
            items = s.regs[3]
            w += [1 if not self.chance(0.2) else 4, s.regs[7], s.from_export if not self.chance(0.1) else r.choice([0x1C, 0x3C, 0x20]), items,
                  4 if self.plain else r.choice([1, 2, 4, 4, 12, 17, 19, 6, 10])]
            w += [s.regs[1] & 0x3F] * 4 + [3, s.hash & 0xFFFFFFFF, s.hash >> 32, len(s.copy)] + s.copy
        elif hw == 0:
            w += self.fragment()
        elif hw == 6:
            w += [(b >> 15 & 511) * 512, *[x or 1 for x in s.regs[:3]], b >> 7 & 1, b >> 8 & 1, b >> 9 & 1]
        return w

    def outputs(self, control):
        r = self.rng
        if self.chance(0.1):
            control = r.getrandbits(26) if r.random() < 0.5 else control | 1 << 22 | r.getrandbits(4)
        maps, n = [], 0
        if control >> 21 & 1:
            maps += [control >> 16 & 1, 2 if control >> 17 & 1 else 4 if control >> 25 & 1 else 0,
                     3 if control >> 20 & 1 else 5 if control >> 18 & 1 else 0, 6 if control >> 19 & 1 else 0]
            n += 1
        for k in range(2):
            if control >> 22 + k & 1:
                maps += [15 + i if control >> i & 1 else 7 + i if control >> 8 + i & 1 else 0 for i in range(k * 4, k * 4 + 4)]
                n += 1
        return [n] + maps + [0] * (12 - len(maps))

    def fragment(self):
        s, r = self.s, self.rng
        depth, colors, ena, addr, control, bary, shader_control = s.regs[:7]
        count = control & 63 if not self.chance(0.02) else r.randrange(64)
        w = [ena, addr, count]
        odd = r.randrange(32) if self.chance(0.2) else None
        for i in range(32):
            if i >= count:
                w += [0, 0, 0, 0]
            elif i == odd:
                w += [r.choice([i, 0, 5]), r.randrange(2), r.randrange(2), r.randrange(4)]
            else:
                w += [min(i + (1 if self.shift else 0), 31), 0, 0, 0]
        for i in range(8):
            export = colors >> i * 4 & 15
            if export == 0 or self.chance(0.05):
                w += [0] * 9
                continue
            (data, number), conversion, swizzle = ((12, 7), 0, (4, 5, 6, 7)) if self.plain else r.choice(MORE_TARGETS)
            w += [data, number, conversion, export if not self.chance(0.01) else r.randrange(1, 10), int(self.chance(0.1)), *swizzle]
        mask = shader_control & 1 | (shader_control >> 1 & 1 | shader_control >> 2 & 1) << 1 | (shader_control >> 8 & 1) << 2 | (shader_control >> 7 & 1) << 3
        samples = r.choice([1, 2, 4, 8]) if not self.plain else 1
        w += [depth, samples if ena >> 14 & 1 else 1, mask, bary >> 24 & 1, int(self.chance(0.1)), int(self.chance(0.1)),
              int(self.chance(0.4))]
        return w

    def stages(self):
        t = self.s.type
        if t == VS:
            return (1, 2) if self.s.domain else (1, 3)
        return {PS: (0, 0), GS: (2, 4), CS: (6, 5), ES: (3, 3), LS: (5, 3), HS: (4, 1)}[t]

    def make(self):
        s, r = self.s, self.rng
        self.shift = self.chance(0.2)
        hw, sw = self.stages()
        user = self.user_data()
        profile = list(PROFILE)
        if self.chance(0.3):  # another graphics card
            for _ in range(r.randrange(1, 6)):
                profile[r.randrange(6, len(profile))] ^= 1
        meta = [hw, sw, s.hash & 0xFFFFFFFF, s.hash >> 32, 0, PROGRAM & 0xFFFFFFFF, PROGRAM >> 32, 0, int(self.chance(0.1)), int(not self.chance(0.05))]
        binding = [0, 0, 0] if self.plain else r.choice([[0, 0, 0], [4, 2, 0], [21, 5, 0], [17, 7, 3]])
        code = s.code
        return pack(meta, code, profile, self.runtime(), binding, user, areas(self.memory))


def areas(memory):
    out, start, last = [0], None, None
    for at in sorted(memory):
        if last is None or at != last + 4:
            out += [at & 0xFFFFFFFF, at >> 32, 0]
            start = len(out) - 1
            out[0] += 1
        out.append(memory[at])
        out[start] += 1
        last = at
    return out


def pack(*parts):
    """One case: its length, then its sections as in the golden files."""
    words = [0x48534242, 1, len(parts)]
    for name, part in zip(SECTIONS, parts):
        words += struct.unpack('<4I', name.encode().ljust(16, b'\0'))
        words.append(len(part))
        words += part
    return struct.pack(f'<{len(words) + 1}I', len(words), *words)
