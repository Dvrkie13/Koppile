# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
# Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen.
"""a32: AArch32 A32 (ARMv8 aarch32 user mode, A57) -> C, for 32-bit Switch games (koppile: pikmin 3 deluxe).

emit_static(w, pc) returns:
  str    plain C, already inside its condition ('' for a nop)
  tuple  control flow:
           ('b', t)                     branch                 ('bc', cexpr, t)  conditional branch
           ('bl', t, cexpr|None)        call, lr = pc+4
           ('blr', pre, cexpr|None)     indirect call, pre sets t_ (the target)
           ('br', pre, cexpr|None)      indirect jump          ('ret', pre, cexpr|None)  return
           ('svc', imm, cexpr|None)     ('brk', imm)
  None   not supported: the generated code calls rt->undef (logged), like a64
literal pool loads (ldr/vldr from pc) are recorded in LITS so the code generator can keep the pool out of the code.
registers: r0-r14 are the low 32 bits of c->x[0..14]; S/D/Q overlay c->v[0..15] (see runtime/a32.h).
"""
import os
import struct

COND = ['c->z', '!c->z', 'c->cf', '!c->cf', 'c->n', '!c->n', 'c->vf', '!c->vf', '(c->cf&&!c->z)', '(!c->cf||c->z)',
        '(c->n==c->vf)', '(c->n!=c->vf)', '(!c->z&&c->n==c->vf)', '(c->z||c->n!=c->vf)', None, None]
SH = ['lsl', 'lsr', 'asr', 'ror']
LITS = {}        # pc of a literal load -> (address, bytes)


def lit(v):
    v &= 0xFFFFFFFF
    return str(v) if v < 0x80000000 else '0x%Xu' % v


def lit64(v):
    return '0x%Xull' % (v & 0xFFFFFFFFFFFFFFFF)


def ror32(v, s):
    s &= 31
    return ((v >> s) | (v << (32 - s))) & 0xFFFFFFFF if s else v


def sx(v, bits):
    return v - (1 << bits) if v >> (bits - 1) else v


def bits(w, hi, lo):
    return (w >> lo) & ((1 << (hi - lo + 1)) - 1)


class Ctx:
    __slots__ = ('_pc', 'pcused')

    def __init__(self, pc):
        self._pc = pc; self.pcused = False

    @property
    def pc(self):
        self.pcused = True; return self._pc       # anything that read the pc can't be cached per encoding

    def R(self, n):
        if n == 15:
            self.pcused = True; return lit(self.pc + 8)
        return 'A32R(%d)' % n


def setR(n, e):
    return 'c->x[%d]=(u32)(%s);' % (n, e)


# Koppile: immediates a patch group can change per site (patch_koppile.c, "imm" lines): the code module exports
# swr_kimm, one XOR word per instruction of main, all zero unless a patch sets it
KIMM_BASE, KIMM_N = 0x8005000, 0x440000
KIMM_MOVT = {0x3D08, 0x3D88, 0x3E88, 0x3E56, 0x3C88, 0xBD08, 0x41F0}   # 1/30, 1/15, 8/30, 2pi/30, 1/60, -1/30, 30.0 (top halves)


# single-precision loads/immediates whose result is multiplied by a patchable factor (1.0 unless a patch sets it): the
# game advances animations by "frame += rate" with no time step a patch could change. 1.1.3 main offsets
KSCALE = {0xDE3D00, 0xDE3D18,             # the rate in the animation frame calc (main+DE3CE0)
          0xE2DE70, 0xE2DEB8,             # the rate / the step in the UI layout animation (main+E2DE5C)
          # reads of the global frame rate (30.0) that multiply a position delta, not a tuning value
          0xE88EC8, 0xE88FF8, 0xE890B4, 0xBA8320, 0xD7C010, 0x4551F8,
          0x671908, 0x762580, 0x784EF8,
          # reads of the global frame time (1/30) that only go to per-frame units and back
          0x5E73C, 0x28E7E8, 0x291EAC, 0x304208, 0x3CB484, 0x3CB638,
          0x643654, 0x6C1F9C, 0x7C46DC, 0x81C5C8, 0x9793B0, 0x979704, 0x978038,
          0x367B88,                       # one creature's acceleration per frame
          0x8E3868, 0x8E3874}             # the step handed to the particle system each frame (main+100B044)


def kimm(g):
    i = (g.pc - KIMM_BASE) >> 2
    return 'swr_kimm[%d]' % i if 0 <= i < KIMM_N else None


def wrap(cond, code):
    if not code or COND[cond] is None: return code
    return 'if(%s){ %s }' % (COND[cond], code)


def ccond(cond):
    return COND[cond]


# ======================================================================= registers for VFP/NEON
def S(i): return 'c->v[%d].f[%d]' % (i >> 2, i & 3)
def SU(i): return 'c->v[%d].s[%d]' % (i >> 2, i & 3)
def D(i): return 'c->v[%d].df[%d]' % (i >> 1, i & 1)
def DU(i): return 'c->v[%d].d[%d]' % (i >> 1, i & 1)


# ======================================================================= operand 2
def shift_imm(g, rm, typ, imm5):
    """(value expr, carry expr or None = unchanged) for an immediate shift of rm"""
    v = g.R(rm)
    if typ == 0:
        if imm5 == 0: return v, None
        return '(%s<<%d)' % (v, imm5), '((%s>>%d)&1)' % (v, 32 - imm5)
    if typ == 1:
        n = imm5 or 32
        if n == 32: return '0u', '(%s>>31)' % v
        return '(%s>>%d)' % (v, n), '((%s>>%d)&1)' % (v, n - 1)
    if typ == 2:
        n = imm5 or 32
        if n == 32: return '(u32)((i32)%s>>31)' % v, '(%s>>31)' % v
        return '(u32)((i32)%s>>%d)' % (v, n), '((%s>>%d)&1)' % (v, n - 1)
    if imm5 == 0:                          # rrx
        return '((%s>>1)|(c->cf<<31))' % v, '(%s&1)' % v
    return '((%s>>%d)|(%s<<%d))' % (v, imm5, v, 32 - imm5), '((%s>>%d)&1)' % (v, imm5 - 1)


def operand2(g, w, want_carry):
    """-> (value expr, carry expr|None, sets_carry_itself)"""
    if (w >> 25) & 1:
        rot = bits(w, 11, 8) * 2; imm = ror32(w & 0xFF, rot)
        return lit(imm), (str(imm >> 31) if rot else None), False
    rm = w & 15; typ = bits(w, 6, 5)
    if (w >> 4) & 1:
        rs = bits(w, 11, 8)
        if 15 in (rm, rs): return None, None, False
        if want_carry:
            return 'a32_%s_c(c,%s,%s)' % (SH[typ], g.R(rm), g.R(rs)), None, True
        return 'a32_%s(%s,%s)' % (SH[typ], g.R(rm), g.R(rs)), None, False
    v, k = shift_imm(g, rm, typ, bits(w, 11, 7))
    return v, k, False


