#!/usr/bin/env python3
"""All shaders of the game through both recompilers, with made-up inputs:
  python run.py GAME OUT [--mixed N] [--seed N] [--only TEXT] [--broken N] [--jobs N] [--no-plain] [--alone]
                [--validate]
GAME is the game's folder, OUT one outside the repository: it gets the cases that differ (nothing else of the game stays)
and results.json. Each shader gets one plain input and N mixed ones; --broken adds N with damaged code, tables or copy shader each.
--alone runs only Blood: whatever it is given must end in words or a refusal, never in a trap (the C++ hangs on much of it).
--validate runs spirv-val on what is equal in both.
Needs out/bin/bb-shader-ref.exe (ref/build.sh) and out/bin/shader-test.exe (test.sh)."""
import argparse
import array
import collections
import json
import os
import random
import re
import shutil
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from cases import Maker  # noqa: E402
from game import NAMES, all_shaders  # noqa: E402

BLOOD = Path(__file__).resolve().parents[3]
ENDLESS = ('cfg: code without an end', 'cfg: a branch', 'ssa: a loop from the first')
FIELDS = ('words', 'spirv', 'info', 'runtime', 'binding', 'walker', 'flat')
PATIENCE = 3  # seconds for one case


def through(program, pack, count, keep=None):
    """One result for each case: ['ok', ...], ['no', text], or what ended the program there. It is started again behind that."""
    results = []
    env = dict(os.environ, PATH=str(BLOOD / 'out/bin') + os.pathsep + CLANG + os.pathsep + os.environ['PATH'])
    while len(results) < count:
        p = subprocess.Popen([str(BLOOD / 'out/bin' / program), '--cases', str(pack), '--from', str(len(results)), *([str(keep)] if keep else [])],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, text=True, errors='replace')
        last, hung, over = [time.monotonic()], [False], threading.Event()

        def watch():
            while not over.wait(1):
                if time.monotonic() - last[0] > PATIENCE:
                    hung[0] = True
                    p.kill()
                    return
        threading.Thread(target=watch, daemon=True).start()
        said, trap = collections.deque(maxlen=8), ''
        for line in p.stdout:
            word = line.split(' ', 2)
            if len(word) > 2 and word[0] == str(len(results)) and word[1] in ('ok', 'no'):
                last[0] = time.monotonic()
                results.append([word[1], *(word[2].split() if word[1] == 'ok' else [word[2].strip()])])
            elif not line.startswith('GPU ['):
                if 'trap' in line or 'crash' in line:
                    trap = line.strip()
                said.append(line.strip())
        code = p.wait()
        over.set()
        if len(results) < count:
            results.append(['hangs'] if hung[0] else ['ends', f'{code & 0xFFFFFFFF:x}', trap or ' | '.join(said)[-400:]])
    return results


CLANG = str(Path(os.environ.get('BB_TOOLCHAIN', 'S:/dev/blood-borne/.local/toolchain')) / 'msys64/clang64/bin')


def validate(folder, which):
    """What spirv-val says of each: nothing when it is content."""
    def one(k):
        p = subprocess.run([CLANG + '/spirv-val.exe', '--target-env', 'vulkan1.3', str(folder / f'{k}.spv')], capture_output=True, text=True, errors='replace')
        return p.stderr.split('\n')[0] or p.stdout.split('\n')[0] or 'failed' if p.returncode else ''
    with ThreadPoolExecutor(3) as pool:
        said = dict(zip(which, pool.map(one, which)))
    shutil.rmtree(folder)
    return said


def sections(w):
    """{name: (where, how many words)}"""
    at, found = 4, {}
    for _ in range(w[3]):
        found[w[at:at + 4].tobytes().rstrip(b'\0').decode()] = at + 5, w[at + 4]
        at += 5 + w[at + 4]
    return found


def damage(code, rng):
    """Cut short, bits turned, words of elsewhere, instructions swapped, taken out or doubled."""
    how = rng.randrange(6)
    if how == 0:
        code = code[:rng.randrange(len(code))]
    elif how == 1:
        for _ in range(rng.randrange(1, 4)):
            code[rng.randrange(len(code))] ^= 1 << rng.randrange(32)
    elif how == 2:
        code[rng.randrange(len(code))] = rng.getrandbits(32)
    elif how == 3:
        a, b = rng.randrange(len(code)), rng.randrange(len(code))
        code[a], code[b] = code[b], code[a]
    elif how == 4:
        a = rng.randrange(len(code))
        del code[a:a + rng.randrange(1, 5)]
    else:
        a = rng.randrange(len(code))
        code[a:a] = code[rng.randrange(len(code)):][:rng.randrange(1, 9)]
    return code, how


