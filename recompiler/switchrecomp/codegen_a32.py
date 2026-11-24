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


def koppile_entries():
    """extra entry points kept in the repo (recompiler/entries_<version>.txt), locked to the game version"""
    import os
    p = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'entries_1.1.3.txt')
    out = []
    if os.path.isfile(p):
        for ln in open(p, encoding='utf-8'):
            ln = ln.split('#')[0].strip()
            if ln:
                try: out.append(int(ln.split()[0], 16))
                except ValueError: pass
    return out


class Program32(Program):
    def __init__(self, mods, hints=()):
        # only the curated entries: the runtime's .hints file also records computed jumps into the middle of a
        # routine, and as function starts those cut the routine apart (the next jump then misses again)
        Program.__init__(self, mods, koppile_entries())
        self.data = set()            # literal pool and jump table words
        self.jt = {}                 # pc of a table jump -> its targets
        self.jt_targets = set()
        self.cands = set()           # code addresses the code computes from the pc (callbacks)
        self.gap_starts = set()      # functions explored only because nothing else reached their words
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
        self.code_addr(m, a, w)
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

    def unresolved_jump(self, f, rg):
        """does f jump to a computed address inside itself that table() couldn't resolve? bx rN is a tail call unless
        f builds a forward code address into its own exidx range with adr (the unrolled-loop trick of __aeabi_uidiv:
        adr ip,end / sub ip,ip,r3,lsl #2 / ... / bx ip)"""
        local_adr = False
        if rg:
            for x in f.addrs:
                w = self.word(x)
                if w is not None and (w & 0x0FEF0000) == 0x028F0000 and (w >> 28) != 15:
                    t = x + 8 + a32.ror32(w & 0xFF, ((w >> 8) & 15) * 2)
                    if rg[0] <= t < rg[1] and t > x: local_adr = True; break
        for x in f.addrs:
            r = self.decode_cf(x)[1]
            if not (isinstance(r, tuple) and (r[0] == 'br' or (r[0] == 'cx' and r[1] == 'br')) and not self.jt.get(x)): continue
            w = self.word(x)
            if (w & 0x0FFFFFF0) == 0x012FFF10 and not local_adr: continue          # bx rN: a tail call
            if (w & 0x0FFFF000) == 0x059CF000 or (w & 0x0FFFF000) == 0x05BCF000: continue   # plt stub ldr pc,[ip,#n](!)
            return True
        return False

    def code_addr(self, m, a, w):
        """code addresses computed from the pc: adr (add/sub rd,pc,#imm) and the pic pair ldr rX,=off / add rX,pc,rX.
        they're callbacks (rtld hands nn::init::Start functions this way): entries even without an exidx entry"""
        t = None
        if (w & 0x0FEF0000) == 0x028F0000 and (w >> 28) != 15:            # add rd,pc,#imm (S=0 or 1)
            t = a + 8 + a32.ror32(w & 0xFF, ((w >> 8) & 15) * 2)
        elif (w & 0x0FEF0000) == 0x024F0000 and (w >> 28) != 15:          # sub rd,pc,#imm
            t = a + 8 - a32.ror32(w & 0xFF, ((w >> 8) & 15) * 2)
        elif (w & 0x0FFF0FF0) == 0x008F0000 and (w >> 28) != 15:          # add rd,pc,rm
            rm = w & 15
            for back in range(4, 36, 4):
                p = self.word(a - back)
                if p is None: break
                if (p & 0x0F7F0000) == 0x051F0000 and ((p >> 12) & 15) == rm:    # ldr rm,[pc,#imm]
                    la = a - back + 8 + ((p & 0xFFF) if (p >> 23) & 1 else -(p & 0xFFF))
                    v = self.word(la)
                    if v is not None: t = (a + 8 + v) & 0xFFFFFFFF
                    break
                if ((p >> 12) & 15) == rm: break                            # rm written by something else
        if t is not None and not t & 3 and self.mod_of(t): self.cands.add(t)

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
            # position independent table: [cmp rC,#N / bhi] ... adr rA,T ... ldr rB,[rA,rC,lsl #2] ... add pc,rA,rB
            # (other instructions may sit in between), T holds offsets relative to T
            ra = (w >> 16) & 15; rb = w & 15
            ld = None
            for back in range(4, 44, 4):
                p = self.word(a - back)
                if p is None: return
                if (p & 0x0FF00FF0) == 0x07900100 and (p >> 16) & 15 == ra and (p >> 12) & 15 == rb:
                    ld = a - back; break
                if (p >> 12) & 15 in (ra, rb) and (p >> 26) & 3 in (0, 1): return     # something else writes them
            if ld is None: return
            rc = self.word(ld) & 15
            base = None
            for back in range(4, 100, 4):
                q = self.word(ld - back)
                if q is None: break
                if (q & 0x0FFFF000) == (0x028F0000 | (ra << 12)):
                    base = (ld - back + 8 + a32.ror32(q & 0xFF, ((q >> 8) & 15) * 2)) & 0xFFFFFFFF; break
                if (q >> 12) & 15 == ra and (q >> 26) & 3 in (0, 1): return
            if base is None: return
            n = None
            for back in range(4, 240, 4):
                q = self.word(ld - back)
                if q is None: break
                if (q & 0x0FFFF000) == (0x03500000 | (rc << 16)):
                    n = a32.ror32(q & 0xFF, ((q >> 8) & 15) * 2) + 1
                    # the bound check after the cmp: bhi (unsigned >) leaves N+1 cases, bhs/bcs (>=) only N
                    # (a subsdk0 switch has cmp #6 / bhs: reading 7 entries took the next instruction as data)
                    for fwd in range(4, 16, 4):
                        b = self.word(ld - back + fwd)
                        if b is not None and (b & 0x0F000000) == 0x0A000000:
                            if b >> 28 == 2: n -= 1        # cs/hs
                            break
                    break
            lim = None
            if n is None:                # no bound found: entries while they land inside this function's exidx range
                lo = max((m.base + s for s, k in m.fde if m.base + s <= a), default=None)
                hi = {m.base + s: m.base + s + k for s, k in m.fde}.get(lo) if lo is not None else None
                if hi is None: return
                n, lim = 1024, (lo, hi)
            if n > 4096: return
            tg = []
            for i in range(n):
                e = self.word(base + 4 * i)
                if e is None: break
                if abs(a32.sx(e, 32)) > 0x100000: break     # an instruction, not an offset: the table has ended
                t = (base + a32.sx(e, 32)) & 0xFFFFFFFF
                if lim and not (lim[0] <= t < lim[1] and not t & 3): break
                self.data.add(base + 4 * i)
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
        # functions with an indirect jump we couldn't resolve (a switch in a form table() doesn't know): explore the
        # rest of their exidx range too, every block becomes an entry of the same function
        covered = {}
        for f in funcs.values():
            for x in f.addrs: covered[x] = f
        import bisect
        rl = sorted((m.base + s, m.base + s + n) for m in self.mods for s, n in m.fde)
        rs = [r[0] for r in rl]

        def range_of(a):                 # the exidx range holding a (hand-written routines can start inside one)
            i = bisect.bisect_right(rs, a) - 1
            return rl[i] if i >= 0 and rl[i][0] <= a < rl[i][1] else None
        nsw = 0
        self.range_of = range_of
        for f in list(funcs.values()):
            rg = range_of(f.start)
            if rg is None: continue
            if not self.unresolved_jump(f, rg): continue
            end = rg[1]; add = set()
            for y in range(f.start, end, 4):
                if y in covered or y in add or y in self.data or y in funcs: continue
                addrs, calls = self.explore32(y, known)
                new = [z for z in addrs if z not in covered and z < end]
                if not new: continue
                add.update(new); self.cands.add(y)
                for t in calls:
                    if t not in known and self.mod_of(t) and not t & 3: known.add(t); work.append(t)
            if add:
                f.addrs = sorted(set(f.addrs) | add); f.aset = set(f.addrs)
                for z in add: covered[z] = f
                nsw += 1
        while work:                      # calls found in the swept blocks
            a = work.pop()
            if a in funcs: continue
            addrs, calls = self.explore32(a, known)
            if addrs: funcs[a] = Func(a, addrs, self.mod_of(a))
            for t in calls:
                if t not in known and self.mod_of(t) and not t & 3: known.add(t); work.append(t)
        for f in funcs.values():
            for x in f.addrs: covered.setdefault(x, f)
        self.swept = nsw
        # code nothing reached (functions only called through pointers the analysis can't see): explore every
        # remaining word that isn't literal data or padding, so the fallback has a copy of it to run
        ng = 0
        for m in self.mods:
            t0 = m.base + m.text[0]; t1 = t0 + m.text[1]
            for y in range(t0, t1, 4):
                if y in covered or y in self.data or y in funcs: continue
                wy = m._words[(y - m._t0) >> 2]
                if wy in (0, 0xD4D4D4D4): continue
                known.add(y)
                addrs, calls = self.explore32(y, known)
                if not addrs or y not in addrs: continue
                funcs[y] = Func(y, addrs, m); ng += 1; self.gap_starts.add(y)
                for x in addrs: covered.setdefault(x, funcs[y])
        self.gapfuncs = ng
        extra = set(); nc = 0
        for t in sorted(self.cands):
            if t in funcs or t in self.data: continue
            if t in covered: extra.add(t); continue
            known.add(t)
            addrs, calls = self.explore32(t, known)
            if addrs and t in addrs:
                funcs[t] = Func(t, addrs, self.mod_of(t)); nc += 1
                for x in addrs: covered.setdefault(x, funcs[t])
        self.funcs = funcs
        self.extra_entries = extra
        self.compute_leaders()
        nall = 0
        for f in funcs.values():
            f.leaders |= {t for t in self.jt_targets if t in f.aset}
            if f.has_br or any(x in self.jt for x in f.addrs): f.has_br = True
            # safety net: a computed jump we still can't resolve (not a bx rN tail call) may land on any instruction
            if self.unresolved_jump(f, self.range_of(f.start)):
                f.leaders |= set(f.addrs); f.has_br = True; nall += 1
        self.all_leader_funcs = nall
        ni = sum(len(f.addrs) for f in funcs.values())
        und = sum(1 for f in funcs.values() for x in f.addrs if self.decode_cf(x)[1] is None)
        say('Functions: %d  instructions: %d  unsupported: %d  literal/table words: %d  jump tables: %d  '
            'pc-computed entries: %d (+%d functions)  swept: %d  all-entry functions: %d  gap functions: %d' % (
                len(funcs), ni, und, len(self.data), len(self.jt), len(extra), nc, getattr(self, 'swept', 0), nall,
                getattr(self, 'gapfuncs', 0)))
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
    """the function, then its fallback copy F_..._s: the same code with every instruction an entry. the runtime's
    fallback (swr_interp) enters the copy when something jumps into the middle of a function the analysis didn't
    expect, so the fast copy keeps its few labels and its speed"""
    return emit_one(prog, f, funcs, False) + '\n' + emit_one(prog, f, funcs, True)