LOGICAL = (0, 1, 8, 9, 12, 13, 14, 15)


def data_proc(g, w, cond):
    op = bits(w, 24, 21); S_ = (w >> 20) & 1; rn = bits(w, 19, 16); rd = bits(w, 15, 12)
    logical = op in LOGICAL
    o, k, selfc = operand2(g, w, S_ and logical)
    if o is None: return None
    a = g.R(rn)
    pre = 'u32 o_=%s;' % o
    if k is not None and S_ and logical: pre += ' u32 k_=%s;' % k
    plain = {0: 'a_&o_', 1: 'a_^o_', 2: 'a_-o_', 3: 'o_-a_', 4: 'a_+o_', 5: 'a_+o_+c->cf', 6: 'a_+~o_+c->cf',
             7: 'o_+~a_+c->cf', 8: 'a_&o_', 9: 'a_^o_', 10: 'a_-o_', 11: 'a_+o_', 12: 'a_|o_', 13: 'o_', 14: 'a_&~o_', 15: '~o_'}[op]
    flag = {2: 'subs32(c,a_,o_)', 3: 'subs32(c,o_,a_)', 4: 'adds32(c,a_,o_,0)', 5: 'adds32(c,a_,o_,c->cf)',
            6: 'adds32(c,a_,~o_,c->cf)', 7: 'adds32(c,o_,~a_,c->cf)', 10: 'subs32(c,a_,o_)', 11: 'adds32(c,a_,o_,0)'}
    if op not in (13, 15): pre += ' u32 a_=%s;' % a
    if op in (8, 9, 10, 11):
        if logical:
            return wrap(cond, '{ %s u32 r_=%s; c->n=r_>>31; c->z=r_==0;%s }' % (pre, plain, ' c->cf=k_;' if 'k_' in pre else ''))
        return wrap(cond, '{ %s (void)%s; }' % (pre, flag[op]))
    if rd == 15:
        if S_: return None                        # exception return, not in user code
        kind = 'ret' if (op == 13 and not (w >> 25) & 1 and (w & 0xFF0) == 0 and (w & 15) == 14) else 'br'
        return (kind, '{ %s t_=(u32)(%s); }' % (pre, plain), ccond(cond))
    if S_ and logical:
        return wrap(cond, '{ %s u32 r_=%s; c->n=r_>>31; c->z=r_==0;%s %s }' % (
            pre, plain, ' c->cf=k_;' if 'k_' in pre else '', setR(rd, 'r_')))
    if S_:
        return wrap(cond, '{ %s %s }' % (pre, setR(rd, flag[op])))
    return wrap(cond, '{ %s %s }' % (pre, setR(rd, plain)))


# ======================================================================= multiplies
def multiply(g, w, cond):
    op = bits(w, 23, 21); S_ = (w >> 20) & 1
    rd = bits(w, 19, 16); ra = bits(w, 15, 12); rs = bits(w, 11, 8); rm = w & 15
    if 15 in (rd, rs, rm): return None
    m, s_ = g.R(rm), g.R(rs)
    nz = ' c->n=r_>>31; c->z=r_==0;' if S_ else ''
    if op in (0, 1, 3):
        e = {0: '%s*%s' % (m, s_), 1: '%s*%s+%s' % (m, s_, g.R(ra)), 3: '%s-%s*%s' % (g.R(ra), m, s_)}[op]
        if op == 3 and S_: return None
        return wrap(cond, '{ u32 r_=(u32)(%s);%s %s }' % (e, nz, setR(rd, 'r_')))
    lo, hi = ra, rd
    if lo == 15 or lo == hi: return None
    if op == 2:
        e = '(u64)%s*%s+(u64)%s+(u64)%s' % (m, s_, g.R(lo), g.R(hi))
    else:
        mul = '(u64)%s*%s' % (m, s_) if op in (4, 5) else '(u64)((i64)(i32)%s*(i64)(i32)%s)' % (m, s_)
        e = mul + ('+(((u64)%s<<32)|%s)' % (g.R(hi), g.R(lo)) if op in (5, 7) else '')
    nz = ' c->n=(u32)(p_>>63); c->z=p_==0;' if S_ else ''
    return wrap(cond, '{ u64 p_=(u64)(%s);%s %s %s }' % (e, nz, setR(lo, 'p_'), setR(hi, 'p_>>32')))


def half(e, top):
    return '(i32)(i16)(%s>>16)' % e if top else '(i32)(i16)%s' % e


def mul_half(g, w, cond):
    op = bits(w, 22, 21); rd = bits(w, 19, 16); ra = bits(w, 15, 12); rs = bits(w, 11, 8); rm = w & 15
    y = (w >> 6) & 1; x = (w >> 5) & 1
    if 15 in (rd, rs, rm): return None
    m, s_ = g.R(rm), g.R(rs)
    if op == 0:              # smlaxy: the accumulate sets the sticky q flag when it overflows
        return wrap(cond, '{ i64 s_=(i64)(%s*%s)+(i64)(i32)%s; if(s_!=(i32)s_) c->a32_q=1; %s }' % (
            half(m, x), half(s_, y), g.R(ra), setR(rd, 's_')))
    if op == 1:
        p = '(((i64)(i32)%s*%s)>>16)' % (m, half(s_, y))
        if x: return wrap(cond, setR(rd, '(u32)%s' % p))
        return wrap(cond, '{ i64 s_=(i64)(i32)%s+(i64)(i32)%s; if(s_!=(i32)s_) c->a32_q=1; %s }' % (p, g.R(ra), setR(rd, 's_')))
    if op == 2:
        lo, hi = ra, rd
        return wrap(cond, '{ i64 p_=(i64)(%s*%s)+(i64)((((u64)%s<<32)|%s)); %s %s }' % (
            half(m, x), half(s_, y), g.R(hi), g.R(lo), setR(lo, 'p_'), setR(hi, '(u64)p_>>32')))
    return wrap(cond, setR(rd, '%s*%s' % (half(m, x), half(s_, y))))


# ======================================================================= loads and stores
def lit_load(g, addr, nbytes):
    LITS[g.pc] = (addr & 0xFFFFFFFF, nbytes)


