# Copyright (c) 2026 Koppile contributors (MIT).
"""Differential test of the A32 lifter against Unicorn (ARMv8 AArch32, 'max' CPU).

Every sample is one instruction run from one random state, once in Unicorn and once as the C that
engine/tools/a32.py emits. Registers, flags (NZCVQ, GE), the next PC, FPSCR (NZCV, QC, AHP, DN, FZ, RMode; not the
cumulative exception flags), D0-D31 and every changed byte of memory must match. Memory is mapped lazily on both sides
with the same deterministic fill, so loads and stores anywhere in the 4 GiB space work.

Instructions are drawn per class (Insn.cls) from the player's own exefs (read at run time, never written outside
build/) plus random variants of them (fields flipped, same class), so each class gets its encoding space covered.

    python -I engine/tests/difftest.py --exefs build/dump/exefs [--per-class 10000] [--words 2500] [--only cls,..]
Results: build/engine/difftest/report.txt (and the exit code: 0 = no mismatch).
"""
import argparse
import collections
import math
import multiprocessing as mp
import os
import random
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.dirname(HERE)
REPO = os.path.dirname(ENGINE)
sys.path.insert(0, os.path.join(ENGINE, 'tools'))
if os.path.isdir(r'D:\pylib'):
    sys.path.insert(1, r'D:\pylib')

import numpy as np                       # noqa: E402
from a32 import Lifter, Unsupported      # noqa: E402
from nso import Nso                      # noqa: E402

CODE = 0x00011000
SKIP = {'svc', 'trap', 'cp15'}
FPSCR_CMP = 0xFFC00000
FLAGS_CMP = 0xF80F0000
CC = r'D:\Tools\llvm-mingw-20261020-ucrt-x86_64\bin\clang.exe'

IN_FMT = struct.Struct('<II15III32Q')
OUT_FMT = struct.Struct('<15IIII32QI')