def emit_one(prog, f, funcs, slow):
    s = f.addrs; sset = set(s)
    L = sset if slow else f.leaders
    out = ['void %s%s(CPU* RESTRICT c, u64 e){' % (f.name, '_s' if slow else ''), ' u8* const M=c->mem;']
    need_d = slow or len(L) > 1
    if slow:
        out.append(' c->pc=e; goto D_;')
    elif need_d:
        out.append(' if(UNLIKELY(e!=%s)){ c->pc=e; goto D_; }' % lit(f.start))
    else:
        out.append(' if(UNLIKELY(e!=%s)){ CALLDYN(e); return; }' % lit(f.start))
    if not slow and s and s[0] != f.start:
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
            # a short backward branch is usually a spin loop waiting for another thread (pikmin's main thread polls a
            # byte at +0xE7D0 with ldrb/cmp/beq). the compiler may keep that byte in a register across iterations;
            # the barrier makes every iteration read memory again, like the cpu does. it emits no instruction
            spin = 'CBAR(); ' if k in ('b', 'bc') and r[-1] in sset and 0 <= x - r[-1] <= 64 else ''
            if k == 'b':
                t = r[1]
                out.append(' %sgoto L_%X;' % (spin, t) if t in sset else ' ' + tail(t))
                continue
            if k == 'bc':
                cexpr, t = r[1], r[2]
                out.append(' if(%s) %s' % (cexpr, ('{ %sgoto L_%X; }' % (spin, t)) if t in sset else tail(t)))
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
    if step_mode:
        return 'u64 swr_step(CPU* RESTRICT c, u32 w, u64 pc){ c->rt->undef(c,pc,w); return pc; }'
    return ('static void swr_interp(CPU* RESTRICT c, u64 e){ if(c->rt->note_hint) c->rt->note_hint(e); '
            'c->pc=e; c->rt->undef(c,e,0xFFFFFFFFu); }')


