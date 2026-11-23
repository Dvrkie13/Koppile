# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
# Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen.
"""
codegen_a32: analysis -> C for 32-bit (aarch32 A32) games. same layout as codegen.py (one C function per guest
function, gotos between blocks, switch on entry) with the A32 differences:
  - functions are explored from their starts (.ARM.exidx, symbols, reloc targets, BL targets, hints), not taken as
    whole ranges: arm code keeps literal pools between functions, and those words aren't instructions
  - literal pool words found through pc-relative loads are data and stop the walk
  - any instruction can be conditional, returns are pc writes (bx lr, pop {..,pc}, ldr pc,[sp],#4)
  - jump tables 'ldr pc,[pc,rX,lsl #2]' are read from the relocations that patch their entries
  - no fallback interpreter yet: an address the analysis missed is noted as a hint (next recompile adds it) and
    reported through rt->undef
"""
import array, struct, sys
import a32
from codegen import Func, Program, UNCOND
from a64 import lit

ANALYSIS = {'b', 'bc', 'bl', 'blr', 'br', 'ret', 'svc', 'brk'}


class Program32(Program):
    def __init__(self, mods, hints=()):
        Program.__init__(self, mods, hints)
        self.data = set()            # literal pool and jump table words
        self.jt = {}                 # pc of a table jump -> its targets
        self.jt_targets = set()
        self.stats = {'undef': 0, 'undef_enc': {}}

    def decode(self, a):
        if a in self.data: return (None, None)
        m = self.mod_of(a)
        if not m: return (None, None)
        w = m._words[(a - m._t0) >> 2]
        try:
            res = a32.emit_static(w, a)
        except Exception as e:
            raise RuntimeError('error translating %08X at %X: %s' % (w, a, e))
        return (w, res)

    def decode_cf(self, a):
        """analysis view: (w, kind tuple | None | 'x')"""
        if a in self.data: return (0, None)
        m = self._lastm
        if m is None or not (m._t0 <= a < m._t1):
            m = self.mod_of(a)
            if not m: return (None, None)
        i = (a - m._t0) >> 2
        st = m._st; k = st[i]
        if k == 1: return (1, 'x')
        if k == 2: return self.cf[a]
        w = m._words[i]
        try:
            res = a32.emit_static(w, a)
        except Exception as e:
            raise RuntimeError('error translating %08X at %X: %s' % (w, a, e))
        lt = a32.LITS.get(a)
        if lt:
            la, n = lt
            for o in range(0, n, 4): self.data.add(la + (o & ~3))
            if n == 1 or n == 2: self.data.add(la & ~3)
        if isinstance(res, str):
            st[i] = 1; return (1, 'x')
        if res is None:
            r = (w, None)
        else:
            kd = res[0]
            if kd in ('b', 'bc'): r = (w, res)
            elif kd == 'bl': r = (w, ('bl', res[1]))
            elif kd in ('br', 'ret'):
                if res[2] is None: r = (w, (kd, 0))
                else: r = (w, ('cx', kd))            # conditional: not a terminator
                self.table(m, a, w)
            elif kd == 'blr': r = (w, ('blr', 0))
            elif kd == 'svc': r = (w, ('svc', res[1]))
            else: r = (w, ('brk', res[1]))
        self.cf[a] = r; st[i] = 2
        return r

    def table(self, m, a, w):
        if a in self.jt: return
        if (w & 0x0FFFFFF0) == 0x079FF100:
            # ldr pc,[pc,rX,lsl #2]: the entries follow at pc+8 and every one is patched by an R_ARM_RELATIVE
            rel = getattr(m, 'text_relocs', set())
            o = a - m.base + 8; tg = []
            while o in rel and len(tg) < 4096:
                t = m.base + struct.unpack_from('<I', m.image, o)[0]
                self.data.add(m.base + o)
                if self.mod_of(t) and not t & 3: tg.append(t)
                o += 4
            self.jt[a] = tg; self.jt_targets.update(tg)
            return
        if (w & 0x0FF0FFF0) == 0x0080F000:
            # position independent table: cmp rC,#N / bhi / adr rA,T / ldr rB,[rA,rC,lsl #2] / add pc,rA,rB
            # with T right after the add, N+1 offsets relative to T
            ra = (w >> 16) & 15; rb = w & 15
            w1 = self.word(a - 4); w2 = self.word(a - 8)
            if w1 is None or w2 is None: return
            if (w1 & 0x0FF00FF0) != 0x07900100 or (w1 >> 16) & 15 != ra or (w1 >> 12) & 15 != rb: return
            rc = w1 & 15
            if (w2 & 0x0FFFF000) != (0x028F0000 | (ra << 12)): return
            base = (a - 8 + 8 + a32.ror32(w2 & 0xFF, ((w2 >> 8) & 15) * 2)) & 0xFFFFFFFF
            n = None
            for back in range(12, 40, 4):
                w3 = self.word(a - back)
                if w3 is not None and (w3 & 0x0FFFF000) == (0x03500000 | (rc << 16)):
                    n = a32.ror32(w3 & 0xFF, ((w3 >> 8) & 15) * 2) + 1; break
            if n is None or n > 4096: return
            tg = []
            for i in range(n):
                e = self.word(base + 4 * i)
                if e is None: break
                self.data.add(base + 4 * i)
                t = (base + a32.sx(e, 32)) & 0xFFFFFFFF
                if self.mod_of(t) and not t & 3: tg.append(t)
            self.jt[a] = tg; self.jt_targets.update(tg)

    # --------------------------------------------------------------------------
    def analyze(self, say=print):
        starts = set()
        for m in self.mods:
            t0 = m.base + m.text[0]; t1 = t0 + m.text[1]
            for f in list(m.funcs) + list(m.relptrs) + [s for s in m.syms if m.in_text(s)]:
                a = m.base + f
                if t0 <= a < t1 and not a & 3: starts.add(a)
            starts.add(t0)
        for h in self.hints:
            if self.mod_of(h) and not h & 3: starts.add(h)
        known = set(starts)
        funcs = {}
        work = sorted(starts, reverse=True)
        while work:
            a = work.pop()
            if a in funcs: continue
            addrs, calls = self.explore32(a, known)
            if addrs: funcs[a] = Func(a, addrs, self.mod_of(a))
            for t in calls:
                if t not in known and self.mod_of(t) and not t & 3:
                    known.add(t); work.append(t)
        self.funcs = funcs
        self.extra_entries = set()
        self.compute_leaders()
        for f in funcs.values():
            f.leaders |= {t for t in self.jt_targets if t in f.aset}
            if f.has_br or any(x in self.jt for x in f.addrs): f.has_br = True
        ni = sum(len(f.addrs) for f in funcs.values())
        und = sum(1 for f in funcs.values() for x in f.addrs if self.decode_cf(x)[1] is None)
        say('Functions: %d  instructions: %d  unsupported: %d  literal/table words: %d  jump tables: %d' % (
            len(funcs), ni, und, len(self.data), len(self.jt)))
        return funcs

    def explore32(self, a, known):
        seen = set(); todo = [a]; calls = []
        while todo and len(seen) <= 200000:
            x = todo.pop()
            while True:
                if x in seen or (x != a and x in known) or x in self.data: break
                w, r = self.decode_cf(x)
                if w is None or r is None:
                    if w is not None and x not in self.data: seen.add(x)
                    break
                seen.add(x)
                if isinstance(r, tuple):
                    k = r[0]
                    if k == 'bc':
                        t = r[2]
                        if self.mod_of(t) and not t & 3: todo.append(t)
                    elif k == 'b':
                        t = r[1]
                        if self.mod_of(t) and not t & 3 and t not in known and abs(t - a) < 0x100000: todo.append(t)
                        break
                    elif k in ('br', 'ret', 'brk'):
                        todo.extend(self.jt.get(x, ()))
                        break
                    elif k == 'cx':
                        todo.extend(self.jt.get(x, ()))
                    elif k == 'bl':
                        calls.append(r[1])
                x += 4
        return sorted(seen), calls