# ---------------------------------------------------------------------- memory fill (same as difftest_host.c)
def fill_page(page, seed, word=None):
    a = np.arange(page, page + 4096, 4, dtype=np.uint64).astype(np.uint32)
    with np.errstate(over='ignore'):
        h = a ^ np.uint32(seed)
        h = h * np.uint32(0x9E3779B1)
        h ^= h >> np.uint32(16)
        h = h * np.uint32(0x85EBCA6B)
        h ^= h >> np.uint32(13)
        h = h * np.uint32(0xC2B2AE35)
        h ^= h >> np.uint32(16)
    if word is not None and page == (CODE & ~0xFFF):
        h[(CODE & 0xFFF) // 4] = word
    return h.astype('<u4').tobytes()


# ---------------------------------------------------------------------- random states
F32_SPECIAL = [0x00000000, 0x80000000, 0x3F800000, 0xBF800000, 0x3F000000, 0x40000000, 0x7F800000, 0xFF800000,
               0x7FC00000, 0xFFC00000, 0x7F800001, 0x7FA00000, 0xFFBFFFFF, 0x7FC12345, 0x00000001, 0x80000001,
               0x007FFFFF, 0x00800000, 0x80800000, 0x7F7FFFFF, 0xFF7FFFFF, 0x4F000000, 0xCF000000, 0x4F800000,
               0x4EFFFFFF, 0x3EFFFFFF, 0x3FC00000, 0x40200000, 0xC0200000, 0x3F7FFFFF, 0x4B000000, 0x4B7FFFFF,
               0x47800000, 0x477FE000, 0x387FC000, 0x33800000, 0x00400000, 0x3EAAAAAB, 0x3DCCCCCD, 0x42C80000]
F64_SPECIAL = [0, 0x8000000000000000, 0x3FF0000000000000, 0xBFF0000000000000, 0x7FF0000000000000,
               0xFFF0000000000000, 0x7FF8000000000000, 0x7FF0000000000001, 0x7FF4000000000000, 0x0000000000000001,
               0x000FFFFFFFFFFFFF, 0x0010000000000000, 0x7FEFFFFFFFFFFFFF, 0x41E0000000000000, 0xC1E0000000000000,
               0x41F0000000000000, 0x41DFFFFFFFC00000, 0x3FE0000000000000, 0x4008000000000000, 0x47EFFFFFE0000000,
               0x36A0000000000000, 0x3810000000000000, 0x380FFFFFFFFFFFFF, 0x3FF8000000000000, 0x7FF8123456789ABC]


def rnd_f32(r):
    k = r.random()
    if k < 0.35:
        return r.choice(F32_SPECIAL)
    if k < 0.7:
        v = r.uniform(-1000, 1000) if r.random() < 0.7 else r.uniform(-4, 4)
        if r.random() < 0.2:
            v = float(r.randint(-100000, 100000))
        return struct.unpack('<I', struct.pack('<f', v))[0]
    if k < 0.8:
        return r.getrandbits(23) | (r.getrandbits(1) << 31)     # denormal
    return r.getrandbits(32)


def rnd_d(r):
    k = r.random()
    if k < 0.5:
        return rnd_f32(r) | (rnd_f32(r) << 32)
    if k < 0.65:
        return r.choice(F64_SPECIAL)
    if k < 0.8:
        v = r.uniform(-1e6, 1e6) if r.random() < 0.5 else float(r.randint(-5000000000, 5000000000))
        return struct.unpack('<Q', struct.pack('<d', v))[0]
    if k < 0.9:  # small integers in the lanes
        return sum((r.choice([0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, r.getrandbits(16)]) & 0xFFFF) << (16 * i)
                   for i in range(4))
    return r.getrandbits(64)


def rnd_reg(r):
    k = r.random()
    if k < 0.25:
        return r.randint(0, 64)
    if k < 0.4:
        return r.choice([0, 1, 2, 31, 32, 33, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFE, 0x8000, 0xFFFF, 0x10000])
    if k < 0.8:
        a = r.randrange(0x00100000, 0xF0000000)
        return a & ~15 if r.random() < 0.75 else a
    return r.getrandbits(32)


def rnd_state(r):
    regs = [rnd_reg(r) for _ in range(15)]
    regs[13] = r.randrange(0x00200000, 0xF0000000) & ~7
    flags = (r.getrandbits(5) << 27) | (r.getrandbits(4) << 16)
    fpscr = r.getrandbits(4) << 28
    if r.random() < 0.3:
        fpscr |= 1 << 24
    if r.random() < 0.3:
        fpscr |= 1 << 25
    if r.random() < 0.15:
        fpscr |= r.randint(1, 3) << 22
    if r.random() < 0.1:
        fpscr |= 1 << 26
    if r.random() < 0.2:
        fpscr |= 1 << 27
    d = [rnd_d(r) for _ in range(32)]
    return regs, flags, fpscr, d


# ---------------------------------------------------------------------- Unicorn worker
_mu = None


def _uc():
    global _mu
    if _mu is None:
        from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_MEM_UNMAPPED, UC_PROT_ALL
        from unicorn import arm_const as A
        mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        try:
            mu.ctl_set_cpu_model(A.UC_CPU_ARM_MAX)
        except Exception:
            pass
        mu.reg_write(A.UC_ARM_REG_C1_C0_2, mu.reg_read(A.UC_ARM_REG_C1_C0_2) | (0xF << 20))
        mu.reg_write(A.UC_ARM_REG_FPEXC, 0x40000000)
        mu._k_pages = {}
        mu._k_seed = 0
        mu._k_word = 0

        def on_unmapped(uc, access, addr, size, value, user):
            for page in {addr & ~0xFFF, (addr + max(size, 1) - 1) & ~0xFFF}:
                if page in uc._k_pages:
                    continue
                data = fill_page(page, uc._k_seed, uc._k_word)
                uc.mem_map(page, 0x1000, UC_PROT_ALL)
                uc.mem_write(page, data)
                uc._k_pages[page] = data
            return True
        mu.hook_add(UC_HOOK_MEM_UNMAPPED, on_unmapped)
        mu._k_A = A
        _mu = mu
    return _mu


def uc_run(job):
    """job: list of (sample id, word, state, seed). Returns list of (sample id, result or error string)."""
    mu = _uc()
    A = mu._k_A
    from unicorn import UcError, UC_PROT_ALL
    REGS = [getattr(A, f'UC_ARM_REG_R{i}') for i in range(13)] + [A.UC_ARM_REG_SP, A.UC_ARM_REG_LR]
    DREGS = [getattr(A, f'UC_ARM_REG_D{i}') for i in range(32)]
    out = []
    for sid, word, st, seed in job:
        try:
            out.append(_uc_one(mu, A, REGS, DREGS, sid, word, st, seed))
        except Exception as e:          # (an error outside emu_start: report it as a fault, as a plain string)
            out.append((sid, f'harness: {type(e).__name__} {e}'))
        r = out[-1][1]
        if isinstance(r, str) or (r[2] & 0x20):
            # a fault or a switch to Thumb can leave state behind in Unicorn: start the next sample on a fresh one
            global _mu
            _mu = None
            mu = _uc()
    return out


def _uc_one(mu, A, REGS, DREGS, sid, word, st, seed):
    from unicorn import UcError, UC_PROT_ALL
    regs, flags, fpscr, d = st
    if True:
        mu._k_seed, mu._k_word = seed, word
        mu._k_pages = {}
        page = CODE & ~0xFFF
        data = fill_page(page, seed, word)
        mu.mem_map(page, 0x1000, UC_PROT_ALL)
        mu.mem_write(page, data)
        mu._k_pages[page] = data
        mu.reg_write(A.UC_ARM_REG_CPSR, flags | 0x10)
        for i, rg in enumerate(REGS):
            mu.reg_write(rg, regs[i])
        for i, rg in enumerate(DREGS):
            mu.reg_write(rg, d[i])
        mu.reg_write(A.UC_ARM_REG_FPSCR, fpscr)
        err = None
        try:
            mu.emu_start(CODE, CODE + 4, count=1)
        except UcError as e:
            err = str(e)
        if err is None:
            r = [mu.reg_read(rg) for rg in REGS]
            pc = mu.reg_read(A.UC_ARM_REG_PC)
            cpsr = mu.reg_read(A.UC_ARM_REG_CPSR)
            fp = mu.reg_read(A.UC_ARM_REG_FPSCR)
            dd = [mu.reg_read(rg) for rg in DREGS]
            changes = []
            for pg, init in mu._k_pages.items():
                fin = bytes(mu.mem_read(pg, 0x1000))
                if fin != init:
                    a = np.frombuffer(fin, dtype=np.uint8)
                    b = np.frombuffer(init, dtype=np.uint8)
                    for k in np.nonzero(a != b)[0]:
                        changes.append((pg + int(k), int(a[k])))
            res = (r, pc & ~1, cpsr, fp, dd, sorted(changes))
        for pg in mu._k_pages:
            mu.mem_unmap(pg, 0x1000)
        mu._k_pages = {}
        return (sid, err if err is not None else res)


# Encodings the lifter handles but the game's modules don't use: added as seeds so their classes are tested too
# (random variants of them fill the class). Written from the Arm ARM encoding diagrams.
EXTRA_SEEDS = (
    [0xFA000010, 0xFB000010] +                                               # blx imm (to Thumb: faults, skipped)
    [0xE6110F12, 0xE6510F92, 0xE6310F12, 0xE6610FF2, 0xE6210F32, 0xE6710F72,  # parallel add/sub
     0xE6520F52, 0xE6320F72, 0xE6620FF2] +
    [0xE6810FB2] +                                                           # sel
    [0xE7003112, 0xE700F112, 0xE7003152, 0xE7003132, 0xE7403112] +          # smlad, smuad, smlsd, smladx, smlald
    [0xE780F211, 0xE7803211] +                                               # usad8, usada8
    [0xF2920003, 0xF3920003, 0xF2920C03, 0xF2920803, 0xF2920203, 0xF2920703,  # neon long: vaddl vmull vmlal ...
     0xF2A20003, 0xF2920103, 0xF2920A03, 0xF2920E03] +
    [0xF2920D03, 0xF2920903, 0xF2920B03, 0xF2A20D03] +                       # vqdmull, vqdmlal, vqdmlsl
    [0xF3B40201, 0xF3B40281, 0xF3B40601, 0xF3B80241, 0xF3B00601] +           # vpaddl, vpadal
    [0xEEB20A60, 0xEEB20AE0, 0xEEB30A60, 0xEEB30AE0, 0xF3B60600, 0xF3B60700] +  # vcvtb/t, neon f16
    [0xEEBA0A40 | op << 18 | u << 16 | sf << 8 | sx << 7 | i << 5 | imm
     for op in (0, 1) for u in (0, 1) for sf in (0, 1) for sx in (0, 1) for i, imm in ((0, 5), (1, 0xC))]  # vcvt fixed
)


def not_on_hardware(w, regs):
    """Why a random state makes this memory access one the Switch never does, or None. Such samples are not compared:
    an access that runs past the top of the 4 GiB space (Unicorn wraps it to address 0; the C side doesn't), and LDM /
    STM from an address that isn't word aligned (an alignment fault on hardware; Unicorn rounds it down)."""
    rn = (w >> 16) & 15
    base = regs[rn] if rn < 15 else CODE + 8
    cond = w >> 28
    if cond != 15 and (w & 0x0E000000) == 0x08000000:                 # LDM / STM
        if base & 3:
            return 'skipped: unaligned LDM/STM base'
        if base >= 0xFFFFFFC0 or base < 0x40:
            return 'skipped: access past 4 GiB'
    if cond != 15 and (w & 0x0E000E00) == 0x0C000A00 and base >= 0xFFFFFF00:   # VLDM / VSTM / VLDR / VSTR
        return 'skipped: access past 4 GiB'
    if (w & 0xFF100000) in (0xF4000000, 0xF4100000) and base >= 0xFFFFFFC0:     # NEON load / store
        return 'skipped: access past 4 GiB'
    return None


def sample_state(seed, i):
    """The state and memory seed of sample i (made the same way wherever it's needed)."""
    r = random.Random((seed << 40) ^ (i * 0x9E3779B97F4A7C15 & ((1 << 64) - 1)))
    return rnd_state(r), r.getrandbits(32)


UC_STATUS = {'ok': 0, 'fault': 1, 'thumb': 2}


def chunk_unicorn(job):
    """Write in_<k>.bin for the C host and uc_<k>.bin (Unicorn's results, the C host's format) for a chunk."""
    k, start, test_ids, seed, outdir, words, cls_ids = job
    fin = open(os.path.join(outdir, f'in_{k}.bin'), 'wb')
    fuc = open(os.path.join(outdir, f'uc_{k}.bin'), 'wb')
    status = bytearray()
    faults = collections.Counter()
    batch = []
    skipped = {}
    for j, ti in enumerate(test_ids):
        st, ms = sample_state(seed, start + j)
        regs, flags, fpscr, d = st
        fin.write(IN_FMT.pack(ti, ms, *regs, flags, fpscr, *d))
        why = not_on_hardware(words[j], regs)
        if why:
            skipped[j] = why
        batch.append((start + j, words[j], st, ms))
    for j, ((sid, r), _b) in enumerate(zip(uc_run(batch), batch)):
        if j in skipped:
            r = skipped[j]
        if isinstance(r, str) or (r[2] & 0x20):
            faults[(cls_ids[j], r if isinstance(r, str) else 'switched to Thumb')] += 1
            status.append(1 if isinstance(r, str) else 2)
            fuc.write(OUT_FMT.pack(*([0] * 50), 0))
            continue
        status.append(0)
        regs, pc, cpsr, fp, dd, changes = r
        fuc.write(OUT_FMT.pack(*regs, pc, cpsr, fp, *dd, len(changes)))
        for ad, v in changes:
            fuc.write(struct.pack('<IB', ad, v))
    fin.close()
    fuc.close()
    open(os.path.join(outdir, f'st_{k}.bin'), 'wb').write(bytes(status))
    return faults


def read_results(path, n):
    out = []
    with open(path, 'rb') as f:
        for _ in range(n):
            v = OUT_FMT.unpack(f.read(OUT_FMT.size))
            ch = [struct.unpack('<IB', f.read(5)) for _k in range(v[-1])]
            out.append((list(v[0:15]), v[15], v[16], v[17], list(v[18:50]), sorted(ch)))
    return out


def chunk_compare(job):
    k, start, cls_ids, seed, outdir, words = job
    n = len(cls_ids)
    status = open(os.path.join(outdir, f'st_{k}.bin'), 'rb').read()
    ucr = read_results(os.path.join(outdir, f'uc_{k}.bin'), n)
    cr_all = read_results(os.path.join(outdir, f'c_{k}.bin'), n)
    stats = collections.Counter()
    fails = collections.defaultdict(list)
    try:
        import capstone
        cs = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_ARM)
        dis = lambda w: ' '.join(next(cs.disasm_lite(struct.pack('<I', w), CODE), (0, 0, '?', ''))[2:])
    except Exception:
        dis = lambda w: '?'
    for j in range(n):
        ci = cls_ids[j]
        if status[j]:
            continue                 # counted by chunk_unicorn
        u, cr = ucr[j], cr_all[j]
        diffs = []
        for r in range(15):
            if u[0][r] != cr[0][r]:
                diffs.append(f'r{r} uc={u[0][r]:08x} c={cr[0][r]:08x}')
        if u[1] != cr[1]:
            diffs.append(f'pc uc={u[1]:08x} c={cr[1]:08x}')
        if (u[2] & FLAGS_CMP) != (cr[2] & FLAGS_CMP):
            diffs.append(f'flags uc={u[2] & FLAGS_CMP:08x} c={cr[2] & FLAGS_CMP:08x}')
        if (u[3] & FPSCR_CMP) != (cr[3] & FPSCR_CMP):
            diffs.append(f'fpscr uc={u[3] & FPSCR_CMP:08x} c={cr[3] & FPSCR_CMP:08x}')
        for r in range(32):
            if u[4][r] != cr[4][r]:
                diffs.append(f'd{r} uc={u[4][r]:016x} c={cr[4][r]:016x}')
        if u[5] != cr[5]:
            us, cs_ = dict(u[5]), dict(cr[5])
            bad = sorted(set(us.items()) ^ set(cs_.items()))[:4]
            diffs.append(f'mem {len(u[5])} vs {len(cr[5])} changed bytes, e.g. ' +
                         ', '.join(f'{ad:08x}:uc={us.get(ad, -1)} c={cs_.get(ad, -1)}' for ad, _ in bad))
        if diffs:
            stats[(ci, 'mismatch')] += 1
            if len(fails[ci]) < 12:
                (regs, flags, fpscr, d), _ = sample_state(seed, start + j)
                w = words[j]
                fails[ci].append(f'  {w:08x} {dis(w):40s} | ' + '; '.join(diffs[:6]) +
                                 f'\n      in: r={",".join(f"{x:x}" for x in regs)} flags={flags:08x} fpscr={fpscr:08x}')
        else:
            stats[(ci, 'pass')] += 1
    return stats, dict(fails)