def ldst_addr(g, w, offe):
    """-> (pre C that sets a_ (access address) and n_ (writeback value) or None, writeback?)"""
    P = (w >> 24) & 1; U = (w >> 23) & 1; W = (w >> 21) & 1; rn = bits(w, 19, 16)
    sign = '+' if U else '-'
    if rn == 15:
        if not P or W: return None, False
        return 'u32 a_=(u32)(%s%s%s);' % (g.R(15), sign, offe), False
    base = g.R(rn)
    if offe in ('0', '0u'):
        return 'u32 a_=%s; u32 n_=a_;' % base, (not P) or W
    if P:
        return 'u32 a_=(u32)(%s%s%s); u32 n_=a_;' % (base, sign, offe), bool(W)
    return 'u32 a_=%s; u32 n_=(u32)(a_%s%s);' % (base, sign, offe), True


def ldst_word(g, w, cond):
    I = (w >> 25) & 1; P = (w >> 24) & 1; U = (w >> 23) & 1; B = (w >> 22) & 1; W = (w >> 21) & 1; L = (w >> 20) & 1
    rn = bits(w, 19, 16); rt = bits(w, 15, 12)
    if I:
        rm = w & 15
        if rm == 15: return None
        offe, _ = shift_imm(g, rm, bits(w, 6, 5), bits(w, 11, 7))
    else:
        offe = lit(w & 0xFFF)
    if rn == 15 and not I and P and not W:
        a = (g.pc + 8 + ((w & 0xFFF) if U else -(w & 0xFFF))) & 0xFFFFFFFF
        lit_load(g, a, 1 if B else 4)
        if not L:
            return wrap(cond, ('WR8(%s,%s);' if B else 'WR32(%s,%s);') % (lit(a), g.R(rt)))
        v = ('RD8(%s)' if B else 'RD32(%s)') % lit(a)
        if rt == 15: return ('br', '{ t_=%s; }' % v, ccond(cond))
        return wrap(cond, setR(rt, v))
    pre, wb = ldst_addr(g, w, offe)
    if pre is None: return None
    wbc = (' ' + setR(rn, 'n_')) if wb else ''
    if L:
        v = ('RD8(a_)' if B else 'RD32(a_)')
        if rt == 15:
            if B: return None
            kind = 'ret' if rn == 13 else 'br'
            return (kind, '{ %s t_=%s;%s }' % (pre, v, wbc), ccond(cond))
        return wrap(cond, '{ %s u32 v_=%s;%s %s }' % (pre, v, wbc, setR(rt, 'v_')))
    return wrap(cond, '{ %s %s(a_,%s);%s }' % (pre, 'WR8' if B else 'WR32', g.R(rt), wbc))


def ldst_extra(g, w, cond):
    I = (w >> 22) & 1; L = (w >> 20) & 1; rn = bits(w, 19, 16); rt = bits(w, 15, 12); op2 = bits(w, 6, 5)
    U = (w >> 23) & 1; P = (w >> 24) & 1; W = (w >> 21) & 1
    if I:
        imm = (bits(w, 11, 8) << 4) | (w & 15); offe = lit(imm)
    else:
        if w & 0xF00: return None
        rm = w & 15
        if rm == 15: return None
        offe = g.R(rm)
    if rt == 15: return None
    dual = op2 in (2, 3) and not L
    if rn == 15 and I and P and not W:
        a = (g.pc + 8 + (imm if U else -imm)) & 0xFFFFFFFF
        lit_load(g, a, 8 if dual else 2 if op2 & 1 else 1)
    pre, wb = ldst_addr(g, w, offe)
    if pre is None: return None
    wbc = (' ' + setR(rn, 'n_')) if wb else ''
    if dual:
        if rt & 1 or rt == 14: return None
        if op2 == 2:     # ldrd
            return wrap(cond, '{ %s u32 v_=RD32(a_), v2_=RD32(a_+4);%s %s %s }' % (pre, wbc, setR(rt, 'v_'), setR(rt + 1, 'v2_')))
        return wrap(cond, '{ %s WR32(a_,%s); WR32(a_+4,%s);%s }' % (pre, g.R(rt), g.R(rt + 1), wbc))
    if op2 == 1:
        if L: return wrap(cond, '{ %s u32 v_=RD16(a_);%s %s }' % (pre, wbc, setR(rt, 'v_')))
        return wrap(cond, '{ %s WR16(a_,%s);%s }' % (pre, g.R(rt), wbc))
    v = 'RDS8(a_)' if op2 == 2 else 'RDS16(a_)'
    return wrap(cond, '{ %s u32 v_=(u32)(i32)%s;%s %s }' % (pre, v, wbc, setR(rt, 'v_')))


def ldst_multi(g, w, cond):
    P = (w >> 24) & 1; U = (w >> 23) & 1; S_ = (w >> 22) & 1; W = (w >> 21) & 1; L = (w >> 20) & 1
    rn = bits(w, 19, 16); regs = [i for i in range(16) if (w >> i) & 1]
    if S_ or not regs or rn == 15: return None
    n = len(regs)
    start = {(0, 1): 'b_', (1, 1): '(u32)(b_+4)', (0, 0): '(u32)(b_-%d)' % (4 * n - 4), (1, 0): '(u32)(b_-%d)' % (4 * n)}[(P, U)]
    newb = '(u32)(b_%s%d)' % ('+' if U else '-', 4 * n)
    code = ['u32 b_=%s; u32 a_=%s;' % (g.R(rn), start)]
    wb = W and not (L and rn in regs)
    if L:
        if wb: code.append('u32 nb_=%s;' % newb)
        for i, r in enumerate(regs):
            if r == 15: code.append('t_=RD32(a_+%d);' % (4 * i))
            else: code.append(setR(r, 'RD32(a_+%d)' % (4 * i)))
        if wb: code.append(setR(rn, 'nb_'))
        if 15 in regs:
            return ('ret' if rn == 13 else 'br', '{ %s }' % ' '.join(code), ccond(cond))
        return wrap(cond, '{ %s }' % ' '.join(code))
    for i, r in enumerate(regs):
        code.append('WR32(a_+%d,%s);' % (4 * i, g.R(r)))
    if W: code.append(setR(rn, newb))
    return wrap(cond, '{ %s }' % ' '.join(code))


