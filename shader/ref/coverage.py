#!/usr/bin/env python3
"""What the golden shaders use: python coverage.py GOLDEN [gcn|ir|spirv|small|flags]
gcn: the game's instructions by the C++ function group that translates them; ir: the program's opcodes
after translation, after all stages, and how often a stage changes something; small: the smallest shaders."""
import array, collections, os, re, sys
here = os.path.dirname(os.path.abspath(__file__))
golden, what = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else 'gcn'

def names(path, namespace=None):
    text = open(os.path.join(here, '..', path)).read()
    if namespace: text = text[text.index('namespace ' + namespace + '\n'):]
    return re.findall(r'"(\w*)"', re.search(r'pub const NAME: [^=]*= \[(.*?)\]', text, re.S).group(1))
def consts(path, namespace):
    text = open(os.path.join(here, '..', path)).read()
    text = text[text.index('namespace ' + namespace + '\n'):]
    end = text.find('\nnamespace ', 5)
    return {int(v): k for k, v in re.findall(r'pub const (\w+): u32 = (\d+)$', text[:end], re.M)}
def load(path):
    w = array.array('I'); w.frombytes(open(path, 'rb').read()); at = 3; r = {}; order = []
    for _ in range(w[2]):
        n = w[at:at + 4].tobytes().rstrip(b'\0').decode(); l = w[at + 4]
        r[n] = w[at + 5:at + 5 + l]; order.append(n); at += 5 + l
    return r, order
def ir_ops(w):
    """(opcode, flags, arguments) of each instruction of an image (image.blood)."""
    insts, blocks, post, nodes = w[0], w[1], w[2], w[3]; at = 5
    for _ in range(blocks): at += 7 + w[at + 2] + w[at + 3]
    at += post + nodes * 7
    for _ in range(insts):
        phi = w[at] == PHI; n = w[at + 7]
        yield w[at], w[at + 1], n
        at += 9 + n * (4 if phi else 3) + w[at + 8] * 2
IR = names('gen_op.blood'); PHI = IR.index('Phi')
GCN = names('gen_gcn.blood'); CATEGORY = consts('gen_gcn.blood', 'shader.gcn.category')
STAGE = consts('gen_enum.blood', 'shader.stage'); SW = consts('gen_enum.blood', 'shader.sw')
gcn, first, last, changed, sizes = collections.Counter(), collections.Counter(), collections.Counter(), collections.Counter(), []
gcn_shaders, first_shaders, last_shaders, count, category, stages = collections.Counter(), collections.Counter(), collections.Counter(), 0, {}, collections.Counter()
for name in sorted(os.listdir(golden + '/stages')):
    s, order = load(golden + '/stages/' + name); count += 1
    d = s['decode']; ops = []
    for i in range(d[0]):
        at = 1 + i * 69
        ops.append(d[at]); category[d[at]] = CATEGORY[d[at + 3]]
    gcn.update(ops); gcn_shaders.update(set(ops))
    list_ = [s['stages'][i:i + 4] for i in range(0, len(s['stages']), 4)]
    for a, b in zip(list_, list_[1:]): changed[b[0]] += list(a[1:]) != list(b[1:])
    f = [o for o, _, _ in ir_ops(s['ir.0'])]; l = [o for o, _, _ in ir_ops(s[order[list_[-1][1]]])]
    first.update(f); first_shaders.update(set(f)); last.update(l); last_shaders.update(set(l))
    stage = SW[load(golden + '/shaders/' + name.replace('.stages', '.shader'))[0]['meta'][1]]; stages[stage] += 1
    sizes.append((len(l), len(ops), stage, name, sorted({IR[o] for o in l}), sorted({GCN[o] for o in ops})))
print(count, 'shaders:', dict(stages))
if what == 'gcn':
    by = collections.defaultdict(list)
    for o, n in gcn.most_common(): by[category[o]].append(f'{GCN[o]} {gcn_shaders[o]}')
    for c, l in by.items(): print(f'\n{c}: {len(l)} opcodes (name, shaders with it)\n' + ', '.join(l))
elif what == 'ir':
    print('\nafter translation:', len(first), 'opcodes\n' + ', '.join(f'{IR[o]} {first_shaders[o]}' for o, _ in first.most_common()))
    print('\nat the end:', len(last), 'opcodes\n' + ', '.join(f'{IR[o]} {last_shaders[o]}' for o, _ in last.most_common()))
    print('\nstages that change something:', ', '.join(f'{n} {changed[i]}' for i, n in sorted(STAGE.items())))
elif what == 'small':
    for x in sorted(sizes)[:int(sys.argv[3]) if len(sys.argv) > 3 else 6]: print(x)