def gen_interp_prog(prog):
    """the a32 fallback: an address no function starts at (a jump into the middle of one) runs in the fallback copy
    of the function holding it. RUNS: sorted runs of consecutive instructions (start, end, function), searched
    by address. an address in no run is reported through rt->undef (and noted as a hint)"""
    runs = []
    fl = sorted(prog.funcs.values(), key=lambda f: f.start)
    for i, f in enumerate(fl):
        s = f.addrs; a0 = s[0]; prev = a0
        for x in s[1:]:
            if x != prev + 4: runs.append((a0, prev + 4, i)); a0 = x
            prev = x
        runs.append((a0, prev + 4, i))
    runs.sort()
    base = min(r[0] for r in runs) if runs else 0
    L = ['void %s_s(CPU* RESTRICT c, u64 e);' % f.name for f in fl]
    L.append('static const GuestFn SLOWFN[%d]={%s};' % (max(1, len(fl)), ','.join('%s_s' % f.name for f in fl) or '0'))
    L.append('static const u32 RUN_LO[%d]={%s};' % (max(1, len(runs)), ','.join(str(r[0] - base) for r in runs) or '0'))
    L.append('static const u32 RUN_HI[%d]={%s};' % (max(1, len(runs)), ','.join(str(r[1] - base) for r in runs) or '0'))
    L.append('static const u32 RUN_FN[%d]={%s};' % (max(1, len(runs)), ','.join(str(r[2]) for r in runs) or '0'))
    L.append('''static void swr_interp(CPU* RESTRICT c, u64 e){
 u64 o=e-%dull; int lo=0, hi=%d-1, best=-1;
 if(e>=%dull) while(lo<=hi){ int mid=(lo+hi)/2; if(RUN_LO[mid]<=o){ best=mid; lo=mid+1; } else hi=mid-1; }
 for(int k=best;k>=0 && k>best-64;k--) if(RUN_LO[k]<=o && o<RUN_HI[k] && !(o&3)){ SLOWFN[RUN_FN[k]](c,e); return; }
 if(c->rt->note_hint) c->rt->note_hint(e);
 c->pc=e; c->rt->undef(c,e,0xFFFFFFFFu); }''' % (base, len(runs), base))
    return '\n'.join(L)


CHUNK_HEADER = '#include "cpu.h"\n#include "a32.h"\n'