def exclusive(g, w, cond):
    op = bits(w, 23, 20); rn = bits(w, 19, 16); rd = bits(w, 15, 12); rt = w & 15
    if rn == 15: return None
    a = g.R(rn)
    sz = {8: 2, 9: 2, 10: 3, 11: 3, 12: 0, 13: 0, 14: 1, 15: 1}.get(op)
    if sz is None: return None
    if bits(w, 9, 8) == 0:                     # armv8 lda / stl (acquire / release, not exclusive)
        if sz == 3: return None
        T = ('u8', 'u16', 'u32')[sz]
        if op & 1:
            return None if rd == 15 else wrap(cond, setR(rd, 'LDAR_(%s,%s)' % (T, a)))
        return None if rt == 15 else wrap(cond, 'STLR_(%s,%s,%s);' % (T, a, g.R(rt)))
    # bits 9-8: 11 ldrex/strex, 10 ldaex/stlex (same here: the cas is sequentially consistent)
    if op & 1:          # load
        if rd == 15: return None
        if sz == 3:
            if rd & 1 or rd == 14: return None
            return wrap(cond, '{ u64 v1_,v2_; ldxp(c,M,%s,2,&v1_,&v2_); %s %s }' % (a, setR(rd, 'v1_'), setR(rd + 1, 'v2_')))
        return wrap(cond, setR(rd, 'ldx(c,M,%s,%d)' % (a, sz)))
    if 15 in (rd, rt): return None
    if sz == 3:
        if rt & 1 or rt == 14: return None
        return wrap(cond, setR(rd, 'stxp(c,M,%s,2,%s,%s)' % (a, g.R(rt), g.R(rt + 1))))
    return wrap(cond, setR(rd, 'stx(c,M,%s,%d,%s)' % (a, sz, g.R(rt))))


# ======================================================================= misc / media
def misc(g, w, cond):
    op = bits(w, 22, 21); op2 = bits(w, 6, 4)
    if (w & 0x0FBF0FFF) == 0x010F0000:                       # mrs rd, apsr
        if (w >> 22) & 1: return None
        rd = bits(w, 15, 12)
        return None if rd == 15 else wrap(cond, setR(rd, 'a32_get_apsr(c)'))
    if (w & 0x0FB0FFF0) == 0x0120F000:                       # msr apsr_xx, rn
        if (w >> 22) & 1: return None
        return wrap(cond, 'a32_set_apsr(c,%s,%d);' % (g.R(w & 15), bits(w, 19, 16)))
    if (w & 0x0FFFFFF0) == 0x012FFF10:                       # bx
        rm = w & 15
        return ('ret' if rm == 14 else 'br', '{ t_=%s; }' % g.R(rm), ccond(cond))
    if (w & 0x0FFFFFF0) == 0x012FFF30:                       # blx reg
        rm = w & 15
        if rm == 15: return None
        return ('blr', '{ t_=%s; }' % g.R(rm), ccond(cond))
    if (w & 0x0FFF0FF0) == 0x016F0F10:                       # clz
        rd = bits(w, 15, 12)
        return None if 15 in (rd, w & 15) else wrap(cond, setR(rd, 'a32_clz(%s)' % g.R(w & 15)))
    if (w & 0x0FF000F0) == 0x01200070:                       # bkpt
        return ('brk', (bits(w, 19, 8) << 4) | (w & 15))
    if op2 == 4:                                             # armv8 crc32 / crc32c
        rd = bits(w, 15, 12); rn = bits(w, 19, 16); rm = w & 15
        if 15 in (rd, rn, rm) or w & 0xD00: return None
        return wrap(cond, setR(rd, 'a32_crc32%s(%s,%s,%d)' % ('c' if (w >> 9) & 1 else '', g.R(rn), g.R(rm), 1 << op)))
    if op2 == 5:                                             # qadd/qsub/qdadd/qdsub
        rd = bits(w, 15, 12); rn = bits(w, 19, 16); rm = w & 15
        if 15 in (rd, rn, rm): return None
        n = g.R(rn)
        if op & 2: n = 'a32_qadd(c,%s,%s)' % (n, n)
        return wrap(cond, setR(rd, 'a32_q%s(c,%s,%s)' % ('sub' if op & 1 else 'add', g.R(rm), n)))
    return None


def hint(g, w, cond):
    op = w & 0xFF
    if op in (0, 1, 3) or op >= 0xF0: return ''              # nop, yield, wfi, dbg
    if op == 2: return wrap(cond, 'c->rt->wfe(c);')
    if op == 4: return wrap(cond, 'c->rt->sev();')
    return None


def extend(g, w, cond, signed, size):
    rd = bits(w, 15, 12); rn = bits(w, 19, 16); rm = w & 15; rot = bits(w, 11, 10) * 8
    if 15 in (rd, rm): return None
    v = g.R(rm) if not rot else 'a32_ror(%s,%d)' % (g.R(rm), rot)
    T = {(1, 8): '(u32)(i32)(i8)', (0, 8): '(u32)(u8)', (1, 16): '(u32)(i32)(i16)', (0, 16): '(u32)(u16)'}[(signed, size)]
    e = '%s(%s)' % (T, v)
    if rn != 15: e = '%s+%s' % (g.R(rn), e)
    return wrap(cond, setR(rd, e))


