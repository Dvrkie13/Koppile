# Copyright (c) 2026 Koppile contributors (MIT).
"""Whole-function differential test: game functions run in Unicorn and as recompiled C, from the same start states on
the same linked memory, and the results are compared (registers, flags, FPSCR, D registers, every changed byte).

    python -I engine/tests/fntest.py [--count 200] [--samples 50] [--profile build/sandbox/profile.txt]

The functions: the hottest ones from a CPU profile of the SwitchRECOMP build (Koppile.ini profile=1 writes
profile.txt; same addresses, engine/tools/layout.py), then the most-called functions (by BL count) up to --count.
Start states are made up: r0-r3 are pointers into pseudo-random memory, small numbers or random values; the stack and
every page outside the modules hold a pseudo-random pattern both sides make the same way. A sample is compared only
when Unicorn finishes it: no SVC, no jump outside the game's code, under the instruction limit.

Recorded inputs (real start states from the running game, runtime/fnrec.c):
    python -I engine/tests/fntest.py --prepare-record      writes build/engine/fnrec/fns.txt (functions + globals)
    KOPPILE_RECORD=build\\engine\\fnrec koppile_engine ...   records rec.bin and pages.bin while the game runs
    python -I engine/tests/fntest.py --recorded            replays them (only the recorded pages are memory)
A replay that reaches memory the recording missed is skipped; module data it missed goes into learned.txt, which the
next --prepare-record adds, so a few rounds fill the gaps.

Needs the engine built with the game code (python engine/build.py --gamecode). Writes into build/engine/fntest/ (made
from the player's files: never commit it).
"""
import argparse
import collections
import math
import multiprocessing as mp
import os
import random
import re
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(1, os.path.join(os.path.dirname(HERE), 'tools'))
if os.path.isdir(r'D:\pylib'):
    sys.path.insert(2, r'D:\pylib')
import numpy as np                       # noqa: E402
from difftest import fill_page, rnd_d, rnd_f32, FLAGS_CMP, FPSCR_CMP  # noqa: E402
from link import link                    # noqa: E402

SENTINEL = 0xFFFFF000          # return address: Unicorn stops when pc reaches it
STACK_TOP = 0x6FFF0000
HEAP = 0x40000000
IN_FMT = struct.Struct('<II15III32QII')     # then npages x (page, id in pages.bin)
OUT_FMT = struct.Struct('<I15III32QI')
LIMIT = 300_000                # instructions per sample in Unicorn
TIMEOUT_US = 2_000_000         # and wall time (the Python hooks make long samples slow)


def function_starts(gen_dir):
    starts = []
    for fn in os.listdir(gen_dir):
        if fn.endswith('_table.c'):
            src = open(os.path.join(gen_dir, fn)).read()
            body = src.split('addrs[] = {')[1].split('}')[0]
            starts += [int(x.strip().rstrip('u'), 16) for x in body.split(',') if x.strip()]
    return sorted(starts)


def pick_functions(mods, starts, profile, count):
    import bisect
    out, why = [], {}
    if profile and os.path.exists(profile):
        sec = False
        for line in open(profile, encoding='utf-8', errors='replace'):
            if line.startswith('game functions'):
                sec = True
                continue
            if sec:
                m = re.match(r'\s+[\d.]+%\s+([0-9a-f]+)\s*$', line)
                if not m:
                    if out:
                        break
                    continue
                a = int(m.group(1), 16)
                i = bisect.bisect_right(starts, a) - 1
                if i >= 0 and starts[i] not in why:
                    out.append(starts[i])
                    why[starts[i]] = 'profile'
    calls = collections.Counter()
    for name, base, size, img in mods:
        if name not in ('main', 'sdk'):
            continue
        ws = np.frombuffer(bytes(img[:size - size % 4]), dtype='<u4')
        idx = np.nonzero((ws & 0xFF000000) == 0xEB000000)[0]
        off = (ws[idx] & 0xFFFFFF).astype(np.int64)
        off = np.where(off & 0x800000, off - 0x1000000, off)
        tgt = base + idx.astype(np.int64) * 4 + 8 + off * 4
        calls.update(int(t) for t in tgt)
    sset = set(starts)
    for a, _n in calls.most_common():
        if len(out) >= count:
            break
        if a in sset and a not in why:
            out.append(a)
            why[a] = 'most called'
    return out[:count], why