def broken(case, rng):
    """The same case with other code, tables or copy shader."""
    w = array.array('I', case)
    parts = sections(w)
    runtime, n = parts['runtime']
    what = rng.randrange(8)
    if what == 0:
        at, _ = parts['memory']
        areas, spots = w[at], []
        at += 1
        for _ in range(areas):
            spots.append((at + 3, w[at + 2]))
            at += 3 + w[at + 2]
        for _ in range(rng.randrange(1, 6)):
            at, count = rng.choice(spots)
            at += rng.randrange(min(count, 64))
            w[at] = rng.choice([0, 0xFFFFFFFF, rng.getrandbits(32), w[at] ^ 1 << rng.randrange(32)])
        return w.tobytes(), 'tables'
    if what == 1:
        at, count = parts['userdata']
        w[at + rng.randrange(count)] = rng.choice([0, 0xFFFFFFFF, rng.getrandbits(32), rng.getrandbits(8)])
        return w.tobytes(), 'user data'
    if w[runtime + 1] == 2 and what < 5:
        # A geometry stage's info ends with the copy shader and its length.
        at = runtime + 9 + 1 + 12 + 10 + 2
        copy, how = damage(w[at + 1:runtime + n], rng)
        new = w[:runtime - 1] + array.array('I', [n - w[at] + len(copy)]) + w[runtime:at] + array.array('I', [len(copy)]) + copy + w[runtime + n:]
        what = f'copy shader {how}'
    else:
        at, n = parts['code']
        code, how = damage(w[at:at + n], rng)
        new = w[:at - 1] + array.array('I', [len(code)]) + code + w[at + n:]
        what = f'code {how}'
    new[0] = len(new) - 1
    return new.tobytes(), what