def media(g, w, cond):
    op1 = bits(w, 24, 20); op2 = bits(w, 7, 5)
    rd = bits(w, 15, 12); rn = bits(w, 19, 16); rm = w & 15
    if op1 >> 3 == 1:                         # 01xxx: pack, saturate, reverse, extend
        o1 = op1 & 7
        if o1 == 0 and op2 & 1 == 0:          # pkhbt / pkhtb
            if 15 in (rd, rn, rm): return None
            imm5 = bits(w, 11, 7); tb = (w >> 6) & 1
            if tb:
                sh = '(u32)((i32)%s>>%d)' % (g.R(rm), imm5 or 31)
                return wrap(cond, setR(rd, '(%s&0xFFFF0000u)|(%s&0xFFFF)' % (g.R(rn), sh)))
            return wrap(cond, setR(rd, '((%s<<%d)&0xFFFF0000u)|(%s&0xFFFF)' % (g.R(rm), imm5, g.R(rn))))
        if o1 == 0 and op2 == 5:
            if 15 in (rd, rn, rm): return None
            return wrap(cond, setR(rd, 'a32_sel(c,%s,%s)' % (g.R(rn), g.R(rm))))
        if o1 in (2, 3, 6, 7) and op2 & 1 == 0:   # ssat / usat
            n = bits(w, 20, 16); sh = (w >> 6) & 1; imm5 = bits(w, 11, 7)
            if 15 in (rd, rm): return None
            v = '(i64)(i32)%s' % g.R(rm)
            if sh: v = '((i64)(i32)%s>>%d)' % (g.R(rm), imm5 or 31)
            elif imm5: v = '(i64)(i32)(%s<<%d)' % (g.R(rm), imm5)
            if o1 & 4: return wrap(cond, setR(rd, 'a32_usat(c,%s,%d)' % (v, n)))
            return wrap(cond, setR(rd, 'a32_ssat(c,%s,%d)' % (v, n + 1)))
        if o1 == 2 and op2 == 3: return extend(g, w, cond, 1, 8)
        if o1 == 3 and op2 == 3: return extend(g, w, cond, 1, 16)
        if o1 == 6 and op2 == 3: return extend(g, w, cond, 0, 8)
        if o1 == 7 and op2 == 3: return extend(g, w, cond, 0, 16)
        if 15 in (rd, rm): return None
        if o1 == 3 and op2 == 1: return wrap(cond, setR(rd, '__builtin_bswap32(%s)' % g.R(rm)))
        if o1 == 3 and op2 == 5: return wrap(cond, setR(rd, 'a32_rev16(%s)' % g.R(rm)))
        if o1 == 7 and op2 == 1: return wrap(cond, setR(rd, 'a32_rbit(%s)' % g.R(rm)))
        if o1 == 7 and op2 == 5: return wrap(cond, setR(rd, 'a32_revsh(%s)' % g.R(rm)))
        if o1 in (0, 4) and op2 == 3:             # sxtb16 / uxtb16 (+add)
            rot = bits(w, 11, 10) * 8
            v = 'a32_ror(%s,%d)' % (g.R(rm), rot)
            if o1 == 4: e = '(%s&0x00FF00FFu)' % v
            else: e = '((u32)(u16)(i16)(i8)%s|((u32)(u16)(i16)(i8)(%s>>16)<<16))' % (v, v)
            if rn != 15:
                n = g.R(rn)
                e = '(((%s+%s)&0xFFFF)|(((%s>>16)+(%s>>16))<<16))' % (n, e, n, e)
            return wrap(cond, setR(rd, e))
        return None
    if op1 >> 3 == 2:                         # 10xxx: signed multiplies, divide
        o1 = op1 & 7; rd = bits(w, 19, 16); ra = bits(w, 15, 12); rm = bits(w, 11, 8); rn = w & 15
        if 15 in (rd, rm, rn): return None
        if o1 == 1 and op2 == 0 and ra == 15: return wrap(cond, setR(rd, 'a32_sdiv(%s,%s)' % (g.R(rn), g.R(rm))))
        if o1 == 3 and op2 == 0 and ra == 15: return wrap(cond, setR(rd, 'a32_udiv(%s,%s)' % (g.R(rn), g.R(rm))))
        if o1 == 5:
            rnd = '+0x80000000ll' if op2 & 1 else ''
            p = '(i64)(i32)%s*(i64)(i32)%s' % (g.R(rn), g.R(rm))
            if op2 in (0, 1):
                acc = '' if ra == 15 else '+((i64)(i32)%s<<32)' % g.R(ra)
                return wrap(cond, setR(rd, '(u32)((u64)(%s%s%s)>>32)' % (p, acc, rnd)))
            if op2 in (6, 7):
                return wrap(cond, setR(rd, '(u32)((u64)(((i64)(i32)%s<<32)-%s%s)>>32)' % (g.R(ra), p, rnd)))
        if o1 == 0 and op2 in (0, 1, 2, 3):   # smlad/smuad/smlsd/smusd (x = swap halves of rm)
            m = g.R(rm) if not op2 & 1 else 'a32_ror(%s,16)' % g.R(rm)
            p1 = '%s*%s' % (half(g.R(rn), 0), half(m, 0)); p2 = '%s*%s' % (half(g.R(rn), 1), half(m, 1))
            e = '(i64)%s%s(i64)%s' % (p1, '-' if op2 & 2 else '+', p2)
            if ra != 15: e += '+(i64)(i32)%s' % g.R(ra)
            return wrap(cond, setR(rd, '(u32)(%s)' % e))
        return None
    if op1 == 0x18 and op2 == 0:             # usad8 / usada8
        rd = bits(w, 19, 16); ra = bits(w, 15, 12); rm = bits(w, 11, 8); rn = w & 15
        e = 'a32_usad8(%s,%s)' % (g.R(rn), g.R(rm))
        if ra != 15: e += '+%s' % g.R(ra)
        return wrap(cond, setR(rd, e))
    if op1 in (0x1A, 0x1B, 0x1E, 0x1F) and op2 & 3 == 2:      # sbfx / ubfx
        width = bits(w, 20, 16) + 1; lsb = bits(w, 11, 7)
        if rd == 15 or rm == 15 or lsb + width > 32: return None
        f = 'a32_ubfx' if op1 & 4 else 'a32_sbfx'
        return wrap(cond, setR(rd, '%s(%s,%d,%d)' % (f, g.R(rm), lsb, width)))
    if op1 in (0x1C, 0x1D) and op2 & 3 == 0:                  # bfi / bfc
        msb = bits(w, 20, 16); lsb = bits(w, 11, 7)
        if rd == 15 or msb < lsb: return None
        src = '0' if rm == 15 else g.R(rm)
        return wrap(cond, setR(rd, 'a32_bfi(%s,%s,%d,%d)' % (g.R(rd), src, lsb, msb)))
    if op1 == 0x1F and op2 == 7:                               # udf
        return ('brk', (bits(w, 19, 8) << 4) | (w & 15))
    return None


# ======================================================================= VFP
def vfp_regs(w):
    sz = (w >> 8) & 1
    Dd, vn, vd, N, M, vm = (w >> 22) & 1, bits(w, 19, 16), bits(w, 15, 12), (w >> 7) & 1, (w >> 5) & 1, w & 15
    if sz: return sz, (Dd << 4) | vd, (N << 4) | vn, (M << 4) | vm
    return sz, (vd << 1) | Dd, (vn << 1) | N, (vm << 1) | M


def vfp_imm(imm8, dbl):
    s = imm8 >> 7; b6 = (imm8 >> 6) & 1; low = imm8 & 63
    if dbl:
        r = (s << 63) | ((b6 ^ 1) << 62) | ((0xFF if b6 else 0) << 54) | (low << 48)
        return '%r' % struct.unpack('<d', struct.pack('<Q', r))[0]
    r = (s << 31) | ((b6 ^ 1) << 30) | ((0x1F if b6 else 0) << 25) | (low << 19)
    return '%rf' % struct.unpack('<f', struct.pack('<I', r))[0]