LIT = re.compile(r'^(r\d+|sb|sl|fp|ip), \[pc, #(-?0x[0-9a-f]+|-?\d+)\]$')
PCADD = re.compile(r'^(r\d+|sb|sl|fp|ip), pc, (r\d+|sb|sl|fp|ip)$')
PCLDR = re.compile(r'^(r\d+|sb|sl|fp|ip), \[pc, (r\d+|sb|sl|fp|ip)\]$')


def globals_of(fns, mods, starts, rw, depth=2, cap=32):
    """{fn: [addresses]}: the module data each function (and its callees, `depth` calls down) reaches through its
    literal pool: absolute addresses, pc-relative ones (ldr rX, =off; add rY, pc, rX) and GOT entries
    (ldr rY, [pc, rX])."""
    import bisect
    import capstone
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_ARM)
    word = {}

    def rd(a):
        for n, b, s, img in mods:
            if b <= a < b + s - 3:
                return struct.unpack_from('<I', img, a - b)[0]
        return None

    in_rw = lambda a: any(lo <= a < hi for lo, hi in rw)
    cache = {}

    def direct(fn):
        if fn in cache:
            return cache[fn]
        i = bisect.bisect_right(starts, fn)
        end = min(starts[i] if i < len(starts) else fn + 0x1000, fn + 0x1000)
        mod = next(((b, img) for n, b, s, img in mods if b <= fn < b + s), None)
        gs, calls, lit = [], [], {}
        if mod:
            b, img = mod
            for ins in md.disasm(bytes(img[fn - b:end - b]), fn):
                ops = ins.op_str
                if ins.mnemonic == 'ldr':
                    m = LIT.match(ops)
                    if m:
                        v = rd(ins.address + 8 + int(m.group(2), 0))
                        if v is not None:
                            lit[m.group(1)] = v
                            if in_rw(v):
                                gs.append(v)
                        continue
                    m = PCLDR.match(ops)
                    if m and m.group(2) in lit:
                        v = rd((ins.address + 8 + lit[m.group(2)]) & 0xFFFFFFFF)
                        if v is not None and in_rw(v):
                            gs.append(v)
                        continue
                elif ins.mnemonic == 'add':
                    m = PCADD.match(ops)
                    if m and m.group(2) in lit:
                        v = (ins.address + 8 + lit[m.group(2)]) & 0xFFFFFFFF
                        if in_rw(v):
                            gs.append(v)
                        continue
                elif ins.mnemonic in ('bl', 'blx') and ops.startswith('#'):
                    calls.append(int(ops[1:], 0))
        cache[fn] = (gs, calls)
        return cache[fn]

    out = {}
    for fn in fns:
        seen, todo, gs = {fn}, [(fn, 0)], []
        while todo and len(gs) < cap:
            f, d = todo.pop(0)
            g, calls = direct(f)
            for x in g:
                if x not in gs:
                    gs.append(x)
            if d < depth:
                for t in calls:
                    if t not in seen:
                        seen.add(t)
                        todo.append((t, d + 1))
        out[fn] = gs[:cap]
    return out


def read_recorded(rdir):
    """The engine's recordings (runtime/fnrec.c): [(fn, (regs, flags, fpscr, d, tpidruro, [(page, id)]))]."""
    out = []
    raw = open(os.path.join(rdir, 'rec.bin'), 'rb').read()
    o = 0
    hdr = struct.Struct('<I15IIII32QI')
    while o + hdr.size <= len(raw):
        v = hdr.unpack_from(raw, o)
        o += hdr.size
        n = v[-1]
        if o + n * 8 > len(raw):
            break
        pages = [struct.unpack_from('<II', raw, o + k * 8) for k in range(n)]
        o += n * 8
        out.append((v[0], (list(v[1:16]), v[16], v[17], list(v[19:51]), v[18], pages)))
    return out


