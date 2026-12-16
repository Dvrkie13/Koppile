# Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the generator's shape (tools/gen.py): functions found by a fixpoint
#   over all branch and call targets, one C function per guest function, chunked files, address tables, checked hooks.
# Copyright (c) 2026 Koppile contributors (MIT): the AArch32 version (exidx, REL, literal pools, A32 switch tables).
"""Generate C for the game's modules.

    python -I engine/tools/gen.py [--exefs DIR] [--out build/engine/gen] [--modules main,sdk,...] [--limit N]

Writes <module>_NNN.c (the functions), <module>_table.c (guest address -> C function), koppile_modules.c, and
coverage.txt (every instruction reached, by class, and every one the lifter refused, by reason) into --out.
Nothing it writes may be committed: it is made from the player's game files.
"""
import argparse
import collections
import io
import os
import re
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from a32 import COND_C, Insn, Lifter, Unsupported, bit, bits, hx, sext  # noqa: E402
from layout import layout  # noqa: E402

REPO = os.path.dirname(os.path.dirname(HERE))
R_ARM_ABS32, R_ARM_GLOB_DAT, R_ARM_JUMP_SLOT, R_ARM_RELATIVE = 2, 21, 22, 23


def fname(a):
    return f'f_{a:08x}'


def write_if_changed(path, text):
    """Unchanged files keep their time stamp, so the build only recompiles what changed."""
    try:
        with open(path, encoding='utf-8') as f:
            if f.read() == text:
                return
    except FileNotFoundError:
        pass
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