def vfp_dp(g, w, cond):
    sz, d, n, m = vfp_regs(w)
    R = D if sz else S
    T = 'f64' if sz else 'f32'
    o = (((w >> 23) & 1) << 2) | bits(w, 21, 20)          # opc1 without D
    op = (w >> 6) & 1
    dd, nn, mm = R(d), R(n), R(m)
    if o == 0: return wrap(cond, '%s=%s%s(%s)(%s*%s);' % (dd, dd, '-' if op else '+', T, nn, mm))
    if o == 1: return wrap(cond, '%s=-%s%s(%s)(%s*%s);' % (dd, dd, '-' if op else '+', T, nn, mm))
    if o == 2: return wrap(cond, '%s=%s(%s*%s);' % (dd, '-' if op else '', nn, mm))
    if o == 3: return wrap(cond, '%s=%s%s%s;' % (dd, nn, '-' if op else '+', mm))
    if o == 4: return None if op else wrap(cond, '%s=%s/%s;' % (dd, nn, mm))
    fma = 'fma' if sz else 'fmaf'
    if o == 5: return wrap(cond, '%s=%s(%s%s,%s,-%s);' % (dd, fma, '-' if op else '', nn, mm, dd))
    if o == 6: return wrap(cond, '%s=%s(%s%s,%s,%s);' % (dd, fma, '-' if op else '', nn, mm, dd))
    # o == 7: other
    if not op:
        v = vfp_imm((bits(w, 19, 16) << 4) | (w & 15), sz)
        # Koppile: a single-precision 30.0 immediate (frames per second, or a conversion that must stay 30) can be
        # changed one site at a time by a patch group; baked in as a literal no data patch could reach it
        if not sz and v == '30.0f':
            k = kimm(g)
            if k: v = 'a32_kf(0x41F00000u^%s)' % k
        return wrap(cond, '%s=%s;' % (dd, v))
    opc2 = bits(w, 19, 16); t = (w >> 7) & 1
    if opc2 == 0: return wrap(cond, ('%s=%s;' % (dd, mm)) if not t else ('%s=%s(%s);' % (dd, 'fabs' if sz else 'fabsf', mm)))
    if opc2 == 1: return wrap(cond, ('%s=-%s;' % (dd, mm)) if not t else ('%s=%s(%s);' % (dd, 'sqrt' if sz else 'sqrtf', mm)))
    if opc2 in (2, 3) and not sz:            # vcvtb/vcvtt: half <-> single, top/bottom half of Sm/Sd
        if opc2 == 2:
            return wrap(cond, '%s=a32_h2f((u16)(%s>>%d));' % (dd, SU(m), 16 if t else 0))
        mask = '0x0000FFFFu' if t else '0xFFFF0000u'
        return wrap(cond, '%s=(%s&%s)|((u32)a32_f2h(%s)<<%d);' % (SU(d), SU(d), mask, mm, 16 if t else 0))
    if opc2 == 6: return wrap(cond, '%s=%s%s(%s);' % (dd, 'trunc' if t else 'rint', '' if sz else 'f', mm))   # vrintz / vrintr
    if opc2 == 7 and not t: return wrap(cond, '%s=rint%s(%s);' % (dd, '' if sz else 'f', mm))                # vrintx
    if opc2 == 4: return wrap(cond, 'a32_fcmp(c,%s,%s);' % (dd, mm))
    if opc2 == 5: return wrap(cond, 'a32_fcmp(c,%s,0);' % dd)
    if opc2 == 7 and t:                      # vcvt between single and double
        if sz:
            dS = (bits(w, 15, 12) << 1) | ((w >> 22) & 1)
            return wrap(cond, '%s=(f32)%s;' % (S(dS), mm))
        dD = (((w >> 22) & 1) << 4) | bits(w, 15, 12)
        return wrap(cond, '%s=(f64)%s;' % (D(dD), mm))
    if opc2 == 8:                            # int -> fp, Sm always single
        mS = (bits(w, 3, 0) << 1) | ((w >> 5) & 1)
        return wrap(cond, '%s=(%s)(%s)%s;' % (dd, T, 'i32' if t else 'u32', SU(mS)))
    if opc2 in (12, 13):                     # fp -> int, Sd always single
        dS = (bits(w, 15, 12) << 1) | ((w >> 22) & 1)
        f = ('a32_f2s' if opc2 & 1 else 'a32_f2u') + ('' if t else '_r')
        return wrap(cond, '%s=(u32)%s(%s);' % (SU(dS), f, mm))
    if opc2 in (10, 11, 14, 15):             # fixed point <-> fp, in place
        sx_ = (w >> 7) & 1; size = 16 if not sx_ else 32
        imm = (((w & 15) << 1) | ((w >> 5) & 1)); fbits = size - imm
        signed = not (opc2 & 1)
        if opc2 in (10, 11):                 # to fp
            src = SU(d) if not sz else '(u32)' + DU(d)
            it = ('i16' if signed else 'u16') if size == 16 else ('i32' if signed else 'u32')
            return wrap(cond, '%s=(%s)(%s)%s/(%s)%d.0;' % (dd, T, it, src, T, 1 << fbits))
        f = 'a32_f2s' if signed else 'a32_f2u'
        v = '%s((f64)%s*%d.0)' % (f, dd, 1 << fbits)
        if size == 16:
            v = ('(u32)(i32)(i16)%s' if signed else '(u32)(u16)%s') % ('(%s<-32768? -32768 : %s>32767? 32767 : %s)' % (v, v, v)
                                                                       if signed else '(%s>65535u? 65535u : %s)' % (v, v))
        return wrap(cond, ('%s=(u32)(%s);' % (SU(d), v)) if not sz else ('%s=(u64)(u32)(%s);' % (DU(d), v)))
    return None