def uc_valid(words):
    """The words Unicorn accepts as instructions (an UNDEFINED encoding raises UC_ERR_INSN_INVALID whatever the
    state; one benign state is enough to tell)."""
    st = ([0x10000000 + 0x100 * i for i in range(13)] + [0x20000000, 0x30000000], 0x00000000, 0, [0] * 32)
    # (with the condition forced to "always": a skipped conditional instruction would hide that it's UNDEFINED)
    al = [w if (w >> 28) == 0xF else (w & 0x0FFFFFFF) | 0xE0000000 for w in words]
    res = uc_run([(i, w, st, 1) for i, w in enumerate(al)])
    return [w for w, (_, r) in zip(words, res) if not (isinstance(r, str) and 'INSN_INVALID' in r)]


# ---------------------------------------------------------------------- C side
def render_test(lifter, word):
    ins = lifter.lift(word, CODE)
    nxt = CODE + 4
    k = ins.kind
    if k == 'op':
        body = f'{ins.code} c->pc = 0x{nxt:x}u;'
    elif k == 'b':
        body = f'c->pc = 0x{ins.target:x}u;'
    elif k == 'bl':
        body = f'c->r[14] = 0x{nxt:x}u; c->pc = 0x{ins.target:x}u;'
    elif k == 'calli':
        body = f'{ins.code} c->r[14] = 0x{nxt:x}u;'
    elif k in ('ret', 'jmpi'):
        body = ins.code
    else:
        raise Unsupported(f'kind {k}')
    from a32 import COND_C
    if ins.cond != 14:
        body = f'if ({COND_C[ins.cond]}) {{ {body} }} else {{ c->pc = 0x{nxt:x}u; }}'
    return body