class Module:
    def __init__(self, name, base, nso):
        self.name = name
        self.nso = nso
        self.base = base
        self.lo = base + nso.text[0]
        self.hi = base + nso.text[0] + nso.text[1]
        self.words = struct.unpack_from(f'<{nso.text[1] // 4}I', bytes(nso.image), nso.text[0])
        self.lifter = Lifter()
        self.cache = {}
        self.refused = {}            # address -> reason (instructions reached that the lifter refused)
        self.unresolved = []         # indexed jumps whose table wasn't understood (they go through rt_dispatch)
        self.data = set()            # text addresses known to hold data (literal pools, jump tables)
        self.stats = collections.Counter()
        # the module header: word 1 is MOD0's offset, then MOD0 itself (7 words); never code
        mod0 = getattr(nso, 'mod0', 8)
        for off in [4] + list(range(mod0, mod0 + 0x1C, 4)):
            if self.in_text(base + off):
                self.data.add(base + off)

    def in_text(self, a):
        return self.lo <= a < self.hi and a % 4 == 0

    def word(self, a):
        return self.words[(a - self.lo) // 4]

    def lift(self, a):
        ins = self.cache.get(a)
        if ins is None:
            try:
                ins = self.lifter.lift(self.word(a), a)
            except Unsupported as e:
                ins = Insn('trap', f'rt_udf(c, {hx(a)}, "{str(e)[:60]}");', cls='refused')
                ins.cond = 14
                self.refused[a] = str(e)
            self.cache[a] = ins
        return ins

    def image_u32(self, a):
        return struct.unpack_from('<I', self.nso.image, a - self.base)[0]

    # ------------------------------------------------------------ where functions start
    def seeds(self):
        n, b = self.nso, self.base
        s = set(b + off for off in n.exidx_functions())
        s.add(b)                                    # the module's entry: offset 0 (`b start`, then the MOD0 offset)
        for name, info, shndx, value, size in n.syms:
            if shndx and (info & 0xF) == 2:
                s.add(b + value)
        for off, typ, sym, add in n.relocs:
            if typ == R_ARM_RELATIVE:
                s.add(b + add)
            elif typ in (R_ARM_ABS32, R_ARM_GLOB_DAT, R_ARM_JUMP_SLOT) and sym:
                name, info, shndx, value, size = n.syms[sym]
                if shndx:
                    s.add(b + value + (add if typ == R_ARM_ABS32 else 0))
                if typ == R_ARM_JUMP_SLOT:
                    s.add(b + add)          # the GOT entry's initial value: PLT[0] (lazy binding), which has no exidx
        bl = 0
        for i, w in enumerate(self.words):              # every BL (cond AL) in the text
            if (w & 0xFF000000) == 0xEB000000:
                t = self.lo + i * 4 + 8 + sext(w & 0xFFFFFF, 24) * 4
                if self.in_text(t):
                    s.add(t)
                    bl += 1
        self.stats['seed_bl'] = bl
        # PIC addresses as rtld makes them: `bl next; .word off; ldr rX, [lr]; add rX, rX, lr` -> lr + off. A code
        # address made this way is handed on as a pointer (rtld passes its init callback to the sdk like this).
        ws = self.words
        for i in range(len(ws) - 3):
            if ws[i] == 0xEB000000 and (ws[i + 2] & 0xFFFF0FFF) == 0xE59E0000:
                rx = (ws[i + 2] >> 12) & 15
                if ws[i + 3] == (0xE080000E | rx << 16 | rx << 12):
                    t = (self.lo + i * 4 + 4 + int(ws[i + 1])) & 0xFFFFFFFF
                    if self.in_text(t):
                        s.add(t)
        return set(a for a in s if self.in_text(a))

    # ------------------------------------------------------------ switch tables
    def _bound(self, a, entry, idx, jump_cond):
        """Number of cases of a switch on register idx whose jump is at a: from the `cmp idx, #N` before it and the
        condition that guards the jump (on the jump itself, or a branch to the default case in between)."""
        # registers holding the same value as idx: plain register copies (MOV rd, rm) near the jump
        idxs = {idx}
        lo = max(entry, a - 4 * 32)
        changed = True
        while changed:
            changed = False
            for p in range(lo, a, 4):
                w = self.word(p)
                if (w & 0xFFEF0FF0) == 0xE1A00000:
                    rd, rm = bits(w, 12, 4), w & 15
                    for x, y in ((rd, rm), (rm, rd)):
                        if x in idxs and y not in idxs and y != 15:
                            idxs.add(y)
                            changed = True
        k = a - 4
        guard = jump_cond
        near = a                               # the window's end: the jump, or the branch into its block
        while k >= entry and near - k <= 4 * 32:
            w = self.word(k)
            ins = self.lift(k)
            # CMP idx, #imm (A1): cond 0011 0101 Rn 0000 rot imm8
            n = None
            if (w & 0x0FF0F000) == 0x03500000 and bits(w, 16, 4) in idxs:
                rot = bits(w, 8, 4) * 2
                imm = bits(w, 0, 8)
                n = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm
            elif (w & 0x0FF0FFF0) == 0x01500000 and bits(w, 16, 4) in idxs:
                n = self._reg_const(k, entry, w & 15)          # CMP idx, rX with rX = movw/mov #imm before it
                if n is None:
                    return None
            if n is not None:
                if guard in (9, 8):            # jump if LS (<= n) / skip to default if HI (> n): n + 1 cases
                    return n + 1
                if guard in (3, 2):            # jump if CC (< n) / skip if CS (>= n): n cases
                    return n
                return None
            if ins.kind in ('b', 'ret', 'jmpi') and ins.cond in (8, 2) and guard == 14:
                guard = ins.cond               # (b / bx lr / ... HI or CS: leaves for the default case)
            elif ins.kind in ('bl', 'calli', 'ret', 'jmpi', 'trap'):
                return None
            elif ins.kind == 'b' and ins.cond == 14:
                # the jump's block isn't reached by falling through: continue from the conditional branch into it
                # (`cmp idx, #N ; bls block` earlier in the function), with that branch as the guard
                if guard != 14:
                    return None
                into = [p for p in range(entry, a, 4) if self.lift(p).kind == 'b' and self.lift(p).target == k + 4]
                if len(into) != 1 or self.word(into[0]) >> 28 not in (9, 3):
                    return None
                guard = self.word(into[0]) >> 28
                k = near = into[0]
            k -= 4
        return None

    def _reg_const(self, at, entry, r):
        """The constant register r holds at `at`, if a MOVW / MOV #imm sets it shortly before (no other write)."""
        k = at - 4
        while k >= entry and at - k <= 4 * 8:
            w = self.word(k)
            if (w >> 28) == 14 and bits(w, 12, 4) == r:
                if (w & 0x0FF00000) == 0x03000000:                       # MOVW
                    return (bits(w, 16, 4) << 12) | bits(w, 0, 12)
                if (w & 0x0FFF0000) == 0x03A00000:                       # MOV #imm
                    rot = bits(w, 8, 4) * 2
                    imm = bits(w, 0, 8)
                    return ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm
                return None
            k -= 4
        return None

    def switch_targets(self, a, entry, ins):
        """Targets of a jump at a that indexes a table, or None. Three forms:
           addls pc, pc, rI, lsl #2 ; b default ; b case0 ; b case1 ...      (a table of branches after the jump)
           ldrls pc, [pc, rI, lsl #2] ; b default ; .word case0 ...           (absolute addresses, relocated)
           adr rA, T ; ldr rB, [rA, rI, lsl #2] ; add pc, rA, rB              (offsets from T)"""
        w = self.word(a)
        cond = w >> 28
        # add pc, pc, rI, lsl #2
        if (w & 0x0FFFFFF0) == 0x008FF100:
            idx = w & 15
            n = self._bound(a, entry, idx, cond)
            if n is None or n > 4096:
                return None
            return [a + 8 + 4 * i for i in range(n)]
        # ldr pc, [pc, rI, lsl #2]
        if (w & 0x0FFFFFF0) == 0x079FF100:
            idx = w & 15
            n = self._bound(a, entry, idx, cond)
            if n is None or n > 4096:
                return None
            ts = []
            for i in range(n):
                p = a + 8 + 4 * i
                if not self.in_text(p):
                    return None
                self.data.add(p)
                ts.append(self.base + self.image_u32(p) if self.relocated(p) else self.image_u32(p))
            return ts
        # add pc, rA, rB (the hint from the lifter)
        if ins.table_hint and ins.table_hint[0] == 'addpc':
            _, ra, rb = ins.table_hint
            if ra == 15:
                return None
            ldr_at = adr_at = None
            idx = None
            k = a - 4
            while k >= entry and a - k <= 4 * 24:
                wk = self.word(k)
                # LDR rB, [rA, rI, lsl #2]: cond 0111 1001 Rn Rt 00010 00 0 Rm
                if ldr_at is None and (wk & 0x0FF00FF0) == 0x07900100 and bits(wk, 12, 4) == rb and bits(wk, 16, 4) == ra:
                    ldr_at, idx = k, wk & 15
                # ADR rA, T (ADD rA, pc, #imm)
                elif adr_at is None and (wk & 0x0FFF0000) == 0x028F0000 and bits(wk, 12, 4) == ra:
                    rot = bits(wk, 8, 4) * 2
                    imm = bits(wk, 0, 8)
                    imm = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm
                    adr_at = (k, k + 8 + imm)
                k -= 4
                if ldr_at is not None and adr_at is not None:
                    break
            if ldr_at is None or adr_at is None:
                return None
            n = self._bound(adr_at[0] if adr_at[0] < ldr_at else ldr_at, entry, idx, 14)
            if n is None or n > 4096:
                return None
            t0 = adr_at[1]
            ts = []
            for i in range(n):
                p = t0 + 4 * i
                if not self.in_text(p):
                    return None
                self.data.add(p)
                ts.append((t0 + self.image_u32(p)) & 0xFFFFFFFF)
            return ts
        # adr rX, END ; sub rX, rX, rK, lsl #s ... ; bx rX   (compiler-rt's unrolled division: a jump k equal steps back
        # from END, into the steps that follow the jump)
        if (w & 0x0FFFFFF0) == 0x012FFF10 and (w & 15) not in (14, 15):
            rx = w & 15
            stride, t_end = 0, None
            k = a - 4
            while k >= entry and a - k <= 4 * 8:
                wk = self.word(k)
                if (wk & 0x0FF00070) == 0x00400000 and bits(wk, 16, 4) == rx and bits(wk, 12, 4) == rx:
                    stride += 1 << bits(wk, 7, 5)                       # sub rX, rX, rK, lsl #s
                elif (wk & 0x0FFF0000) == 0x028F0000 and bits(wk, 12, 4) == rx:
                    rot = bits(wk, 8, 4) * 2
                    imm = bits(wk, 0, 8)
                    imm = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm
                    t_end = k + 8 + imm
                    break
                elif bits(wk, 12, 4) == rx:                             # rX set some other way: not this form
                    return None
                k -= 4
            if t_end is None or not stride or stride % 4:
                return None
            ts = [t_end - stride * i for i in range(64) if t_end - stride * i > a]
            return ts if all(self.in_text(t) for t in ts) else None
        return None

    def relocated(self, p):
        if not hasattr(self, '_relative'):
            self._relative = set(self.base + off for off, typ, sym, add in self.nso.relocs if typ == R_ARM_RELATIVE)
        return p in self._relative

    # ------------------------------------------------------------ one function
    def scan(self, entry, end):
        """Follow the code from entry (it never leaves [entry, end)): (reached, labels, outside targets, tables)."""
        reached, labels, ext, tables = set(), {entry}, set(), {}
        work = [entry]
        while work:
            a = work.pop()
            while entry <= a < end and a not in reached:
                if a in self.data:
                    self.stats['ran_into_data'] += 1
                    break
                reached.add(a)
                ins = self.lift(a)
                if ins.reads_pc_lit:
                    la, size = ins.reads_pc_lit
                    for p in range(la & ~3, la + size, 4):
                        if self.in_text(p):
                            self.data.add(p)
                k = ins.kind
                nxt = a + 4
                if k in ('b', 'bl'):
                    t = ins.target
                    if k == 'b' and entry <= t < end:
                        labels.add(t)
                        work.append(t)
                    elif self.in_text(t):
                        ext.add(t)
                    if k == 'b' and ins.cond == 14:
                        break
                elif k == 'jmpi':
                    ts = self.switch_targets(a, entry, ins)
                    if ts is not None and all(entry <= t < end for t in ts):
                        tables[a] = sorted(set(ts))
                        labels.update(ts)
                        work.extend(ts)
                        self.stats['switch_tables'] += 1
                    elif ts is not None:
                        tables[a] = sorted(set(ts))
                        for t in ts:
                            if entry <= t < end:
                                labels.add(t)
                                work.append(t)
                            elif self.in_text(t):
                                ext.add(t)
                        self.stats['switch_tables_leaving'] += 1
                    else:
                        w = self.word(a)
                        if ((w & 0x0FFFFFF0) in (0x008FF100, 0x079FF100)) or ins.table_hint:
                            self.stats['switch_unresolved'] += 1
                            self.unresolved.append(a)
                        self.stats['jmpi_dispatch'] += 1
                    if ins.cond == 14:
                        break
                elif k in ('ret', 'trap'):
                    if ins.cond == 14:
                        break
                a = nxt
            else:
                if a >= end and end <= self.hi and a == end:
                    ext.add(end) if self.in_text(end) else None
        return reached, labels, ext, tables

    # ------------------------------------------------------------ C
    def emit_function(self, entry, end, reached, labels, tables, hooks, patches):
        out = [f'void {fname(entry)}(Cpu *c) {{', '    FN_PROLOGUE; (void)M;', f'    FN_ENTER({hx(entry)});']
        refs = set()

        def jump(t):
            if entry <= t < end and t in reached:
                return f'goto L_{t:x};'
            if self.in_text(t) and t in self.starts and not (entry < t < end):
                refs.add(t)
                return f'__attribute__((musttail)) return {fname(t)}(c);'
            return f'c->pc = {hx(t)}; __attribute__((musttail)) return rt_dispatch(c);'

        def dispatch_tail(a):
            ts = tables.get(a)
            if ts:
                cases = ' '.join(f'case {hx(t)}: {jump(t)}' for t in ts)
                return f'switch (c->pc) {{ {cases} default: break; }} __attribute__((musttail)) return rt_dispatch(c);'
            return '__attribute__((musttail)) return rt_dispatch(c);'

        def body(a, ins):
            k = ins.kind
            if k in ('op', 'trap'):
                return ins.code
            if k == 'b':
                return jump(ins.target)
            if k == 'bl':
                t = ins.target
                if self.in_text(t):
                    refs.add(t)
                    return f'c->r[14] = {hx(a + 4)}; {fname(t)}(c);'
                return f'c->r[14] = {hx(a + 4)}; c->pc = {hx(t)}; rt_dispatch(c);'
            if k == 'calli':
                return f'{ins.code} c->r[14] = {hx(a + 4)}; rt_dispatch(c);'
            if k == 'ret':
                return f'{ins.code} return;'
            if k == 'jmpi':
                return f'{ins.code} {dispatch_tail(a)}'
            raise Unsupported(k)

        prev_falls = True
        last = entry - 4
        for a in sorted(reached):
            if a != last + 4 and prev_falls:
                # (cannot happen: a falling-through instruction's next one is reached) keep it safe anyway
                out.append(f'    {jump(last + 4)}')
            ins = self.lift(a)
            if a in labels:
                out.append(f'L_{a:x}:;')
            if a in hooks:          # hook site: the runtime decides; the instruction stays as it is
                word, targets = hooks[a]
                if self.word(a) != word:
                    raise ValueError(f'hook {a:#x}: instruction {self.word(a):#010x}, expected {word:#010x}')
                jumps = ' '.join(f'else if (h_ == {i + 2}) {jump(t)}' for i, t in enumerate(targets))
                code = body(a, ins)
                if ins.cond != 14:
                    code = f'if ({COND_C[ins.cond]}) {{ {code} }}'
                out.append(f'    {{ int h_ = rt_hook(c, {hx(a)}); if (h_ == 0) {{ {code} }} {jumps} }}')
            elif a in patches and patches[a][0] == 'imm':   # a constant a patch group may change (patches.imm_sites)
                k = patches[a][1]
                code = body(a, ins)
                dest = code.split(' = ', 1)[0]
                if ins.cls == 'vmov_imm' and dest.startswith('c->s['):        # vmov.f32 #imm: the value itself
                    code += f' if (rt_imm[{k}]) {dest} = rt_imm[{k}];'
                elif ins.cls == 'movw' and '& 0xFFFFu) |' in code:           # movt: the top half
                    code += f' if (rt_imm[{k}]) {dest} = ({dest} & 0xFFFFu) | (rt_imm[{k}] & 0xFFFF0000u);'
                elif ins.cls == 'vldr' and dest.startswith('c->s[') and 'LD32' in code:   # a float load: times a factor
                    code += f' if (rt_imm[{k}]) {dest} = rt_fmul_bits({dest}, rt_imm[{k}]);'
                elif (self.word(a) & 0x0FF00000) in (0x03A00000, 0x03000000) and (self.word(a) >> 12) & 15 != 15:
                    code += f' if (rt_imm[{k}]) c->r[{(self.word(a) >> 12) & 15}] = rt_imm[{k}];'   # mov / movw rd, #imm
                else:
                    raise ValueError(f'imm site {a:#x}: {code!r} is not a vmov.f32 #imm, movt, vldr s or mov(w) r, #imm')
                if ins.cond != 14:
                    code = f'if ({COND_C[ins.cond]}) {{ {code} }}'
                out.append(f'    {code}  /* imm {k} */')
            elif a in patches:      # replacement code, checked against the original word
                word, code = patches[a]
                if self.word(a) != word:
                    raise ValueError(f'patch {a:#x}: instruction {self.word(a):#010x}, expected {word:#010x}')
                out.append(f'    {code}  /* patch */')
            else:
                code = body(a, ins)
                if ins.cond != 14:
                    code = f'if ({COND_C[ins.cond]}) {{ {code} }}'
                out.append(f'    {code}')
            k = ins.kind
            prev_falls = not (ins.cond == 14 and k in ('b', 'ret', 'jmpi', 'trap'))
            last = a
        if prev_falls:
            out.append(f'    {jump(last + 4)}')
        out.append('}')
        return out, refs


_WATCH = int(os.environ.get('GEN_WATCH', '0'), 16)    # debugging: how the gap pass sees addresses near this one


def build_module(m, hooks, patches, limit, outdir, chunk_fns, chunk_bytes):
    t0 = time.time()
    starts = m.seeds()
    scanned = {}
    rounds = 0
    gaps_done = 0
    while True:
        rounds += 1
        order = sorted(starts)
        new = set()
        for i, a in enumerate(order):
            end = order[i + 1] if i + 1 < len(order) else m.hi
            key = (a, end)
            if key not in scanned:
                scanned[key] = m.scan(a, end)
            new |= scanned[key][2] - starts
        # data found later (literal pools, tables) may sit where an earlier scan walked: rescan those functions
        stale = [k for k, v in scanned.items() if v[0] & m.data]
        for k in stale:
            del scanned[k]
        if not new and not stale and gaps_done < 200:     # (again after each round: a new function can end a gap
                                                           # before the next piece of unreferenced code)
            # Code nothing visibly refers to (reached only through pointers made at run time, as some SDK callbacks
            # are): each run of text that no function reached and that isn't known data starts a function of its own.
            gaps_done = True
            # (only after each function's last reached instruction: a hole inside a function is more likely a case of
            # a switch that wasn't understood, and splitting the function there would lose the cases it did resolve)
            reached = set()
            cur = sorted(starts)
            for i, fa in enumerate(cur):
                v = scanned.get((fa, cur[i + 1] if i + 1 < len(cur) else m.hi))
                if v and v[0]:
                    reached |= v[0]
                    reached.update(range(fa, max(v[0]) + 4, 4))
            prev_covered = True
            for i, w in enumerate(m.words):
                a = m.lo + i * 4
                covered = a in reached or a in m.data or w == 0
                if not covered and prev_covered and a not in starts:
                    new.add(a)
                if _WATCH and abs(a - _WATCH) <= 0x30:
                    print(f'[watch] {a:#x} reached={a in reached} data={a in m.data} start={a in starts} '
                          f'prev_covered={prev_covered} -> {a in new}', file=sys.stderr)
                prev_covered = covered
            m.stats['gap_functions'] += len(new)
        if not new and not stale:
            break
        starts |= new
        if rounds > 400:
            print(f'{m.name}: no fixpoint after 400 rounds', file=sys.stderr)
            break
    order = sorted(starts)
    m.starts = starts
    entries = {}
    for i, a in enumerate(order):
        end = order[i + 1] if i + 1 < len(order) else m.hi
        entries[a] = (end,) + scanned[(a, end)]
    reached_all = set()
    for v in entries.values():
        reached_all |= v[1]
    print(f'{m.name}: {len(entries)} functions, {len(reached_all)} instructions reached, {rounds} rounds, '
          f'{dict(m.stats)}, {time.time() - t0:.0f}s', file=sys.stderr, flush=True)

    if limit:
        order = order[:limit]
    files = []
    fns, size, refs, k = [], 0, set(), 0

    def flush():
        nonlocal fns, size, refs, k
        if not fns:
            return
        text = ['#include "cpu.h"\n']
        text += [f'void {fname(r)}(Cpu *c);\n' for r in sorted(refs | set(a for a, _ in fns))]
        for a, lines in fns:
            text.append('\n'.join(lines) + '\n')
        path = os.path.join(outdir, f'{m.name}_{k:03d}.c')
        write_if_changed(path, ''.join(text))
        files.append(path)
        fns, size, refs, k = [], 0, set(), k + 1

    for a in order:
        end, reached, labels, ext, tables = entries[a]
        lines, r = m.emit_function(a, end, reached, labels, tables, hooks, patches)
        fns.append((a, lines))
        refs |= r
        size += sum(len(x) + 1 for x in lines)
        if len(fns) >= chunk_fns or size >= chunk_bytes:
            flush()
    flush()
    for fn in os.listdir(outdir):          # an earlier run's extra chunks
        mm = re.fullmatch(re.escape(m.name) + r'_(\d{3})\.c', fn)
        if mm and int(mm.group(1)) >= k:
            os.remove(os.path.join(outdir, fn))

    with io.StringIO() as f:
        f.write('#include "rt.h"\n')
        for a in order:
            f.write(f'void {fname(a)}(Cpu *c);\n')
        f.write(f'static const uint32_t addrs[] = {{\n' + ',\n'.join(hx(a) for a in order) + '};\n')
        f.write(f'static const GuestFn fns[] = {{\n' + ',\n'.join(fname(a) for a in order) + '};\n')
        from layout import module_size
        f.write(f'const GameModule mod_{m.name} = {{"{m.name}", {hx(m.base)}, {hx(m.lo)}, {hx(m.hi)}, addrs, fns, '
                f'{len(order)}, {hx(module_size(m.nso))}, "{m.nso.build_id}"}};\n')
        write_if_changed(os.path.join(outdir, f'{m.name}_table.c'), f.getvalue())
    return entries, reached_all


def coverage(mods, results, path):
    lines = ['Lifter coverage: every instruction reached by the analysis, by class, and every one refused.', '']
    total = collections.Counter()
    for m in mods:
        entries, reached = results[m.name]
        cls = collections.Counter(m.lift(a).cls for a in reached)
        refused = collections.Counter(m.refused[a] for a in reached if a in m.refused)
        nref = sum(refused.values())
        text_words = len(m.words)
        lines.append(f'== {m.name}: {len(entries)} functions, {len(reached)} of {text_words} text words reached '
                     f'({100 * len(reached) / text_words:.1f}%; the rest are literal pools, tables and padding), '
                     f'{len(reached) - nref} lifted, {nref} refused')
        total.update(reached=len(reached), refused=nref)
        for c, v in cls.most_common():
            lines.append(f'   {c:24s} {v:9d}')
        # what the unreached words are
        un = collections.Counter()
        runs = []
        run_start = None
        for i, w in enumerate(m.words):
            a = m.lo + i * 4
            if a in reached:
                if run_start is not None:
                    runs.append((a - run_start, run_start))
                    run_start = None
                continue
            if a in m.data:
                un['data (literal pools, tables, header)'] += 1
            elif w == 0:
                un['zero (padding)'] += 1
            else:
                un['other'] += 1
                if run_start is None:
                    run_start = a
                continue
            if run_start is not None:
                runs.append((a - run_start, run_start))
                run_start = None
        lines.append('   not reached: ' + ', '.join(f'{k} {v}' for k, v in un.items()))
        runs.sort(reverse=True)
        if runs:
            lines.append('   longest unreached runs of other words: ' +
                         ', '.join(f'{m.name}+{s - m.base:#x} ({n // 4} words)' for n, s in runs[:8]))
        if m.unresolved:
            lines.append(f'   indexed jumps not resolved ({len(m.unresolved)}, they use rt_dispatch): ' +
                         ', '.join(f'{m.name}+{x - m.base:#x}' for x in sorted(set(m.unresolved))[:12]))
        if refused:
            lines.append('   refused:')
            for r, v in refused.most_common():
                ex = next(a for a in reached if m.refused.get(a) == r)
                lines.append(f'     {v:7d}  {r}   (e.g. {m.name}+{ex - m.base:#x}: {m.word(ex):08x})')
        lines.append('')
    lines.append(f'TOTAL reached {total["reached"]}, lifted {total["reached"] - total["refused"]} '
                 f'({100 * (total["reached"] - total["refused"]) / max(1, total["reached"]):.4f}%), '
                 f'refused {total["refused"]}')
    write_if_changed(path, '\n'.join(lines) + '\n')
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exefs', default=os.path.join(REPO, 'build', 'dump', 'exefs'))
    ap.add_argument('--out', default=os.path.join(REPO, 'build', 'engine', 'gen'))
    ap.add_argument('--modules', default='rtld,main,subsdk0,sdk')
    ap.add_argument('--limit', type=int, default=0, help='functions per module at most (testing)')
    ap.add_argument('--chunk', type=int, default=1500)
    ap.add_argument('--chunk-bytes', type=int, default=1500000)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    want = set(a.modules.split(','))
    mods = [Module(name, base, n) for name, base, n in layout(a.exefs) if name in want]
    try:
        import patches as P
    except ImportError:
        P = None
    results = {}
    for m in mods:
        hooks, pt = {}, {}
        if P is not None:
            hooks, pt = P.for_module(m.name, m.nso.build_id, m.base)
        results[m.name] = build_module(m, hooks, pt, a.limit, a.out, a.chunk, a.chunk_bytes)
    with io.StringIO() as f:
        f.write('#include "rt.h"\n')
        for m in mods:
            f.write(f'extern const GameModule mod_{m.name};\n')
        f.write('const GameModule *const koppile_modules[] = {' + ', '.join(f'&mod_{m.name}' for m in mods) + '};\n')
        f.write(f'const int koppile_module_count = {len(mods)};\n')
        sites = P.imm_sites() if P is not None and any(m.name == 'main' for m in mods) else []
        f.write('const uint32_t koppile_imm_sites[] = {' + ', '.join(hx(s) for s in sites) + (' ' if sites else '0') + '};  /* main offsets, rt_imm order */\n')
        f.write(f'const int koppile_imm_count = {len(sites)};\n')
        write_if_changed(os.path.join(a.out, 'koppile_modules.c'), f.getvalue())
    lines = coverage(mods, results, os.path.join(os.path.dirname(a.out), 'coverage.txt'))
    print(lines[-1])


if __name__ == '__main__':
    main()