def vfp_xfer(g, w, cond):
    """bit4=1 coprocessor 10/11 register transfers"""
    cp = bits(w, 11, 8); L = (w >> 20) & 1; rt = bits(w, 15, 12)
    if cp == 10 and bits(w, 23, 21) == 0:                     # vmov sn <-> rt
        n = (bits(w, 19, 16) << 1) | ((w >> 7) & 1)
        if rt == 15: return None
        return wrap(cond, setR(rt, SU(n)) if L else '%s=%s;' % (SU(n), g.R(rt)))
    if cp == 10 and bits(w, 23, 21) == 7:                     # vmrs / vmsr
        reg = bits(w, 19, 16)
        if L:
            if reg == 1:
                if rt == 15: return wrap(cond, 'set_nzcv(c,c->fpsr>>28);')
                return wrap(cond, setR(rt, 'a32_fpscr(c)'))
            consts = {0: 0x41034000, 6: 0x11111111, 7: 0x10110222}   # fpsid, mvfr1, mvfr0 (cortex-a57 aarch32)
            if reg in consts and rt != 15: return wrap(cond, setR(rt, lit(consts[reg])))
            return None
        if reg == 1 and rt != 15: return wrap(cond, 'a32_set_fpscr(c,%s);' % g.R(rt))
        return None
    if cp == 11:
        dn = (((w >> 7) & 1) << 4) | bits(w, 19, 16)
        opc1 = bits(w, 22, 21); opc2 = bits(w, 6, 5)
        if rt == 15: return None
        q = dn >> 1; base = (dn & 1)
        if not L and not (w >> 23) & 1:                       # vmov dn[x], rt
            if opc1 & 2: x = ((opc1 & 1) << 2) | opc2; return wrap(cond, 'c->v[%d].b[%d]=(u8)%s;' % (q, base * 8 + x, g.R(rt)))
            if opc2 & 1: x = ((opc1 & 1) << 1) | (opc2 >> 1); return wrap(cond, 'c->v[%d].h[%d]=(u16)%s;' % (q, base * 4 + x, g.R(rt)))
            if opc2 == 0: x = opc1 & 1; return wrap(cond, 'c->v[%d].s[%d]=%s;' % (q, base * 2 + x, g.R(rt)))
            return None
        if not L:                                             # vdup qd/dd, rt
            B = (w >> 22) & 1; Q = (w >> 21) & 1; E = (w >> 5) & 1
            if Q and dn & 1: return None
            T, cnt = ('b', 8) if B else ('h', 4) if E else ('s', 2)
            n = cnt * (2 if Q else 1); first = 0 if Q else base * cnt
            return wrap(cond, '{ u32 v_=%s; for(int i_=0;i_<%d;i_++) c->v[%d].%s[%d+i_]=v_; }' % (g.R(rt), n, q, T, first))
        U = (w >> 23) & 1                                     # vmov rt, dn[x]
        if opc1 & 2:
            x = ((opc1 & 1) << 2) | opc2
            return wrap(cond, setR(rt, '%sc->v[%d].%s[%d]' % ('' if U else '(u32)(i32)', q, 'b' if U else 'sb', base * 8 + x)))
        if opc2 & 1:
            x = ((opc1 & 1) << 1) | (opc2 >> 1)
            return wrap(cond, setR(rt, '%sc->v[%d].%s[%d]' % ('' if U else '(u32)(i32)', q, 'h' if U else 'sh', base * 4 + x)))
        if opc2 == 0 and not U: x = opc1 & 1; return wrap(cond, setR(rt, 'c->v[%d].s[%d]' % (q, base * 2 + x)))
        return None
    return None


def vfp_ldst(g, w, cond):
    P = (w >> 24) & 1; U = (w >> 23) & 1; W = (w >> 21) & 1; L = (w >> 20) & 1
    rn = bits(w, 19, 16); imm8 = w & 0xFF; dbl = (w >> 8) & 1
    Dd = (w >> 22) & 1; vd = bits(w, 15, 12)
    d = ((Dd << 4) | vd) if dbl else ((vd << 1) | Dd)
    if bits(w, 24, 21) == 2:                                  # vmov to/from two core registers
        rt2 = bits(w, 19, 16); rt = bits(w, 15, 12); m = ((w >> 5) & 1, w & 15)
        if 15 in (rt, rt2) or (w & 0xD0) != 0x10: return None
        if dbl:
            mm = (m[0] << 4) | m[1]
            if L: return wrap(cond, '{ u64 v_=%s; %s %s }' % (DU(mm), setR(rt, 'v_'), setR(rt2, 'v_>>32')))
            return wrap(cond, '%s=((u64)%s<<32)|%s;' % (DU(mm), g.R(rt2), g.R(rt)))
        mm = (m[1] << 1) | m[0]
        if mm == 31: return None
        if L: return wrap(cond, '{ u32 v_=%s, v2_=%s; %s %s }' % (SU(mm), SU(mm + 1), setR(rt, 'v_'), setR(rt2, 'v2_')))
        return wrap(cond, '%s=%s; %s=%s;' % (SU(mm), g.R(rt), SU(mm + 1), g.R(rt2)))
    if P and not W:                                           # vldr / vstr
        off = imm8 * 4
        if rn == 15:
            a = ((g.pc + 8) & ~3) + (off if U else -off)
            lit_load(g, a, 8 if dbl else 4)
            ae = lit(a)
        else:
            ae = '(u32)(%s%s%d)' % (g.R(rn), '+' if U else '-', off)
        if dbl:
            return wrap(cond, ('%s=RD64(%s);' % (DU(d), ae)) if L else 'WR64(%s,%s);' % (ae, DU(d)))
        return wrap(cond, ('%s=RD32(%s);' % (SU(d), ae)) if L else 'WR32(%s,%s);' % (ae, SU(d)))
    if (P, U) not in ((0, 1), (1, 0)) or (P and not W) or rn == 15: return None
    nreg = imm8 // 2 if dbl else imm8
    if not nreg or d + nreg > (32 if dbl else 32): return None
    code = ['u32 b_=%s; u32 a_=%s;' % (g.R(rn), 'b_' if U else '(u32)(b_-%d)' % (imm8 * 4))]
    for i in range(nreg):
        if dbl:
            code.append(('%s=RD64(a_+%d);' % (DU(d + i), 8 * i)) if L else 'WR64(a_+%d,%s);' % (8 * i, DU(d + i)))
        else:
            code.append(('%s=RD32(a_+%d);' % (SU(d + i), 4 * i)) if L else 'WR32(a_+%d,%s);' % (4 * i, SU(d + i)))
    if W: code.append(setR(rn, '(u32)(b_%s%d)' % ('+' if U else '-', imm8 * 4)))
    return wrap(cond, '{ %s }' % ' '.join(code))


def coproc15(g, w, cond):
    if bits(w, 27, 24) == 0xE and (w >> 4) & 1:              # mrc / mcr
        opc1 = bits(w, 23, 21); L = (w >> 20) & 1; crn = bits(w, 19, 16); rt = bits(w, 15, 12)
        opc2 = bits(w, 7, 5); crm = w & 15; k = (opc1, crn, crm, opc2)
        if rt == 15: return None
        if L:
            if k == (0, 13, 0, 3): return wrap(cond, setR(rt, 'c->tpidrro'))       # tpidruro: thread local storage
            if k == (0, 13, 0, 2): return wrap(cond, setR(rt, 'c->tpidr'))         # tpidrurw
            if k == (0, 14, 0, 0): return wrap(cond, setR(rt, '19200000'))         # cntfrq
            return None
        if k == (0, 13, 0, 2): return wrap(cond, 'c->tpidr=%s;' % g.R(rt))
        if k in ((0, 7, 10, 5), (0, 7, 10, 4)): return wrap(cond, 'SWR_FENCE();')  # cp15 dmb / dsb
        if k == (0, 7, 5, 4): return ''                                             # cp15 isb
        return None
    if bits(w, 27, 21) == 0x62 and (w >> 20) & 1:            # mrrc
        rt2 = bits(w, 19, 16); rt = bits(w, 15, 12); opc1 = bits(w, 7, 4); crm = w & 15
        if crm == 14 and opc1 in (0, 1) and 15 not in (rt, rt2) and rt != rt2:      # cntpct / cntvct
            return wrap(cond, '{ u64 t_=c->rt->ticks(); %s %s }' % (setR(rt, 't_'), setR(rt2, 't_>>32')))
    return None


