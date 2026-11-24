# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
# Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen.
"""a32neon: AArch32 Advanced SIMD (NEON) -> C, the subset 32-bit games use (koppile). D n is half of v[n>>1],
Q n is v[n] (n even in the encoding). operands are copied into V128 temporaries, the lanes computed, the result
copied back, so a destination that is also a source works. returns plain C or None (unsupported)."""
from a32 import bits, lit, setR, vfp_imm


# ----------------------------------------------------------------------- register helpers
def dreg(hi, lo): return (hi << 4) | lo


def load(name, r, q):
    if q: return 'V128 %s=c->v[%d];' % (name, r >> 1)
    return 'V128 %s; %s.d[0]=c->v[%d].d[%d]; %s.d[1]=0;' % (name, name, r >> 1, r & 1, name)


def store(name, r, q):
    if q: return 'c->v[%d]=%s;' % (r >> 1, name)
    return 'c->v[%d].d[%d]=%s.d[0];' % (r >> 1, r & 1, name)


def lanes(q, esize): return (16 if q else 8) // esize


UT = {1: 'b', 2: 'h', 4: 's', 8: 'd'}
ST = {1: 'sb', 2: 'sh', 4: 'ss', 8: 'sd'}
CT = {1: 'u8', 2: 'u16', 4: 'u32', 8: 'u64'}
SCT = {1: 'i8', 2: 'i16', 4: 'i32', 8: 'i64'}


def three(w, expr, esize, field='s', dst_field=None, acc=False):
    """d[i] = expr(n[i], m[i]) for every lane. expr uses N and M (and D when acc)"""
    q = (w >> 6) & 1
    d = dreg((w >> 22) & 1, bits(w, 15, 12)); n = dreg((w >> 7) & 1, bits(w, 19, 16)); m = dreg((w >> 5) & 1, w & 15)
    if q and (d | n | m) & 1: return None
    df = dst_field or field
    if field == 'f':       # standard fpscr: flush the inputs, and the result unless it's a compare mask
        e = expr.replace('N', 'a32_fzi(n_.f[i_])').replace('M', 'a32_fzi(m_.f[i_])').replace('D', 'a32_fzi(r_.f[i_])')
        if df == 'f': e = 'a32_fzo(%s)' % e
    else:
        e = expr.replace('N', 'n_.%s[i_]' % field).replace('M', 'm_.%s[i_]' % field).replace('D', 'r_.%s[i_]' % df)
    return '{ %s %s %s for(int i_=0;i_<%d;i_++) r_.%s[i_]=%s; %s }' % (
        load('n_', n, q), load('m_', m, q), load('r_', d, q), lanes(q, esize), df, e, store('r_', d, q))


# ----------------------------------------------------------------------- three registers, same length
FLOAT3 = {
    (13, 0, 0, 0): 'N+M', (13, 0, 0, 1): 'N-M', (13, 0, 1, 1): 'fabsf(N-M)',
    (13, 1, 0, 0): 'D+a32_fzo(N*M)', (13, 1, 0, 1): 'D-a32_fzo(N*M)', (13, 1, 1, 0): 'N*M',   # vmla/vmls flush the product too
    (15, 0, 0, 0): 'a32_fmax(N,M)', (15, 0, 0, 1): 'a32_fmin(N,M)',
    (15, 1, 0, 0): '(2.0f-N*M)', (15, 1, 0, 1): '((3.0f-N*M)*0.5f)',
    (15, 1, 1, 0): 'fmaxf(N,M)', (15, 1, 1, 1): 'fminf(N,M)',
    (12, 1, 0, 0): 'fmaf(N,M,D)', (12, 1, 0, 1): 'fmaf(-N,M,D)',
}
FCMP3 = {(14, 0, 0, 0): 'N==M', (14, 0, 1, 0): 'N>=M', (14, 0, 1, 1): 'N>M',
         (14, 1, 1, 0): 'fabsf(N)>=fabsf(M)', (14, 1, 1, 1): 'fabsf(N)>fabsf(M)'}