def main():
    a = argparse.ArgumentParser()
    a.add_argument('game', type=Path)
    a.add_argument('out', type=Path)
    a.add_argument('--mixed', type=int, default=4)
    a.add_argument('--broken', type=int, default=0)
    a.add_argument('--seed', type=int, default=1)
    a.add_argument('--only', default='')
    a.add_argument('--jobs', type=int, default=3)
    a.add_argument('--no-plain', action='store_true')
    a.add_argument('--alone', action='store_true')
    a.add_argument('--validate', action='store_true')
    o = a.parse_args()
    if BLOOD in o.out.resolve().parents:
        sys.exit('OUT is inside the repository: nothing of the game may get there')
    shaders, counts, hashes = all_shaders(o.game)
    chosen = [s for s in shaders.values() if o.only in s.name or o.only in f'{s.hash:x}']
    print(f'{sum(counts.values())} shader files, {hashes} hashes, {len(shaders)} distinct; {len(chosen)} chosen', flush=True)
    (o.out / 'differ').mkdir(parents=True, exist_ok=True)

    jobs = [(s, v) for s in chosen for v in range(-1 if not o.no_plain else 0, o.mixed + o.broken)]
    size = 1500
    totals = collections.defaultdict(collections.Counter)
    reasons, differ, slow, kinds = collections.Counter(), [], [], collections.defaultdict(set)
    examples = {}
    plain, equal = collections.defaultdict(collections.Counter), set()
    valid, invalid = collections.Counter(), collections.defaultdict(list)
    lock = threading.Lock()

    def one(first):
        some = jobs[first:first + size]
        pack = o.out / f'pack{first}.bin'
        cases = []
        for s, v in some:
            rng = random.Random(f'{o.seed} {s.hash:x} {len(s.code)} {v}')
            case, how = Maker(s, rng, v < 0).make(), None
            if v >= o.mixed:
                case, how = broken(case, rng)
            cases.append((case, how))
        pack.write_bytes(b''.join(c for c, _ in cases))
        keep = o.out / f'spv{first}' if o.validate else None
        if keep:
            keep.mkdir(exist_ok=True)
        mine = through('shader-test.exe', pack, len(some), keep)
        theirs = [m if o.alone else ['no', 'not run'] for m in mine]
        # Code that never ends keeps the C++ busy for ever; Blood has said so.
        run = [] if o.alone else [k for k, m in enumerate(mine) if m[0] != 'no' or not m[1].startswith(ENDLESS)]
        if run:
            pack.write_bytes(b''.join(cases[k][0] for k in run))
            for k, t in zip(run, through('bb-shader-ref.exe', pack, len(run))):
                theirs[k] = t
            # A case the C++ gave up may have left something behind that spoils the next: what is not equal gets a program of its own.
            for k in run:
                if mine[k][0] == 'ok' and (theirs[k][0] != 'ok' or mine[k][1:8] != theirs[k][1:8]):
                    pack.write_bytes(cases[k][0])
                    theirs[k] = through('bb-shader-ref.exe', pack, 1)[0]
        pack.unlink()
        said = validate(keep, [k for k, m in enumerate(mine) if m[0] == 'ok' and m[1:8] == theirs[k][1:8]]) if keep else {}
        with lock:
            for k, text in said.items():
                valid['valid' if not text else 'not valid'] += 1
                if text:
                    invalid[re.sub(r"'?\d+(\[%[^\]]*\])?'?", '#', text)[:140]].append(f'{some[k][0].hash:08x}_{o.seed}_{some[k][1]}')
            for (s, v), (case, how), m, t in zip(some, cases, mine, theirs):
                kind = 'domain' if s.domain else NAMES[s.type]
                kinds[kind].add(s.key())
                if v >= o.mixed:
                    kind = 'broken ' + kind
                if m[0] == 'ok' and t[0] == 'ok':
                    parts = [f for f, x, y in zip(FIELDS, m[1:], t[1:]) if x != y]
                    verdict = 'equal' if not parts else 'differs'
                    why = 'differs in ' + ' '.join(parts)
                    slow.append((int(m[8]), int(t[8]), int(m[9]), int(m[1]), s.name, f'{s.hash:x}', v, len(s.code)))
                elif m[0] == 'no' and (o.alone or t[0] != 'ok'):
                    verdict = 'refused by both'
                    why = f'both refuse: {m[1]}' + ('' if o.alone else f' ({t[0]} {" ".join(t[1:])[:60]})')
                elif m[0] == 'ok':
                    verdict = 'only the C++ refuses'
                    why = f'only the C++ refuses: {" ".join(t)[:90]}'
                elif m[0] == 'no':
                    verdict = 'only Blood refuses'
                    why = f'only Blood refuses: {m[1]}'
                else:
                    verdict = 'Blood ends'
                    why = f'Blood ends: {" ".join(m)[-300:]}'
                totals[kind][verdict] += 1
                if v < 0:
                    plain[kind][verdict] += 1
                    if verdict != 'equal':
                        print(f'plain: {s.hash:08x} {s.name}: {why}')
                if verdict == 'equal':
                    equal.add(s.key())
                if verdict != 'equal':
                    reasons[why] += 1
                    name = f'{s.hash:08x}_{o.seed}_{v}'
                    if len(examples.setdefault(why, [])) < 3:
                        examples[why].append(name)
                        (o.out / 'differ' / f'{name}.shader').write_bytes(case[4:])
                    if verdict != 'refused by both':
                        differ.append((name, s.name, verdict, why, how))
            done = sum(sum(c.values()) for c in totals.values())
            print(f'{done} of {len(jobs)}', dict(sum(totals.values(), collections.Counter())), flush=True)

    with ThreadPoolExecutor(o.jobs) as pool:
        for r in [pool.submit(one, first) for first in range(0, len(jobs), size)]:
            r.result()

    print('shaders:', {k: len(v) for k, v in kinds.items()})
    for kind, c in totals.items():
        print(f'{kind:18}', dict(c))
    print('with plain inputs:', {k: dict(c) for k, c in plain.items()})
    print('equal at least once:', len(equal), 'of', len(chosen))
    if o.validate:
        print('spirv-val:', dict(valid))
        for text, names in sorted(invalid.items(), key=lambda x: -len(x[1])):
            print(f'{len(names):7}  {text}  {names[:3]}')
    for why, n in reasons.most_common(60):
        print(f'{n:7}  {why}  {examples[why]}')
    slow.sort(reverse=True)
    if slow:
        print(f'time: Blood {sum(x[0] for x in slow) / 1e6:.1f} s, C++ {sum(x[1] for x in slow) / 1e6:.1f} s')
        for x in slow[:12]:
            print('  Blood %6d us, C++ %6d us, %d allocations, %d words, %s %s variant %d (%d words of code)' % x)
    (o.out / 'results.json').write_text(json.dumps({'totals': totals, 'reasons': reasons, 'differ': differ, 'slow': slow[:3000]}))


if __name__ == '__main__':
    main()