# ======================================================================= unconditional space
def uncond(g, w):
    if w == 0xF57FF01F: return 'c->excl_on=0;'                      # clrex
    if (w & 0xFFFFFFF0) in (0xF57FF040, 0xF57FF050): return 'SWR_FENCE();'   # dsb / dmb
    if (w & 0xFFFFFFF0) == 0xF57FF060: return ''                     # isb
    if (w & 0xFD30F000) == 0xF510F000 or (w & 0xFD30F010) == 0xF710F000: return ''    # pld / pldw
    if (w & 0xFF70F000) == 0xF450F000 or (w & 0xFF70F010) == 0xF650F000: return ''    # pli
    if (w & 0xFF000E10) == 0xFE000A00: return vfp_v8(g, w)
    import a32neon
    return a32neon.emit(g, w)


def vfp_v8(g, w):
    """armv8 additions in the unconditional space: vsel, vmaxnm/vminnm, vrint{a,n,p,m}, vcvt{a,n,p,m}"""
    sz, d, n, m = vfp_regs(w)
    R = D if sz else S
    f = '' if sz else 'f'
    if not (w >> 23) & 1:                                     # vsel
        cc = ['c->z', 'c->vf', '(c->n==c->vf)', '(!c->z&&c->n==c->vf)'][bits(w, 21, 20)]
        return '%s=%s? %s : %s;' % (R(d), cc, R(n), R(m))
    if bits(w, 21, 20) == 0:                                  # vmaxnm / vminnm
        return '%s=fm%s%s(%s,%s);' % (R(d), 'in' if (w >> 6) & 1 else 'ax', f, R(n), R(m))
    if bits(w, 21, 20) == 3 and (w >> 6) & 1:
        rm = bits(w, 17, 16)
        rnd = ['round', 'rint', 'ceil', 'floor'][rm] + f
        if bits(w, 19, 18) == 2:                              # vrint
            return '%s=%s(%s);' % (R(d), rnd, R(m))
        if bits(w, 19, 18) == 3:                              # vcvt to integer with a rounding mode, Sd always single
            dS = (bits(w, 15, 12) << 1) | ((w >> 22) & 1)
            return '%s=(u32)%s((f64)%s(%s));' % (SU(dS), 'a32_f2s' if (w >> 7) & 1 else 'a32_f2u', rnd, R(m))
    return None


# ======================================================================= top level
def emit(g, w):
    cond = w >> 28
    if cond == 15: return uncond(g, w)
    op = bits(w, 27, 25)
    if op in (0, 1):
        if op == 0 and (w & 0x90) == 0x90:                        # multiplies, extra loads, sync
            if bits(w, 6, 5) == 0:
                if bits(w, 27, 24) == 0: return multiply(g, w, cond)
                if bits(w, 27, 23) == 3: return exclusive(g, w, cond)
                return None                                       # swp
            return ldst_extra(g, w, cond)
        o = bits(w, 24, 23); S_ = (w >> 20) & 1
        if o == 2 and not S_:
            if op == 1:
                k = bits(w, 22, 20)
                if k == 0: return wrap(cond, setR(bits(w, 15, 12), lit((bits(w, 19, 16) << 12) | (w & 0xFFF))))     # movw
                if k == 4:
                    rd = bits(w, 15, 12); hi = (bits(w, 19, 16) << 12) | (w & 0xFFF); v = lit(hi << 16)
                    if hi in KIMM_MOVT:
                        k = kimm(g)
                        if k: v = '(%s^%s)' % (v, k)
                    return wrap(cond, setR(rd, '(%s&0xFFFF)|%s' % (g.R(rd), v)))
                if k == 2 and bits(w, 19, 16) == 0: return hint(g, w, cond)
                if k in (2, 6):                                   # msr apsr, #imm
                    if (w >> 22) & 1: return None
                    return wrap(cond, 'a32_set_apsr(c,%s,%d);' % (lit(ror32(w & 0xFF, bits(w, 11, 8) * 2)), bits(w, 19, 16)))
                return None
            if (w & 0x90) == 0x80: return mul_half(g, w, cond)
            return misc(g, w, cond)
        return data_proc(g, w, cond)
    if op == 2 or (op == 3 and not (w >> 4) & 1): return ldst_word(g, w, cond)
    if op == 3: return media(g, w, cond)
    if op == 4: return ldst_multi(g, w, cond)
    if op == 5:
        t = (g.pc + 8 + (sx(w & 0xFFFFFF, 24) << 2)) & 0xFFFFFFFF
        if (w >> 24) & 1: return ('bl', t, ccond(cond))
        return ('b', t) if cond == 14 else ('bc', COND[cond], t)
    if op == 6:
        cp = bits(w, 11, 8)
        if cp in (10, 11): return vfp_ldst(g, w, cond)
        if cp == 15: return coproc15(g, w, cond)
        return None
    # op == 7
    if (w >> 24) & 1: return ('svc', w & 0xFFFFFF, ccond(cond))
    cp = bits(w, 11, 8)
    if cp in (10, 11): return vfp_xfer(g, w, cond) if (w >> 4) & 1 else vfp_dp(g, w, cond)
    if cp == 15: return coproc15(g, w, cond)
    return None


_cache = {}


KHOOK = 0x109A8       # main: the constructor of the game's named tuning values; the runtime can note each one (swr_khook)


def emit_static(w, pc):
    if pc - KIMM_BASE == KHOOK:
        res = emit(Ctx(pc), w); assert isinstance(res, str)
        return 'if(swr_khook) swr_khook(c); ' + res
    if pc - KIMM_BASE in KSCALE:
        g = Ctx(pc); res = emit(g, w); d = (bits(w, 15, 12) << 1) | ((w >> 22) & 1)
        assert isinstance(res, str) and bits(w, 11, 8) == 10, 'not a single-precision load at %X' % pc
        return res + ' %s=%s*a32_kf(0x3F800000u^%s);' % (S(d), S(d), kimm(g))
    r = _cache.get(w)
    if r is not None: return r[0]
    g = Ctx(pc)
    res = emit(g, w)
    if not g.pcused: _cache[w] = (res,)
    return res