def make_state(seed, fn, i, mods):
    r = random.Random(f'{seed}:{fn:x}:{i}')
    data_lo = [(b, s) for n, b, s, _ in mods if n == 'main']
    regs = []
    for k in range(15):
        kind = r.random()
        if k < 4 and kind < 0.45:
            v = HEAP + r.randrange(0, 0x100000) * 16              # a pointer into pseudo-random memory
        elif k < 4 and kind < 0.55 and data_lo:
            b, s = data_lo[0]
            v = b + 0x1585000 + r.randrange(0, (s - 0x1585000) // 4) * 4   # into main's .data / .bss
        elif kind < 0.8:
            v = r.randrange(0, 64)
        else:
            v = r.getrandbits(32)
        regs.append(v & 0xFFFFFFFF)
    regs[13] = STACK_TOP - r.randrange(0, 64) * 8
    regs[14] = SENTINEL
    flags = r.getrandbits(4) << 28
    fpscr = r.choice([0, 0, 0x03000000, 0x01000000])         # default, or DN+FZ / FZ (what NEON-heavy code may set)
    d = [rnd_d(r) if r.random() < 0.5 else (rnd_f32(r) | (rnd_f32(r) << 32)) for _ in range(32)]
    return regs, flags, fpscr, d, r.getrandbits(32), 0, []


# ---------------------------------------------------------------- Unicorn worker
_W = {}


def _worker_init(images, rw=(), pages_path=None):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_PROT_ALL, UC_HOOK_MEM_UNMAPPED, UC_HOOK_MEM_WRITE, \
        UC_HOOK_INTR, UC_HOOK_BLOCK
    from unicorn import arm_const as A
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    try:
        mu.ctl_set_cpu_model(A.UC_CPU_ARM_MAX)
    except Exception:
        pass
    pristine = []
    for name, base, size, path, tlo, thi in images:
        data = open(path, 'rb').read()
        mu.mem_map(base, size, UC_PROT_ALL)
        mu.mem_write(base, data)
        pristine.append((base, size, data))
    texts = [(tlo, thi) for *_x, tlo, thi in images]
    st = {'dirty': set(), 'lazy': set(), 'seed': 0, 'stop': None, 'rec': {}, 'recmapped': set()}
    store = None
    if pages_path:
        # recorded mode: module data only where it was recorded (the images hold its values at load, not in play)
        for lo, hi in rw:
            mu.mem_unmap(lo, hi - lo)
        store = np.memmap(pages_path, dtype=np.uint8, mode='r')

    def unmapped(uc, access, addr, size, value, user):
        if store is not None:
            st['stop'] = 'unrecorded memory'
            st['miss'] = addr
            return False
        for a in range(addr & ~0xFFF, ((addr + size - 1) & ~0xFFF) + 0x1000, 0x1000):
            if a in st['lazy']:
                continue
            uc.mem_map(a, 0x1000, UC_PROT_ALL)
            uc.mem_write(a, fill_page(a, st['seed']))
            st['lazy'].add(a)
        return True

    def on_write(uc, access, addr, size, value, user):
        st['dirty'].add(addr & ~0xFFF)
        if ((addr + size - 1) & ~0xFFF) != (addr & ~0xFFF):
            st['dirty'].add((addr + size - 1) & ~0xFFF)

    def on_intr(uc, intno, user):
        st['stop'] = f'interrupt {intno} (svc or trap)'
        uc.emu_stop()

    def on_block(uc, addr, size, user):
        if addr == SENTINEL:
            return
        for lo, hi in texts:
            if lo <= addr < hi:
                return
        st['stop'] = 'left the game code'
        uc.emu_stop()

    mu.hook_add(UC_HOOK_MEM_UNMAPPED, unmapped)
    mu.hook_add(UC_HOOK_MEM_WRITE, on_write)
    mu.hook_add(UC_HOOK_INTR, on_intr)
    mu.hook_add(UC_HOOK_BLOCK, on_block)
    # CPACR / FPEXC: VFP and NEON on
    try:
        mu.reg_write(A.UC_ARM_REG_C1_C0_2, mu.reg_read(A.UC_ARM_REG_C1_C0_2) | (0xF << 20))
    except Exception:
        pass
    mu.reg_write(A.UC_ARM_REG_FPEXC, 0x40000000)
    _W.update(mu=mu, A=A, st=st, pristine=pristine, store=store, rw=list(rw))


def _original(page, seed):
    rec = _W['st']['rec']
    if page in rec:
        return rec[page]
    for base, size, data in _W['pristine']:
        if base <= page < base + size:
            return data[page - base:page - base + 0x1000]
    return fill_page(page, seed)


def uc_sample(job):
    fn, i, (regs, flags, fpscr, d, seed, tls, pages) = job
    from unicorn import UcError, UC_PROT_ALL
    mu, A, st = _W['mu'], _W['A'], _W['st']
    st['dirty'] = set()
    st['stop'] = None
    st['seed'] = seed
    st['rec'] = {}
    st['recmapped'] = set()
    overlaid = set()
    for pg, pid in pages:
        data = bytes(_W['store'][pid * 0x1000:(pid + 1) * 0x1000])
        st['rec'][pg] = data
        mapped = any(b <= pg < b + s for b, s, _d in _W['pristine']) and \
            not any(lo <= pg < hi for lo, hi in _W['rw'])
        if not mapped:
            mu.mem_map(pg, 0x1000, UC_PROT_ALL)
            st['recmapped'].add(pg)
        else:
            overlaid.add(pg)
        mu.mem_write(pg, data)
    try:
        mu.reg_write(A.UC_ARM_REG_C13_C0_3, tls)
    except Exception:
        pass
    REGS = [getattr(A, f'UC_ARM_REG_R{k}') for k in range(13)] + [A.UC_ARM_REG_SP, A.UC_ARM_REG_LR]
    DREGS = [getattr(A, f'UC_ARM_REG_D{k}') for k in range(32)]
    mu.reg_write(A.UC_ARM_REG_CPSR, flags | 0x10)
    for k, rg in enumerate(REGS):
        mu.reg_write(rg, regs[k])
    for k, rg in enumerate(DREGS):
        mu.reg_write(rg, d[k])
    mu.reg_write(A.UC_ARM_REG_FPSCR, fpscr)
    err = None
    try:
        mu.emu_start(fn, SENTINEL, timeout=TIMEOUT_US, count=LIMIT)
    except UcError as e:
        err = f'unicorn: {e}'
    if st['stop'] == 'unrecorded memory':
        m, err = st['miss'], None
        mp_ = m & ~0xFFF
        if any(lo <= m < hi for lo, hi in _W['rw']):
            kind = 'module data'
        elif (mp_ - 0x1000) in st['rec'] or (mp_ + 0x1000) in st['rec']:
            kind = 'next to a recorded page'
        elif abs(m - regs[13]) < 0x10000:
            kind = 'stack'
        elif any(abs(m - v) < 0x1000 for v in regs[:13]):
            kind = 'near a register'
        else:
            kind = 'elsewhere'
        st['stop'] = f'unrecorded memory: {kind}|{m:x}'
    pc = mu.reg_read(A.UC_ARM_REG_PC)
    res = None
    if err is None and st['stop'] is None and pc != SENTINEL:
        err = 'instruction or time limit'
    if err is None and st['stop'] is None:
        r = [mu.reg_read(rg) for rg in REGS]
        cpsr = mu.reg_read(A.UC_ARM_REG_CPSR)
        fp = mu.reg_read(A.UC_ARM_REG_FPSCR)
        dd = [mu.reg_read(rg) for rg in DREGS]
        changes = []
        for pg in sorted(st['dirty']):
            fin = np.frombuffer(bytes(mu.mem_read(pg, 0x1000)), dtype=np.uint8)
            org = np.frombuffer(_original(pg, seed), dtype=np.uint8)
            for k in np.nonzero(fin != org)[0]:
                changes.append((pg + int(k), int(fin[k])))
        res = (r, cpsr, fp, dd, changes)
    # put memory back
    for pg in st['dirty'] | overlaid:
        if pg in st['recmapped'] or (_W['store'] is not None and any(lo <= pg < hi for lo, hi in _W['rw'])):
            continue                              # unmapped below, or never mapped (a write that missed)
        for base, size, data in _W['pristine']:
            if base <= pg < base + size:
                mu.mem_write(pg, data[pg - base:pg - base + 0x1000])
    for pg in st['lazy'] | st['recmapped']:
        mu.mem_unmap(pg, 0x1000)
    st['lazy'] = set()
    st['recmapped'] = set()
    st['rec'] = {}
    if res is None:
        return fn, i, err or st['stop']
    return fn, i, res


def read_c(path, n):
    out = []
    with open(path, 'rb') as f:
        for _ in range(n):
            raw = f.read(OUT_FMT.size)
            if len(raw) < OUT_FMT.size:
                out.append(None)
                continue
            v = OUT_FMT.unpack(raw)
            ch = [struct.unpack('<IB', f.read(5)) for _k in range(v[-1])]
            out.append((v[0], list(v[1:16]), v[16], v[17], list(v[18:50]), ch))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exefs', default=os.path.join(REPO, 'build', 'dump', 'exefs'))
    ap.add_argument('--gen', default=os.path.join(REPO, 'build', 'engine', 'gen'))
    ap.add_argument('--host', default=os.path.join(REPO, 'build', 'engine', 'koppile_fntest.exe'))
    ap.add_argument('--out', default=os.path.join(REPO, 'build', 'engine', 'fntest'))
    ap.add_argument('--profile', default=os.path.join(REPO, 'build', 'sandbox', 'profile.txt'))
    ap.add_argument('--count', type=int, default=200)
    ap.add_argument('--samples', type=int, default=50)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--jobs', type=int, default=max(1, os.cpu_count() - 2))
    ap.add_argument('--only', default='', help='comma-separated function addresses (hex)')
    ap.add_argument('--prepare-record', action='store_true',
                    help='write <record dir>/fns.txt for the engine (KOPPILE_RECORD) and stop')
    ap.add_argument('--recorded', action='store_true', help='replay the engine\'s recordings instead of made-up states')
    ap.add_argument('--record-dir', default=os.path.join(REPO, 'build', 'engine', 'fnrec'))
    a = ap.parse_args()
    t0 = time.time()
    if a.recorded:
        a.out = os.path.join(a.record_dir, 'run')
    os.makedirs(a.out, exist_ok=True)
    mods, missing = link(a.exefs)
    from layout import layout, module_size
    lay = layout(a.exefs)
    texts = {name: (base + n.text[0], base + n.text[0] + n.text[1]) for name, base, n in lay}
    rw = [((base + n.data[0]) & ~0xFFF, base + module_size(n)) for name, base, n in lay]
    images = []
    with open(os.path.join(a.out, 'images.txt'), 'w') as f:
        for name, base, size, img in mods:
            p = os.path.join(a.out, f'img_{name}.bin')
            open(p, 'wb').write(bytes(img))
            f.write(f'{base:x} {size:x} {p}\n')
            images.append((name, base, size, p) + texts[name])
    starts = function_starts(a.gen)
    if a.only:
        fns = [int(x, 16) for x in a.only.split(',')]
        why = {f: 'asked' for f in fns}
    else:
        fns, why = pick_functions(mods, starts, a.profile, a.count)
    if a.prepare_record:
        os.makedirs(a.record_dir, exist_ok=True)
        gl = globals_of(fns, mods, starts, rw)
        lp = os.path.join(a.record_dir, 'learned.txt')
        if os.path.exists(lp):                    # what earlier replays found missing comes first
            for line in open(lp):
                v = [int(x, 16) for x in line.split()]
                if v and v[0] in gl:
                    gl[v[0]] = (v[1:] + [x for x in gl[v[0]] if x not in v[1:]])[:32]
        with open(os.path.join(a.record_dir, 'fns.txt'), 'w') as f:
            for fn in fns:
                f.write(' '.join(f'{x:x}' for x in [fn] + gl[fn]) + '\n')
        print(f'{len(fns)} functions, {sum(len(v) for v in gl.values())} globals: '
              f'{os.path.join(a.record_dir, "fns.txt")}')
        return
    pages_path = None
    if a.recorded:
        rec = read_recorded(a.record_dir)
        pages_path = os.path.join(a.record_dir, 'pages.bin')
        want = set(fns)
        n_of = collections.Counter()
        jobs = []
        for fn, (regs, flags, fpscr, d, tls, pages) in rec:
            if fn in want:
                regs = list(regs)
                regs[14] = SENTINEL                       # return to the test, not the recorded caller
                jobs.append((fn, n_of[fn], (regs, flags, fpscr, d, 0, tls, pages)))
                n_of[fn] += 1
        fns = [f for f in fns if n_of[f]]
        print(f'{len(rec)} recorded samples, {len(jobs)} of {len(fns)} chosen functions '
              f'({time.time() - t0:.0f}s)', flush=True)
    else:
        print(f'{len(fns)} functions ({sum(1 for f in fns if why[f] == "profile")} from the profile), '
              f'{a.samples} samples each ({time.time() - t0:.0f}s)', flush=True)
        jobs = [(fn, i, make_state(a.seed, fn, i, mods)) for fn in fns for i in range(a.samples)]
    with mp.Pool(a.jobs, initializer=_worker_init, initargs=(images, rw, pages_path)) as pool:
        uc = pool.map(uc_sample, jobs, chunksize=8)
    print(f'Unicorn ran ({time.time() - t0:.0f}s)', flush=True)

    ok = [(j, r) for j, r in zip(jobs, uc) if not isinstance(r[2], str)]
    skipped = collections.Counter(r[2].split('|')[0] for r in uc if isinstance(r[2], str))
    if a.recorded:
        # module data a function reached that the recording missed: --prepare-record adds it next time
        learned = collections.defaultdict(set)
        lp = os.path.join(a.record_dir, 'learned.txt')
        if os.path.exists(lp):
            for line in open(lp):
                v = [int(x, 16) for x in line.split()]
                if v:
                    learned[v[0]].update(v[1:])
        for fn, _i, r in uc:
            if isinstance(r, str) and r.startswith('unrecorded memory: module data|'):
                learned[fn].add(int(r.split('|')[1], 16) & ~3)
        with open(lp, 'w') as f:
            for fn, gs in sorted(learned.items()):
                f.write(' '.join(f'{x:x}' for x in [fn] + sorted(gs)) + '\n')
    # the C host, in parallel chunks
    nchunk = max(1, min(a.jobs, len(ok)))
    step = math.ceil(len(ok) / nchunk) if ok else 1
    procs = []
    for k in range(0, len(ok), step):
        part = ok[k:k + step]
        pin = os.path.join(a.out, f'in_{k // step}.bin')
        with open(pin, 'wb') as f:
            for (fn, i, (regs, flags, fpscr, d, seed, tls, pages)), _r in part:
                f.write(IN_FMT.pack(fn, seed, *regs, flags, fpscr, *d, tls, len(pages)))
                for pg, pid in pages:
                    f.write(struct.pack('<II', pg, pid))
        pout = os.path.join(a.out, f'c_{k // step}.bin')
        args = [a.host, os.path.join(a.out, 'images.txt'), pin, pout] + ([pages_path] if pages_path else [])
        procs.append((subprocess.Popen(args), pout, part))
    stats = collections.defaultdict(collections.Counter)
    fails = collections.defaultdict(list)
    for p, pout, part in procs:
        try:
            p.wait(timeout=1800)
        except subprocess.TimeoutExpired:
            p.kill()
        cres = read_c(pout, len(part))
        for ((fn, i, st), (_fn, _i, u)), cr in zip(part, cres):
            s = stats[fn]
            if cr is None:
                s['c_host_stopped'] += 1
                continue
            status, r, fl, fp, dd, ch = cr
            if status & 0xFF == 2:
                s['c_no_function_or_trap'] += 1
                continue
            ur, ucpsr, ufp, udd, uch = u
            diffs = []
            if status & 0xFF:
                diffs.append(f'C status {status:#x}')
            for k in range(15):
                if ur[k] != r[k]:
                    diffs.append(f'r{k} uc={ur[k]:08x} c={r[k]:08x}')
            if (ucpsr & FLAGS_CMP) != (fl & FLAGS_CMP):
                diffs.append(f'flags uc={ucpsr & FLAGS_CMP:08x} c={fl & FLAGS_CMP:08x}')
            if (ufp & FPSCR_CMP) != (fp & FPSCR_CMP):
                diffs.append(f'fpscr uc={ufp:08x} c={fp:08x}')
            for k in range(32):
                if udd[k] != dd[k]:
                    diffs.append(f'd{k} uc={udd[k]:016x} c={dd[k]:016x}')
            if sorted(uch) != sorted(ch):
                us, cs = dict(uch), dict(ch)
                bad = sorted(set(us.items()) ^ set(cs.items()))[:3]
                diffs.append(f'mem {len(uch)} vs {len(ch)} changed bytes, e.g. ' +
                             ', '.join(f'{ad:08x}:uc={us.get(ad, -1)} c={cs.get(ad, -1)}' for ad, _ in bad))
            if diffs:
                s['mismatch'] += 1
                if len(fails[fn]) < 3:
                    fails[fn].append(f'  sample {i}: ' + '; '.join(diffs[:6]))
            else:
                s['pass'] += 1
    for (fn, i, st), (_fn, _i, u) in zip(jobs, uc):
        if isinstance(u, str):
            stats[fn]['skipped'] += 1
    name_of = lambda x: next((f'{n}+{x - b:#x}' for n, b, s, _ in mods if b <= x < b + s), f'{x:#x}')
    lines = [f'Whole-function test vs Unicorn: {len(fns)} functions, ' + (f'recorded in the engine ({len(jobs)} samples)' if a.recorded else f'{a.samples} samples each, seed {a.seed}') + f'', '',
             f'{"function":22s} {"from":12s} {"compared":>8s} {"pass":>6s} {"mismatch":>8s} {"skipped":>8s}']
    tot = collections.Counter()
    nfn_cmp = 0
    for fn in fns:
        s = stats[fn]
        cmpd = s['pass'] + s['mismatch']
        nfn_cmp += cmpd > 0
        tot.update(s)
        lines.append(f'{name_of(fn):22s} {why[fn]:12s} {cmpd:8d} {s["pass"]:6d} {s["mismatch"]:8d} '
                     f'{s["skipped"] + s["c_no_function_or_trap"] + s["c_host_stopped"]:8d}'
                     + ('  <-- MISMATCH' if s['mismatch'] else ''))
    lines += ['', f'TOTAL compared {tot["pass"] + tot["mismatch"]} (in {nfn_cmp} functions), pass {tot["pass"]}, '
              f'mismatch {tot["mismatch"]}, skipped {tot["skipped"]} in Unicorn, '
              f'{tot["c_no_function_or_trap"]} stopped in C at a jump to a non-function or a trap, '
              f'{tot["c_host_stopped"]} lost (C host stopped)', '',
              'Why Unicorn samples were skipped: ' + ', '.join(f'{k} {v}' for k, v in skipped.most_common(8)), '']
    for fn in fns:
        if fails[fn]:
            lines.append(f'== {name_of(fn)}')
            lines += fails[fn]
    open(os.path.join(a.out, 'report.txt'), 'w').write('\n'.join(lines) + '\n')
    print('\n'.join(lines[-(len(fails) * 4 + 6):] if fails else lines[-5:]))
    print(f'report: {os.path.join(a.out, "report.txt")} ({time.time() - t0:.0f}s)')


if __name__ == '__main__':
    main()