def build_host(words, outdir, lifter, cc, jobs):
    gdir = os.path.join(outdir, 'gen')
    os.makedirs(gdir, exist_ok=True)
    per = 2000
    nfiles = (len(words) + per - 1) // per
    srcs = []
    for f in range(nfiles):
        lines = ['#include "cpu.h"\n']
        for i in range(f * per, min(len(words), (f + 1) * per)):
            lines.append(f'void dt_{i}(Cpu *c) {{ uint8_t *const M = rt_mem; (void)M; {render_test(lifter, words[i])} }}\n')
        p = os.path.join(gdir, f'dt_{f:03d}.c')
        txt = ''.join(lines)
        if not os.path.exists(p) or open(p).read() != txt:
            open(p, 'w').write(txt)
        srcs.append(p)
    idx = ['#include "cpu.h"\n', 'typedef void (*TestFn)(Cpu *);\n']
    idx += [f'void dt_{i}(Cpu *c);\n' for i in range(len(words))]
    idx.append('const TestFn dt_tests[] = {' + ','.join(f'dt_{i}' for i in range(len(words))) + '};\n')
    idx.append('const uint32_t dt_words[] = {' + ','.join(f'0x{w:08x}u' for w in words) + '};\n')
    idx.append(f'const uint32_t dt_count = {len(words)};\n')
    p = os.path.join(gdir, 'dt_index.c')
    open(p, 'w').write(''.join(idx))
    srcs.append(p)
    srcs.append(os.path.join(HERE, 'difftest_host.c'))
    inc = os.path.join(ENGINE, 'runtime')
    flags = ['-O1', '-frounding-math', '-fno-strict-aliasing', '-mavx2', '-mfma', '-w', f'-I{inc}']
    objs = []
    procs = []
    for s in srcs:
        o = os.path.join(gdir, os.path.basename(s) + '.o')
        objs.append(o)
        if os.path.exists(o) and os.path.getmtime(o) > max(os.path.getmtime(s), *(os.path.getmtime(os.path.join(inc, h)) for h in ('cpu.h', 'a32rt.h', 'a32fp.h', 'a32neon.h'))):
            continue
        procs.append(subprocess.Popen([cc, '-c', s, '-o', o] + flags))
        while len([p for p in procs if p.poll() is None]) >= jobs:
            time.sleep(0.05)
    for p in procs:
        if p.wait() != 0:
            sys.exit('difftest: compile failed')
    exe = os.path.join(outdir, 'difftest_host.exe')
    subprocess.check_call([cc, '-o', exe] + objs)
    return exe