# ======================================================================= emit
def emit_function(prog, f, funcs):
    s = f.addrs; sset = set(s)
    L = f.leaders
    out = ['void %s(CPU* RESTRICT c, u64 e){' % f.name, ' u8* const M=c->mem;']
    need_d = len(L) > 1
    if need_d:
        out.append(' if(UNLIKELY(e!=%s)){ c->pc=e; goto D_; }' % lit(f.start))
    else:
        out.append(' if(UNLIKELY(e!=%s)){ CALLDYN(e); return; }' % lit(f.start))
    if s and s[0] != f.start:
        out.append(' goto L_%X;' % f.start)

    def tail(t):
        if t in funcs: return '{ %s(c,%s); return; }' % (funcs[t].name, lit(t))
        return '{ CALLDYN(%s); return; }' % lit(t)

    def call(t):
        if t in funcs: return '%s(c,%s);' % (funcs[t].name, lit(t))
        return 'CALLDYN(%s);' % lit(t)

    def cnd(cexpr, code):
        return ' if(%s){ %s }' % (cexpr, code) if cexpr else ' ' + code

    for i, x in enumerate(s):
        if x in L: out.append('L_%X:' % x)
        w, r = prog.decode(x)
        nxt = x + 4
        if w is None or r is None:
            out.append(' c->pc=%s; c->rt->undef(c,%s,%s); return;' % (lit(x), lit(x), lit(w or 0)))
            continue
        if isinstance(r, str):
            if r: out.append(' ' + r)
        else:
            k = r[0]
            if k == 'b':
                t = r[1]
                out.append(' goto L_%X;' % t if t in sset else ' ' + tail(t))
                continue
            if k == 'bc':
                cexpr, t = r[1], r[2]
                out.append(' if(%s) %s' % (cexpr, 'goto L_%X;' % t if t in sset else tail(t)))
            elif k == 'bl':
                t, cexpr = r[1], r[2]
                out.append(cnd(cexpr, 'c->x[14]=%s; %s if(UNLIKELY(c->pc!=%s)) return;' % (lit(nxt), call(t), lit(nxt))))
            elif k == 'blr':
                pre, cexpr = r[1], r[2]
                out.append(cnd(cexpr, '{ u32 t_; %s c->x[14]=%s; CALLDYN(t_); if(UNLIKELY(c->pc!=%s)) return; }' % (pre, lit(nxt), lit(nxt))))
            elif k == 'br':
                pre, cexpr = r[1], r[2]
                body = ('{ u32 t_; %s c->pc=t_; goto D_; }' if need_d else '{ u32 t_; %s CALLDYN(t_); return; }') % pre
                out.append(cnd(cexpr, body))
                if cexpr is None: continue
            elif k == 'ret':
                pre, cexpr = r[1], r[2]
                out.append(cnd(cexpr, '{ u32 t_; %s c->pc=t_; return; }' % pre))
                if cexpr is None: continue
            elif k == 'svc':
                out.append(cnd(r[2], 'c->pc=%s; c->rt->svc(c,%s);' % (lit(nxt), r[1])))
            elif k == 'brk':
                out.append(' c->pc=%s; c->rt->brk(c,%s,%s); return;' % (lit(x), lit(x), r[1])); continue
        # fell off the end
        if nxt not in sset or (i + 1 < len(s) and s[i + 1] != nxt):
            out.append(' ' + tail(nxt))
    if need_d:
        out.append('D_: switch(c->pc){')
        for x in sorted(L):
            out.append('  case %s: goto L_%X;' % (lit(x), x))
        out.append('  default: CALLDYN(c->pc); return; }')
    out.append('}')
    return '\n'.join(out)


def gen_interp(step_mode=False):
    """no a32 interpreter yet: note the address (the next recompile adds it as an entry) and report it"""
    if step_mode:
        return 'u64 swr_step(CPU* RESTRICT c, u32 w, u64 pc){ c->rt->undef(c,pc,w); return pc; }'
    return ('static void swr_interp(CPU* RESTRICT c, u64 e){ if(c->rt->note_hint) c->rt->note_hint(e); '
            'c->pc=e; c->rt->undef(c,e,0xFFFFFFFFu); }')


CHUNK_HEADER = '#include "cpu.h"\n#include "a32.h"\n'