def three_same(w):
    U = (w >> 24) & 1; A = bits(w, 11, 8); B = (w >> 4) & 1; C = bits(w, 21, 20)
    if A >= 12 and not (A == 12 and B == 0):
        if C & 1: return None                                 # sz=1 (f16) not in A32 v8.0
        k = (A, B, U, C >> 1)
        if k in FLOAT3: return three(w, FLOAT3[k], 4, 'f', acc=True)
        if k in FCMP3: return three(w, '(%s)? 0xFFFFFFFFu : 0' % FCMP3[k], 4, 'f', 's')
        if k[:3] in ((13, 0, 1), (15, 0, 1)) and C >> 1 == 0 and A == 13:     # vpadd.f32
            return pairwise(w, '+')
        if (A, B, U) == (15, 0, 1):
            return pairwise(w, 'max' if not C >> 1 else 'min')
        return None
    esize = 1 << C
    if A == 1 and B == 1:                                     # logic, size field = op
        if U == 0:
            e = {0: 'N&M', 1: 'N&~M', 2: 'N|M', 3: 'N|~M'}[C]
        else:
            e = {0: 'N^M', 1: '(N&D)|(M&~D)', 2: '(N&M)|(D&~M)', 3: '(D&M)|(N&~M)'}[C]
        return three(w, e, 8, 'd', acc=True)
    T = UT[esize]; S = ST[esize]; ct = CT[esize]
    if A == 8 and B == 0: return three(w, '(%s)(N%sM)' % (ct, '-' if U else '+'), esize, T)
    if A == 8 and B == 1:
        return three(w, ('(N==M)? (%s)~0ull : 0' if U else '(N&M)? (%s)~0ull : 0') % ct, esize, T)
    if A == 9 and B == 1 and not U: return three(w, '(%s)(N*M)' % ct, esize, T)
    if A == 9 and B == 0: return three(w, '(%s)(D%sN*M)' % (ct, '-' if U else '+'), esize, T, acc=True)
    if A == 3:
        f = T if U else S
        return three(w, '(N%sM)? (%s)~0ull : 0' % ('>=' if B else '>', ct), esize, f, T)
    if A == 6:
        f = T if U else S
        return three(w, '(N%sM)? N : M' % ('<' if B else '>'), esize, f)
    if A in (0, 2) and B == 1:            # vqadd / vqsub (saturating)
        if esize == 8: return None
        lo, hi = (0, (1 << (esize * 8)) - 1) if U else (-(1 << (esize * 8 - 1)), (1 << (esize * 8 - 1)) - 1)
        f = T if U else S
        e = '(%s)a32_clamp((i64)N%s(i64)M,%dll,%dll)' % (ct, '-' if A == 2 else '+', lo, hi)
        if U: e = e.replace('(i64)N', '(i64)(u64)N').replace('(i64)M', '(i64)(u64)M')
        return three(w, e, esize, f, T)
    if A == 11 and B == 1 and not U:      # vpadd (integer)
        if (w >> 6) & 1 or esize == 8: return None
        dd = dreg((w >> 22) & 1, bits(w, 15, 12)); n = dreg((w >> 7) & 1, bits(w, 19, 16)); m = dreg((w >> 5) & 1, w & 15)
        ne = 8 // esize
        parts = ['r_.%s[%d]=(%s)(%s.%s[%d]+%s.%s[%d]);' % (T, i if i < ne // 2 else i, ct, 'n_' if i < ne // 2 else 'm_', T,
                 2 * (i % (ne // 2)), 'n_' if i < ne // 2 else 'm_', T, 2 * (i % (ne // 2)) + 1) for i in range(ne)]
        return '{ %s %s V128 r_; r_.d[1]=0; %s c->v[%d].d[%d]=r_.d[0]; }' % (load('n_', n, 0), load('m_', m, 0), ' '.join(parts), dd >> 1, dd & 1)
    if A in (4, 5) and B == 0:            # vshl / vrshl by register: Dd = Dm shifted by the bottom byte of Dn
        fn = ('a32_rshl' if A == 5 else 'a32_shl') + ('_u' if U else '_s')
        f = T if U else S
        # three() names Vn N and Vm M; the value shifted is Vm, the shift count Vn
        return three(w, '(%s)%s(M,(i64)(i8)N,%d)' % (ct, fn, esize * 8), esize, f)
    return None


def pairwise(w, op):
    q = (w >> 6) & 1
    if q: return None
    d = dreg((w >> 22) & 1, bits(w, 15, 12)); n = dreg((w >> 7) & 1, bits(w, 19, 16)); m = dreg((w >> 5) & 1, w & 15)
    f = {'+': 'a32_fzo(a32_fzi(%s)+a32_fzi(%s))', 'max': 'a32_fzo(a32_fmax(a32_fzi(%s),a32_fzi(%s)))',
         'min': 'a32_fzo(a32_fmin(a32_fzi(%s),a32_fzi(%s)))'}[op]
    return '{ %s %s V128 r_; r_.f[0]=%s; r_.f[1]=%s; %s }' % (
        load('n_', n, 0), load('m_', m, 0), f % ('n_.f[0]', 'n_.f[1]'), f % ('m_.f[0]', 'm_.f[1]'),
        'c->v[%d].d[%d]=r_.d[0];' % (d >> 1, d & 1))


# ----------------------------------------------------------------------- one register and a modified immediate
def adv_imm(op, cmode, imm8):
    if cmode < 8:
        v = imm8 << (8 * (cmode >> 1)); return v | (v << 32)
    if cmode < 12:
        v = imm8 << (8 * ((cmode >> 1) & 1)); v |= v << 16; return v | (v << 32)
    if cmode == 12: v = (imm8 << 8) | 0xFF; return v | (v << 32)
    if cmode == 13: v = (imm8 << 16) | 0xFFFF; return v | (v << 32)
    if cmode == 14:
        if not op: return int.from_bytes(bytes([imm8]) * 8, 'little')
        return int.from_bytes(bytes(0xFF if (imm8 >> i) & 1 else 0 for i in range(8)), 'little')
    import struct
    f = float(vfp_imm(imm8, 0)[:-1])
    v = struct.unpack('<I', struct.pack('<f', f))[0]
    return v | (v << 32)


def mod_imm(w):
    q = (w >> 6) & 1; op = (w >> 5) & 1; cmode = bits(w, 11, 8)
    d = dreg((w >> 22) & 1, bits(w, 15, 12))
    if q and d & 1: return None
    imm8 = (((w >> 24) & 1) << 7) | (bits(w, 18, 16) << 4) | (w & 15)
    if cmode == 15 and op: return None
    v = adv_imm(op, cmode, imm8)
    orr = cmode < 12 and cmode & 1
    if orr:                                                   # vorr / vbic immediate
        parts =['c->v[%d].d[%d]%s=%s;' % (d >> 1, i, '|' if not op else '&', '0x%Xull' % (v if not op else ~v & 0xFFFFFFFFFFFFFFFF))
                 for i in ((0, 1) if q else (d & 1,))]
        return ' '.join(parts)
    if op and not (cmode == 14): v = ~v & 0xFFFFFFFFFFFFFFFF
    return ' '.join('c->v[%d].d[%d]=0x%Xull;' % (d >> 1, i, v) for i in ((0, 1) if q else (d & 1,)))


# ----------------------------------------------------------------------- two registers, misc
def two_misc(w):
    size = bits(w, 19, 18); A = bits(w, 17, 16); B = bits(w, 10, 7); q = (w >> 6) & 1
    d = dreg((w >> 22) & 1, bits(w, 15, 12)); m = dreg((w >> 5) & 1, w & 15)
    if q and (d | m) & 1: return None
    esize = 1 << size; n = lanes(q, esize)

    def un(expr, field='s', dfield=None, es=4):
        df = dfield or field
        return '{ %s V128 r_; r_.d[1]=0; for(int i_=0;i_<%d;i_++) r_.%s[i_]=%s; %s }' % (
            load('m_', m, q), lanes(q, es), df, expr.replace('M', 'm_.%s[i_]' % field), store('r_', d, q))
    if A == 3 and B >> 2 == 3 and size == 2:                  # vcvt between f32 and s32/u32
        op = B & 3
        return [un('(f32)(i32)M', 's', 'f'), un('(f32)(u32)M', 's', 'f'),
                un('(u32)a32_f2s(M)', 'f', 's'), un('(u32)a32_f2u(M)', 'f', 's')][op]
    if A == 3 and B in (8, 9, 10, 11) and size == 2:         # vrecpe / vrsqrte: B = 1 0 F rsqrt
        if not (B >> 1) & 1: return None                      # unsigned integer estimates
        return un('a32_rsqrte(a32_fzi(M))' if B & 1 else 'a32_recpe(a32_fzi(M))', 'f', 'f')
    if A == 1 and size == 2 and B in (14, 15):                # vabs.f32 / vneg.f32
        return un('fabsf(M)' if B == 14 else '-M', 'f')
    if A == 1 and B in (6, 7):                                # vabs / vneg integer
        S = ST[esize]
        return un(('(%s)(-M)' if B & 1 else '(%s)(M<0? -M : M)') % SCT[esize], S, S, esize)
    if A == 1 and size == 2 and B in (8, 9, 10, 11, 12):      # float compares against zero
        op = {8: '>', 9: '>=', 10: '==', 11: '<=', 12: '<'}[B]
        return un('(a32_fzi(M)%s0.0f)? 0xFFFFFFFFu : 0' % op, 'f', 's')     # a denormal input counts as 0
    if A == 0 and B == 11:                                    # vmvn
        return un('~M', 'd', 'd', 8)
    if A == 0 and B in (0, 1, 2):                             # vrev64 / vrev32 / vrev16
        grp = 8 >> B
        if esize >= grp: return None
        per = grp // esize
        T = UT[esize]
        return '{ %s V128 r_; r_.d[1]=0; for(int i_=0;i_<%d;i_++) r_.%s[i_]=m_.%s[(i_/%d)*%d+%d-1-i_%%%d]; %s }' % (
            load('m_', m, q), lanes(q, esize), T, T, per, per, per, per, store('r_', d, q))
    if A == 2 and B in (1, 2, 3) and size < 3:                # vtrn / vuzp / vzip (both registers change)
        T = UT[esize]; L = lanes(q, esize)
        pre = '%s %s V128 a_=x_, b_=y_; %s t_[%d];' % (load('x_', d, q), load('y_', m, q), CT[esize], 2 * L)
        post = '%s %s' % (store('a_', d, q), store('b_', m, q))
        if B == 1:
            return '{ %s for(int i_=0;i_<%d;i_+=2){ a_.%s[i_+1]=y_.%s[i_]; b_.%s[i_]=x_.%s[i_+1]; } %s }' % (pre, L, T, T, T, T, post)
        if B == 2:      # unzip: d gets the even lanes of d:m, m the odd ones
            return ('{ %s for(int i_=0;i_<%d;i_++){ t_[i_]=x_.%s[i_]; t_[i_+%d]=y_.%s[i_]; } '
                    'for(int i_=0;i_<%d;i_++){ a_.%s[i_]=t_[2*i_]; b_.%s[i_]=t_[2*i_+1]; } %s }' % (pre, L, T, L, T, L, T, T, post))
        return ('{ %s for(int i_=0;i_<%d;i_++){ t_[2*i_]=x_.%s[i_]; t_[2*i_+1]=y_.%s[i_]; } '     # zip: interleave
                'for(int i_=0;i_<%d;i_++){ a_.%s[i_]=t_[i_]; b_.%s[i_]=t_[i_+%d]; } %s }' % (pre, L, T, T, L, T, T, L, post))
    if A == 2 and B == 0:                                     # vswp
        return '{ %s %s %s %s }' % (load('x_', d, q), load('y_', m, q), store('y_', d, q), store('x_', m, q))
    if A == 2 and B == 4 and not q and size < 3:              # vmovn: q source, d destination
        if m & 1: return None
        T = UT[esize]; W = UT[esize * 2]
        return '{ V128 m_=c->v[%d]; V128 r_; for(int i_=0;i_<%d;i_++) r_.%s[i_]=(%s)m_.%s[i_]; c->v[%d].d[%d]=r_.d[0]; }' % (
            m >> 1, 8 // esize, T, CT[esize], W, d >> 1, d & 1)
    if A == 2 and B in (8, 9, 10, 11) and size == 2:          # armv8 vrint{n,x,a,z,m,p} (vector)
        return None
    return None


# ----------------------------------------------------------------------- loads / stores
def ldst(g, w):
    A = (w >> 23) & 1; L = (w >> 21) & 1; rn = bits(w, 19, 16); rm = w & 15
    d = dreg((w >> 22) & 1, bits(w, 15, 12))
    if rn == 15: return None
    if not A:
        t = bits(w, 11, 8)
        nregs = {7: 1, 10: 2, 6: 3, 2: 4}.get(t)
        st = {8: (2, 1, 1), 9: (2, 1, 2), 3: (2, 2, 2), 4: (3, 1, 1), 5: (3, 1, 2), 0: (4, 1, 1), 1: (4, 1, 2)}.get(t)
        if st:                                                # vld2/3/4, vst2/3/4: interleaved n-element structures
            n, regs, inc = st; es = 1 << bits(w, 7, 6)
            if es == 8 or d + (regs - 1) + (n - 1) * inc >= 32: return None
            T = UT[es]; ne = 8 // es; rd = {1: 'RD8', 2: 'RD16', 4: 'RD32'}[es]; wr = 'WR%d' % (es * 8)
            code = ['u32 a_=%s;' % g.R(rn)]; off = 0
            for r in range(regs):
                for e in range(ne):
                    for k in range(n):
                        reg = d + r + k * inc
                        lane = 'c->v[%d].%s[%d]' % (reg >> 1, T, (reg & 1) * ne + e)
                        code.append(('%s=%s(a_+%d);' % (lane, rd, off)) if L else '%s(a_+%d,%s);' % (wr, off, lane))
                        off += es
            total = off
        else:
            if nregs is None or d + nregs > 32: return None
            code = ['u32 a_=%s;' % g.R(rn)]
            for i in range(nregs):
                r = d + i
                code.append(('c->v[%d].d[%d]=RD64(a_+%d);' % (r >> 1, r & 1, 8 * i)) if L else
                            'WR64(a_+%d,c->v[%d].d[%d]);' % (8 * i, r >> 1, r & 1))
            total = 8 * nregs
    else:
        size = bits(w, 11, 10); t = bits(w, 9, 8)
        if t != 0: return None
        if size == 3:                                         # vld1 to all lanes
            if not L: return None
            es = 1 << bits(w, 7, 6); nr = 2 if (w >> 5) & 1 else 1
            if es == 8: return None
            T = UT[es]; rd = {1: 'RD8', 2: 'RD16', 4: 'RD32'}[es]
            code = ['u32 a_=%s; %s v_=%s(a_);' % (g.R(rn), CT[es], rd)]
            for i in range(nr):
                r = d + i
                code.append('for(int i_=0;i_<%d;i_++) c->v[%d].%s[%d+i_]=v_;' % (8 // es, r >> 1, T, (r & 1) * (8 // es)))
            total = es
        else:
            es = 1 << size; ia = bits(w, 7, 4)
            idx = ia >> (1 + size)
            T = UT[es]; lane = (d & 1) * (8 // es) + idx
            fn = {1: '8', 2: '16', 4: '32'}[es]
            code = ['u32 a_=%s;' % g.R(rn), ('c->v[%d].%s[%d]=RD%s(a_);' % (d >> 1, T, lane, fn)) if L else
                    'WR%s(a_,c->v[%d].%s[%d]);' % (fn, d >> 1, T, lane)]
            total = es
    if rm == 13: code.append(setR(rn, '%s+%d' % (g.R(rn), total)))
    elif rm != 15: code.append(setR(rn, '%s+%s' % (g.R(rn), g.R(rm))))
    return '{ %s }' % ' '.join(code)


# ----------------------------------------------------------------------- the rest of the bit23=1 space
def ext(w):
    q = (w >> 6) & 1; imm = bits(w, 11, 8)
    d = dreg((w >> 22) & 1, bits(w, 15, 12)); n = dreg((w >> 7) & 1, bits(w, 19, 16)); m = dreg((w >> 5) & 1, w & 15)
    if q and (d | n | m) & 1: return None
    N = 16 if q else 8
    if not q and imm > 7: return None
    return '{ %s %s V128 r_; r_.d[1]=0; for(int i_=0;i_<%d;i_++) r_.b[i_]= i_+%d<%d? n_.b[i_+%d] : m_.b[i_+%d-%d]; %s }' % (
        load('n_', n, q), load('m_', m, q), N, imm, N, imm, imm, N, store('r_', d, q))


def dup_scalar(w):
    q = (w >> 6) & 1; imm4 = bits(w, 19, 16)
    d = dreg((w >> 22) & 1, bits(w, 15, 12)); m = dreg((w >> 5) & 1, w & 15)
    if q and d & 1: return None
    if imm4 & 1: es, x = 1, imm4 >> 1
    elif imm4 & 2: es, x = 2, imm4 >> 2
    elif imm4 & 4: es, x = 4, imm4 >> 3
    else: return None
    T = UT[es]
    return '{ %s v_=c->v[%d].%s[%d]; V128 r_; r_.d[1]=0; for(int i_=0;i_<%d;i_++) r_.%s[i_]=v_; %s }' % (
        CT[es], m >> 1, T, (m & 1) * (8 // es) + x, lanes(q, es), T, store('r_', d, q))


def scalar(w):
    """two registers and a scalar: vmul/vmla/vmls by element (f32 and i16/i32)"""
    q = (w >> 24) & 1; size = bits(w, 21, 20); op = bits(w, 11, 8)
    d = dreg((w >> 22) & 1, bits(w, 15, 12)); n = dreg((w >> 7) & 1, bits(w, 19, 16))
    if q and (d | n) & 1: return None
    if size == 2: m, x = w & 15, (w >> 5) & 1
    elif size == 1: m, x = w & 7, (((w >> 5) & 1) << 1) | ((w >> 3) & 1)
    else: return None
    es = 1 << size
    fl = op & 1
    if fl and size != 2: return None
    T = 'f' if fl else UT[es]
    sc = 'c->v[%d].%s[%d]' % (m >> 1, T, (m & 1) * (8 // es) + x)
    e = {0: 'D+N*S', 4: 'D-N*S', 8: 'N*S'}.get(op & ~1)
    if fl and e: e = e.replace('N*S', 'a32_fzo(N*S)') if op & ~1 != 8 else e
    if e is None: return None
    if not fl:
        e = '(%s)(%s)' % (CT[es], e)
        e = e.replace('N', 'n_.%s[i_]' % T).replace('S', 's_').replace('D', 'r_.%s[i_]' % T)
    else:
        e = 'a32_fzo(%s)' % e.replace('N', 'a32_fzi(n_.f[i_])').replace('S', 'a32_fzi(s_)').replace('D', 'a32_fzi(r_.f[i_])')
    return '{ %s %s %s s_=%s; for(int i_=0;i_<%d;i_++) r_.%s[i_]=%s; %s }' % (
        load('n_', n, q), load('r_', d, q), 'f32' if fl else CT[es], sc, lanes(q, es), T, e, store('r_', d, q))


def diff(w):
    """three registers of different lengths: vmull / vmlal / vmlsl / vaddl / vsubl (q destination, d sources)"""
    U = (w >> 24) & 1; size = bits(w, 21, 20); op = bits(w, 11, 8)
    d = dreg((w >> 22) & 1, bits(w, 15, 12)); n = dreg((w >> 7) & 1, bits(w, 19, 16)); m = dreg((w >> 5) & 1, w & 15)
    if d & 1 or size == 3: return None
    es = 1 << size
    src = UT[es] if U else ST[es]; dst = UT[es * 2] if U else ST[es * 2]
    e = {12: 'N*M', 8: 'D+N*M', 10: 'D-N*M', 0: 'N+M', 2: 'N-M'}.get(op)
    if e is None: return None
    e = e.replace('N', '(%s)n_.%s[i_]' % (SCT[es * 2] if not U else CT[es * 2], src)).replace(
        'M', '(%s)m_.%s[i_]' % (SCT[es * 2] if not U else CT[es * 2], src)).replace('D', 'r_.%s[i_]' % dst)
    return '{ %s %s V128 r_=c->v[%d]; for(int i_=0;i_<%d;i_++) r_.%s[i_]=%s; c->v[%d]=r_; }' % (
        load('n_', n, 0), load('m_', m, 0), d >> 1, 8 // es, dst, e, d >> 1)


def shift_imm(w):
    U = (w >> 24) & 1; imm6 = bits(w, 21, 16); op = bits(w, 11, 8); L = (w >> 7) & 1; q = (w >> 6) & 1
    d = dreg((w >> 22) & 1, bits(w, 15, 12)); m = dreg((w >> 5) & 1, w & 15)
    # right shifts encode 2*esize - shift, left shifts esize + shift (64-bit lanes: L=1, shift or 64 - shift)
    if L: es, sh = 8, 64 - imm6
    elif imm6 >> 5: es, sh = 4, 64 - imm6
    elif imm6 >> 4: es, sh = 2, 32 - imm6
    elif imm6 >> 3: es, sh = 1, 16 - imm6
    else: return None
    bitsz = es * 8
    if op == 10 and not L:                                    # vshll / vmovl: q destination from d
        if d & 1: return None
        left = imm6 & (bitsz - 1)
        src = UT[es] if U else ST[es]; dst = UT[es * 2] if U else ST[es * 2]
        return '{ %s V128 r_; for(int i_=0;i_<%d;i_++) r_.%s[i_]=(%s)((%s)m_.%s[i_]<<%d); c->v[%d]=r_; }' % (
            load('m_', m, 0), 8 // es, dst, CT[es * 2], SCT[es * 2] if not U else CT[es * 2], src, left, d >> 1)
    if op in (8, 9) and not L:                                # narrowing shifts: q source (2*esize lanes) -> d
        if m & 1 or es == 8: return None
        sh2 = 2 * bitsz - (imm6 & ((2 * bitsz) - 1)) if False else None
        # for narrowing the encoding is about the destination size: es is the narrow size, shift = es*8 - imm6 low bits
        nb = bitsz; shn = nb - (imm6 & (nb - 1))
        wide = UT[es * 2] if U else ST[es * 2]
        rnd = (w >> 6) & 1
        src = '(i64)m_.%s[i_]' % wide
        val = '(%s%s)>>%d' % (src, '+%dll' % (1 << (shn - 1)) if rnd else '', shn)
        if op == 8 and not U:                                 # vshrn / vrshrn: plain truncation
            e = '(%s)(%s)' % (CT[es], val)
        else:
            if op == 8: src = '(i64)m_.%s[i_]' % (ST[es * 2]); val = '(%s%s)>>%d' % (src, '+%dll' % (1 << (shn - 1)) if rnd else '', shn)
            signed_out = (op == 9 and not U)
            lo, hi = ((-(1 << (nb - 1)), (1 << (nb - 1)) - 1) if signed_out else (0, (1 << nb) - 1))
            e = '(%s)a32_clamp(%s,%dll,%dll)' % (CT[es], val, lo, hi)
            if op == 9 and U: e = e.replace('(i64)m_', '(i64)(u64)m_')
        return '{ V128 m_=c->v[%d]; V128 r_; r_.d[1]=0; for(int i_=0;i_<%d;i_++) r_.%s[i_]=%s; c->v[%d].d[%d]=r_.d[0]; }' % (
            m >> 1, 8 // es, UT[es], e, d >> 1, d & 1)
    if q and (d | m) & 1: return None
    if op in (0, 1):                                          # vshr / vsra
        f = UT[es] if U else ST[es]
        e = 'm_.%s[i_]>>%d' % (f, min(sh, bitsz - 1)) if (sh < bitsz or not U) else '0'
        if op == 1: e = 'r_.%s[i_]+(%s)' % (f, e)
        return '{ %s %s for(int i_=0;i_<%d;i_++) r_.%s[i_]=(%s)(%s); %s }' % (
            load('m_', m, q), load('r_', d, q), lanes(q, es), f, CT[es], e, store('r_', d, q))
    if op == 5 and not U:                                     # vshl #imm
        left = imm6 & (bitsz - 1) if not L else imm6
        T = UT[es]
        return '{ %s V128 r_; r_.d[1]=0; for(int i_=0;i_<%d;i_++) r_.%s[i_]=(%s)(m_.%s[i_]<<%d); %s }' % (
            load('m_', m, q), lanes(q, es), T, CT[es], T, left, store('r_', d, q))
    if op in (14, 15) and es == 4:                            # vcvt fixed <-> float
        fb = 64 - imm6
        if op == 14:
            return '{ %s V128 r_; r_.d[1]=0; for(int i_=0;i_<%d;i_++) r_.f[i_]=(f32)(%s)m_.s[i_]/%d.0f; %s }' % (
                load('m_', m, q), lanes(q, 4), 'u32' if U else 'i32', 1 << fb, store('r_', d, q))
        return '{ %s V128 r_; r_.d[1]=0; for(int i_=0;i_<%d;i_++) r_.s[i_]=(u32)%s((f64)m_.f[i_]*%d.0); %s }' % (
            load('m_', m, q), lanes(q, 4), 'a32_f2u' if U else 'a32_f2s', 1 << fb, store('r_', d, q))
    return None


def dp(g, w):
    if not (w >> 23) & 1: return three_same(w)
    if (w >> 4) & 1:
        if bits(w, 21, 19) == 0 and not (w >> 7) & 1: return mod_imm(w)
        return shift_imm(w)
    if bits(w, 21, 20) != 3:
        return scalar(w) if (w >> 6) & 1 else diff(w)
    if not (w >> 24) & 1: return ext(w)
    if not (w >> 11) & 1: return two_misc(w)
    if bits(w, 11, 8) == 12: return dup_scalar(w)
    if bits(w, 11, 10) == 2: return vtbl(w)
    return None


def vtbl(w):
    """vtbl / vtbx: each byte of Dm picks a byte from the table Dn..Dn+len; out of range gives 0 (vtbl) or keeps Dd (vtbx)"""
    ln = bits(w, 9, 8) + 1; x = (w >> 6) & 1
    d = dreg((w >> 22) & 1, bits(w, 15, 12)); n = dreg((w >> 7) & 1, bits(w, 19, 16)); m = dreg((w >> 5) & 1, w & 15)
    if n + ln > 32: return None
    tab = ' '.join('t_[%d]=c->v[%d].d[%d];' % (i, (n + i) >> 1, (n + i) & 1) for i in range(ln))
    return ('{ u64 t_[4]; %s u8* tb_=(u8*)t_; V128 m_; m_.d[0]=c->v[%d].d[%d]; V128 r_; r_.d[0]=c->v[%d].d[%d]; '
            'for(int i_=0;i_<8;i_++){ u8 k_=m_.b[i_]; r_.b[i_]= k_<%d? tb_[k_] : %s; } c->v[%d].d[%d]=r_.d[0]; }' % (
                tab, m >> 1, m & 1, d >> 1, d & 1, 8 * ln, 'r_.b[i_]' if x else '0', d >> 1, d & 1))


def emit(g, w):
    if w >> 25 == 0x79: return dp(g, w)
    if w >> 24 == 0xF4 and not (w >> 20) & 1: return ldst(g, w)
    return None