# ---------------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exefs', default=os.path.join(REPO, 'build', 'dump', 'exefs'))
    ap.add_argument('--per-class', type=int, default=10000)
    ap.add_argument('--words', type=int, default=2500, help='distinct encodings per class at most')
    ap.add_argument('--only', default='')
    ap.add_argument('--out', default=os.path.join(REPO, 'build', 'engine', 'difftest'))
    ap.add_argument('--jobs', type=int, default=max(1, os.cpu_count() - 2))
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--cc', default=CC)
    a = ap.parse_args()
    t0 = time.time()
    os.makedirs(a.out, exist_ok=True)
    rng = random.Random(a.seed)
    lifter = Lifter()

    # 1. instruction words from the player's modules, by class
    words = set()
    for name in ('main', 'sdk', 'subsdk0', 'rtld'):
        p = os.path.join(a.exefs, name)
        if not os.path.exists(p):
            continue
        n = Nso(p)
        t = np.frombuffer(bytes(n.image[n.text[0]:n.text[0] + n.text[1]]), dtype='<u4')
        words.update(int(x) for x in np.unique(t))
    words.update(EXTRA_SEEDS)
    by_cls = collections.defaultdict(list)
    for w in words:
        try:
            ins = lifter.lift(w, CODE)
        except Unsupported:
            continue
        except Exception as e:
            print(f'lifter error on {w:08x}: {e!r}')
            raise
        if ins.cls in SKIP or ins.kind == 'trap':
            continue
        by_cls[ins.cls].append(w)
    only = set(x for x in a.only.split(',') if x)
    if only:
        by_cls = {k: v for k, v in by_cls.items() if k in only}
    print(f'{len(words)} distinct words, {len(by_cls)} classes ({time.time() - t0:.0f}s)')

    # 2. per class: game encodings plus random variants of them
    def mutate(w):
        uncond = (w >> 28) == 0xF
        hi = 24 if uncond else 28
        for _ in range(rng.randint(1, 6)):
            w ^= 1 << rng.randrange(0, hi)
        if not uncond and rng.random() < 0.25:
            w = (w & 0x0FFFFFFF) | (rng.randrange(0, 15) << 28)
        return w

    tests, samples = [], []      # tests: distinct words; samples: (test index, cls)
    test_idx = {}
    cand = {}
    for cls, ws in sorted(by_cls.items()):
        ws = sorted(ws)
        chosen = set(rng.sample(ws, min(len(ws), a.words // 2)))
        tries = 0
        while len(chosen) < 2 * a.words and tries < a.words * 60:
            tries += 1
            m = mutate(rng.choice(ws))
            if m in chosen:
                continue
            try:
                ins = lifter.lift(m, CODE)
            except (Unsupported, KeyError, IndexError):
                continue
            if ins.cls == cls and ins.kind != 'trap':
                chosen.add(m)
        cand[cls] = sorted(chosen)
    # drop encodings Unicorn calls UNDEFINED (random variants can land on reserved encodings)
    with mp.Pool(a.jobs) as pool:
        valid = pool.map(uc_valid, [cand[k] for k in sorted(cand)])
    cls_words = {}
    rejected = {}
    for k, v in zip(sorted(cand), valid):
        game = set(by_cls[k])
        keep_game = [w for w in v if w in game]
        keep_mut = [w for w in v if w not in game]
        rng.shuffle(keep_mut)
        cls_words[k] = sorted(keep_game + keep_mut[:max(0, a.words - len(keep_game))])
        rejected[k] = len(cand[k]) - len(v)
    for cls, ws in list(cls_words.items()):
        if not ws:
            del cls_words[cls]
            continue
        for w in ws:
            if w not in test_idx:
                test_idx[w] = len(tests)
                tests.append(w)

    # 3. a short pilot per class: how many samples Unicorn finishes (alignment faults, Thumb switches)
    classes = sorted(cls_words)
    pilot_jobs = []
    for ci, cls in enumerate(classes):
        ws = cls_words[cls]
        pilot_jobs.append([(k, ws[k % len(ws)], rnd_state(rng), rng.getrandbits(32)) for k in range(400)])
    with mp.Pool(a.jobs) as pool:
        pilot = pool.map(uc_run, pilot_jobs)
    sample_test, sample_cls = [], []
    for ci, cls in enumerate(classes):
        ok = sum(1 for _, r in pilot[ci] if not isinstance(r, str) and not (r[2] & 0x20))
        frac = max(ok / len(pilot[ci]), 0.1)
        ws = cls_words[cls]
        reps = max(1, math.ceil(a.per_class * 1.25 / frac / len(ws)))
        for w in ws:
            sample_test += [test_idx[w]] * reps
            sample_cls += [ci] * reps
    nsamp = len(sample_test)
    print(f'{len(tests)} test encodings, {nsamp} samples ({time.time() - t0:.0f}s)')

    # 4. chunks: each worker makes its states (from the sample index), writes the C host's input and runs Unicorn
    nchunk = max(a.jobs * 4, 1)
    step = (nsamp + nchunk - 1) // nchunk
    chunks = []
    for k, s in enumerate(range(0, nsamp, step)):
        e = min(nsamp, s + step)
        chunks.append((k, s, sample_test[s:e], a.seed, a.out, [tests[t] for t in sample_test[s:e]], sample_cls[s:e]))
    with mp.Pool(a.jobs) as pool:
        res_async = pool.map_async(chunk_unicorn, chunks)
        exe = build_host(tests, a.out, lifter, a.cc, a.jobs)
        print(f'C host built ({time.time() - t0:.0f}s)', flush=True)
        fault_parts = res_async.get()
        print(f'Unicorn ran ({time.time() - t0:.0f}s)', flush=True)
        hosts = []
        for k, *_ in chunks:
            hosts.append(subprocess.Popen([exe, os.path.join(a.out, f'in_{k}.bin'), os.path.join(a.out, f'c_{k}.bin'), hex(CODE)]))
            while len([p for p in hosts if p.poll() is None]) >= a.jobs:
                time.sleep(0.05)
        for p in hosts:
            if p.wait() != 0:
                sys.exit('difftest: the C host failed')
        print(f'C host ran ({time.time() - t0:.0f}s)', flush=True)
        cmp_parts = pool.map(chunk_compare, [(k, s, cl, a.seed, a.out, ws) for k, s, st, _sd, _o, ws, cl in chunks])

    # 5. totals
    stats = collections.defaultdict(collections.Counter)
    fails = collections.defaultdict(list)
    fault_kinds = collections.defaultdict(collections.Counter)
    for part in fault_parts:
        for (ci, kind), v in part.items():
            fault_kinds[classes[ci]][kind] += v
            stats[classes[ci]]['unicorn_fault'] += v
    for st_part, fail_part in cmp_parts:
        for (ci, key), v in st_part.items():
            stats[classes[ci]][key] += v
        for ci, msgs in fail_part.items():
            fails[classes[ci]] += msgs[:max(0, 12 - len(fails[classes[ci]]))]
    samples = range(nsamp)
    lines = [f'A32 differential test vs Unicorn: {len(tests)} encodings, {nsamp} samples, seed {a.seed}', '']
    lines.append(f'{"class":24s} {"encodings":>9s} {"compared":>9s} {"pass":>9s} {"mismatch":>9s} {"uc fault":>9s}')
    total = collections.Counter()
    for cls in sorted(stats):
        s = stats[cls]
        cmpd = s['pass'] + s['mismatch']
        total.update(s)
        flag = '' if s['mismatch'] == 0 and cmpd >= a.per_class else ('  <-- MISMATCH' if s['mismatch'] else '  <-- under target')
        lines.append(f'{cls:24s} {len(cls_words[cls]):9d} {cmpd:9d} {s["pass"]:9d} {s["mismatch"]:9d} {s["unicorn_fault"]:9d}{flag}')
    lines.append(f'{"TOTAL":24s} {len(tests):9d} {total["pass"] + total["mismatch"]:9d} {total["pass"]:9d} '
                 f'{total["mismatch"]:9d} {total["unicorn_fault"]:9d}')
    lines.append('')
    lines.append('Samples Unicorn did not finish (not compared): alignment faults on a random base address, and')
    lines.append('interworking into Thumb when a random odd value is loaded into pc. The game does neither.')
    for cls in sorted(fault_kinds):
        lines.append(f'  {cls}: ' + ', '.join(f'{k} {v}' for k, v in fault_kinds[cls].most_common(3)))
    lines.append('')
    for cls in sorted(fails):
        lines.append(f'== {cls}')
        lines += fails[cls]
    rep = '\n'.join(lines) + '\n'
    open(os.path.join(a.out, 'report.txt'), 'w').write(rep)
    print('\n'.join(lines[:len(stats) + 5]))
    print(f'report: {os.path.join(a.out, "report.txt")} ({time.time() - t0:.0f}s)')
    sys.exit(1 if total['mismatch'] else 0)


if __name__ == '__main__':
    main()
