# Copyright (c) 2026 Koppile contributors (MIT).
"""Whole-function differential test: game functions run in Unicorn and as recompiled C, from the same start states on
the same linked memory, and the results are compared (registers, flags, FPSCR, D registers, every changed byte).

    python -I engine/tests/fntest.py [--count 200] [--samples 50] [--profile build/sandbox/profile.txt]

The functions: the hottest ones from a CPU profile of the SwitchRECOMP build (Koppile.ini profile=1 writes
profile.txt; same addresses, engine/tools/layout.py), then the most-called functions (by BL count) up to --count.
Start states are made up: r0-r3 are pointers into pseudo-random memory, small numbers or random values; the stack and
every page outside the modules hold a pseudo-random pattern both sides make the same way. A sample is compared only
when Unicorn finishes it: no SVC, no jump outside the game's code, under the instruction limit.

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
import numpy as np                       # noqa: E402
from difftest import fill_page, rnd_d, rnd_f32, FLAGS_CMP, FPSCR_CMP  # noqa: E402
from link import link                    # noqa: E402

SENTINEL = 0xFFFFF000          # return address: Unicorn stops when pc reaches it
STACK_TOP = 0x6FFF0000
HEAP = 0x40000000
IN_FMT = struct.Struct('<II15III32Q')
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
    return regs, flags, fpscr, d, r.getrandbits(32)


# ---------------------------------------------------------------- Unicorn worker
_W = {}


def _worker_init(images):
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
    st = {'dirty': set(), 'lazy': set(), 'seed': 0, 'stop': None}

    def unmapped(uc, access, addr, size, value, user):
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
    _W.update(mu=mu, A=A, st=st, pristine=pristine)


def _original(page, seed):
    for base, size, data in _W['pristine']:
        if base <= page < base + size:
            return data[page - base:page - base + 0x1000]
    return fill_page(page, seed)


def uc_sample(job):
    fn, i, (regs, flags, fpscr, d, seed) = job
    from unicorn import UcError
    mu, A, st = _W['mu'], _W['A'], _W['st']
    st['dirty'] = set()
    st['stop'] = None
    st['seed'] = seed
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
    for pg in st['dirty']:
        for base, size, data in _W['pristine']:
            if base <= pg < base + size:
                mu.mem_write(pg, data[pg - base:pg - base + 0x1000])
    for pg in st['lazy']:
        mu.mem_unmap(pg, 0x1000)
    st['lazy'] = set()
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
    a = ap.parse_args()
    t0 = time.time()
    os.makedirs(a.out, exist_ok=True)
    mods, missing = link(a.exefs)
    from layout import layout
    texts = {name: (base + n.text[0], base + n.text[0] + n.text[1]) for name, base, n in layout(a.exefs)}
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
    print(f'{len(fns)} functions ({sum(1 for f in fns if why[f] == "profile")} from the profile), '
          f'{a.samples} samples each ({time.time() - t0:.0f}s)', flush=True)

    jobs = [(fn, i, make_state(a.seed, fn, i, mods)) for fn in fns for i in range(a.samples)]
    with mp.Pool(a.jobs, initializer=_worker_init, initargs=(images,)) as pool:
        uc = pool.map(uc_sample, jobs, chunksize=8)
    print(f'Unicorn ran ({time.time() - t0:.0f}s)', flush=True)

    ok = [(j, r) for j, r in zip(jobs, uc) if not isinstance(r[2], str)]
    skipped = collections.Counter(r[2] for r in uc if isinstance(r[2], str))
    # the C host, in parallel chunks
    nchunk = max(1, min(a.jobs, len(ok)))
    step = math.ceil(len(ok) / nchunk) if ok else 1
    procs = []
    for k in range(0, len(ok), step):
        part = ok[k:k + step]
        pin = os.path.join(a.out, f'in_{k // step}.bin')
        with open(pin, 'wb') as f:
            for (fn, i, (regs, flags, fpscr, d, seed)), _r in part:
                f.write(IN_FMT.pack(fn, seed, *regs, flags, fpscr, *d))
        pout = os.path.join(a.out, f'c_{k // step}.bin')
        procs.append((subprocess.Popen([a.host, os.path.join(a.out, 'images.txt'), pin, pout]), pout, part))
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
    lines = [f'Whole-function test vs Unicorn: {len(fns)} functions, {a.samples} samples each, seed {a.seed}', '',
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
