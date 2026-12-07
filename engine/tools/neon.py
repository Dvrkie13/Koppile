# Copyright (c) 2026 Koppile contributors (MIT).
"""NEON (Advanced SIMD, A32 encodings) -> C for runtime/a32neon.h.

Element-wise operations are emitted as small loops over V128 locals (copied in, worked on, written back), so
overlapping registers behave as on hardware. Float lanes use the standard FPSCR value (flush-to-zero, default NaN,
round to nearest), as the architecture requires for NEON.
"""
from a32 import Insn, Unsupported, bits, bit, hx, sext


def vdecl(name, reg, q):
    return f'V128 {name} = VLD(c, {reg}, {q});'


class Neon:
    def __init__(self, lifter):
        self.L = lifter

    # ------------------------------------------------------------------ entry
    def lift(self, w, pc):
        if bits(w, 24, 8) == 0xF4:
            return self.ldst(w, pc)
        if not bit(w, 23):
            return self.three_same(w)
        if bit(w, 4):
            if not bit(w, 7) and bits(w, 19, 3) == 0:
                return self.modimm(w)
            return self.shift(w)
        if bits(w, 20, 2) != 3:
            if not bit(w, 6):
                return self.three_diff(w)
            return self.scalar(w)
        if not bit(w, 24):
            return self.vext(w)
        if not bit(w, 11):
            return self.misc(w)
        if bits(w, 10, 2) == 2:
            return self.vtbl(w)
        if bits(w, 8, 4) == 12 and not bit(w, 4):
            return self.vdup_scalar(w)
        raise Unsupported(f'neon {w:08x}')

    # ------------------------------------------------------------------ helpers
    @staticmethod
    def regs(w):
        d = (bit(w, 22) << 4) | bits(w, 12, 4)
        n = (bit(w, 7) << 4) | bits(w, 16, 4)
        m = (bit(w, 5) << 4) | bits(w, 0, 4)
        return d, n, m

    @staticmethod
    def check_q(q, *rs):
        if q and any(r & 1 for r in rs):
            raise Unsupported('neon q register odd')

    @staticmethod
    def lanes(q, e):
        return (128 if q else 64) // e

    def lanewise(self, d, n, m, q, e, expr, cls, qc=False, flt=False):
        """r[i] = expr over lanes of size e. Names in expr: ua ub ud (unsigned), sa sb sd (signed), fa fb fd (f32 bits)."""
        L = self.lanes(q, e)
        decl = [vdecl('n_', n, q) if n is not None else 'V128 n_ = {{0}};', vdecl('m_', m, q), vdecl('d_', d, q),
                'V128 r_;', 'int qc_ = 0;']
        if flt:
            body = f'uint32_t fa = n_.u32[i], fb = m_.u32[i], fd = d_.u32[i]; r_.u32[i] = {expr};'
        else:
            body = (f'uint64_t ua = n_.u{e}[i], ub = m_.u{e}[i], ud = d_.u{e}[i]; '
                    f'int64_t sa = n_.s{e}[i], sb = m_.s{e}[i], sd = d_.s{e}[i]; '
                    f'(void)ua; (void)ub; (void)ud; (void)sa; (void)sb; (void)sd; r_.u{e}[i] = (uint{e}_t)({expr});')
        code = ('{ ' + ' '.join(decl) + f' for (int i = 0; i < {L}; i++) {{ {body} }}' +
                (' if (qc_) QC_SET(c);' if qc else ' (void)qc_;') + f' VST(c, {d}, {q}, r_); }}')
        return Insn('op', code, cls=cls)

    # ------------------------------------------------------------------ three registers of the same length
    def three_same(self, w):
        U = bit(w, 24)
        size = bits(w, 20, 2)
        A, B = bits(w, 8, 4), bit(w, 4)
        q = bit(w, 6)
        d, n, m = self.regs(w)
        self.check_q(q, d, n, m)
        e = 8 << size
        S = 0 if U else 1
        X, Y = ('sa', 'sb') if S else ('ua', 'ub')
        if A == 1 and B == 1:              # logical
            op = (U << 2) | size
            exprs = {0: 'n & m', 1: 'n & ~m', 2: 'n | m', 3: 'n | ~m', 4: 'n ^ m', 5: '(dd & n) | (~dd & m)',
                     6: '(n & m) | (dd & ~m)', 7: '(dd & m) | (n & ~m)'}
            ex = exprs[op]
            out = []
            for k in range(2 if q else 1):
                out.append(f'{{ uint64_t n = c->d[{n + k}], m = c->d[{m + k}], dd = c->d[{d + k}]; (void)dd; r{k}_ = {ex}; }}')
            st = ' '.join(f'c->d[{d + k}] = r{k}_;' for k in range(2 if q else 1))
            return Insn('op', '{ uint64_t r0_, r1_; (void)r1_; ' + ' '.join(out) + ' ' + st + ' }', cls='neon_logic')
        if A in (12, 13, 14, 15) or (A == 13):
            return self.three_same_float(w, U, size, A, B, q, d, n, m)
        if A == 12:
            raise Unsupported('neon sha')
        if e == 64 and A not in (0, 2, 4, 5, 8):
            raise Unsupported('neon 64-bit lanes')
        tbl = {
            (0, 0): (f'(uint64_t)(((i128){X} + {Y}) >> 1)', 'neon_hadd', False),
            (0, 1): (f'nsat((i128){X} + {Y}, {e}, {S}, &qc_)', 'neon_qadd', True),
            (1, 0): (f'(uint64_t)(((i128){X} + {Y} + 1) >> 1)', 'neon_hadd', False),
            (2, 0): (f'(uint64_t)(((i128){X} - {Y}) >> 1)', 'neon_hadd', False),
            (2, 1): (f'nsat((i128){X} - {Y}, {e}, {S}, &qc_)', 'neon_qadd', True),
            (3, 0): (f'({X} > {Y}) ? ~0ull : 0', 'neon_cmp', False),
            (3, 1): (f'({X} >= {Y}) ? ~0ull : 0', 'neon_cmp', False),
            (4, 0): (f'nshl(ub, (int8_t)ua, {e}, {S}, 0, 0, &qc_)', 'neon_shl', False),
            (4, 1): (f'nshl(ub, (int8_t)ua, {e}, {S}, 0, 1, &qc_)', 'neon_shl', True),
            (5, 0): (f'nshl(ub, (int8_t)ua, {e}, {S}, 1, 0, &qc_)', 'neon_shl', False),
            (5, 1): (f'nshl(ub, (int8_t)ua, {e}, {S}, 1, 1, &qc_)', 'neon_shl', True),
            (6, 0): (f'({X} > {Y}) ? {X} : {Y}', 'neon_minmax', False),
            (6, 1): (f'({X} < {Y}) ? {X} : {Y}', 'neon_minmax', False),
            (7, 0): (f'(uint64_t)({X} > {Y} ? (i128){X} - {Y} : (i128){Y} - {X})', 'neon_abd', False),
            (7, 1): (f'ud + (uint64_t)({X} > {Y} ? (i128){X} - {Y} : (i128){Y} - {X})', 'neon_abd', False),
            (8, 0): ('ua - ub' if U else 'ua + ub', 'neon_add', False),
            (8, 1): ('(ua == ub) ? ~0ull : 0' if U else '(ua & ub) ? ~0ull : 0', 'neon_cmp', False),
            (9, 0): ('ud - ua * ub' if U else 'ud + ua * ub', 'neon_mul', False),
        }
        if (A, B) == (9, 1):
            if U:
                if size != 0:
                    raise Unsupported('vmul.p size')
                return self.lanewise(d, n, m, q, e, 'pmul(ua, ub, 8)', 'neon_mul')
            return self.lanewise(d, n, m, q, e, 'ua * ub', 'neon_mul')
        if A == 10 or (A == 11 and B == 1):   # VPMAX / VPMIN / VPADD
            if q:
                raise Unsupported('pairwise q')
            if A == 11:
                if U:
                    raise Unsupported('vpadd u')
                f = 'a + b'
            else:
                f = ('a > b ? a : b') if B == 0 else ('a < b ? a : b')
            return self.pairwise(d, n, m, e, f, S, 'neon_pair')
        if A == 11 and B == 0:              # VQDMULH / VQRDMULH
            if e not in (16, 32):
                raise Unsupported('vqdmulh size')
            return self.lanewise(d, n, m, q, e, f'nqdmulh(ua, ub, {e}, {U}, &qc_)', 'neon_qdmulh', qc=True)
        if (A, B) not in tbl:
            raise Unsupported(f'neon three same A={A} B={B} U={U}')
        expr, cls, qc = tbl[(A, B)]
        return self.lanewise(d, n, m, q, e, expr, cls, qc=qc)

    def pairwise(self, d, n, m, e, f, S, cls, flt=False):
        L = 64 // e
        T = f'{"s" if S else "u"}{e}' if not flt else 'u32'
        out = [vdecl('n_', n, 0), vdecl('m_', m, 0), 'V128 r_;']
        typ = 'int64_t' if S and not flt else 'uint64_t'
        for half, src in ((0, 'n_'), (1, 'm_')):
            out.append(f'for (int i = 0; i < {L // 2}; i++) {{ {typ} a = {src}.{T}[2 * i], b = {src}.{T}[2 * i + 1]; '
                       f'r_.{T}[{half * (L // 2)} + i] = ({"uint32_t" if flt else typ})({f}); }}')
        out.append(f'VST(c, {d}, 0, r_);')
        return Insn('op', '{ ' + ' '.join(out) + ' }', cls=cls)

    def three_same_float(self, w, U, size, A, B, q, d, n, m):
        if size & 1:
            raise Unsupported('neon f16')
        hi = size >> 1
        STD = 'FP_STD'
        if A == 12:
            if B == 1 and not U:
                a = 's_neg(fa)' if hi else 'fa'
                return self.lanewise(d, n, m, q, 32, f's_fma(fd, {a}, fb, {STD})', 'neon_fma', flt=True)
            raise Unsupported('neon sha / A=12')
        key = (A, B, U, hi)
        if key == (13, 1, 0, 0) or key == (13, 1, 0, 1):
            p = f's_mul(fa, fb, {STD})'
            if hi:
                p = f's_neg({p})'
            return self.lanewise(d, n, m, q, 32, f's_add(fd, {p}, {STD})', 'neon_fmla', flt=True)
        if (A, B, U) == (13, 0, 1) and not hi:      # VPADD.F32
            if q:
                raise Unsupported('vpadd.f q')
            return self.pairwise(d, n, m, 32, f's_add((uint32_t)a, (uint32_t)b, {STD})', 0, 'neon_fpair', flt=True)
        if (A, B, U, hi) == (15, 0, 1, 0) or (A, B, U, hi) == (15, 0, 1, 1):   # VPMAX / VPMIN.F32
            if q:
                raise Unsupported('vpmax.f q')
            return self.pairwise(d, n, m, 32, f's_maxmin((uint32_t)a, (uint32_t)b, {STD}, {1 - hi}, 0)', 0, 'neon_fpair', flt=True)
        exprs = {
            (13, 0, 0, 0): f's_add(fa, fb, {STD})',
            (13, 0, 0, 1): f's_sub(fa, fb, {STD})',
            (13, 0, 1, 1): f's_abs(s_sub(fa, fb, {STD}))',
            (13, 1, 1, 0): f's_mul(fa, fb, {STD})',
            (14, 0, 0, 0): f's_cmp(fa, fb, {STD}) == 0x60000000u ? ~0u : 0u',
            (14, 0, 1, 0): f'(s_cmp(fa, fb, {STD}) & 0x20000000u) && s_cmp(fa, fb, {STD}) != 0x30000000u ? ~0u : 0u',
            (14, 0, 1, 1): f's_cmp(fa, fb, {STD}) == 0x20000000u ? ~0u : 0u',
            (14, 1, 1, 0): f'(s_cmp(s_abs(fa), s_abs(fb), {STD}) & 0x20000000u) && s_cmp(s_abs(fa), s_abs(fb), {STD}) != 0x30000000u ? ~0u : 0u',
            (14, 1, 1, 1): f's_cmp(s_abs(fa), s_abs(fb), {STD}) == 0x20000000u ? ~0u : 0u',
            (15, 0, 0, 0): f's_maxmin(fa, fb, {STD}, 1, 0)',
            (15, 0, 0, 1): f's_maxmin(fa, fb, {STD}, 0, 0)',
            (15, 1, 0, 0): 's_recps(fa, fb)',
            (15, 1, 0, 1): 's_rsqrts(fa, fb)',
            (15, 1, 1, 0): f's_maxmin(fa, fb, {STD}, 1, 1)',
            (15, 1, 1, 1): f's_maxmin(fa, fb, {STD}, 0, 1)',
        }
        if key not in exprs:
            raise Unsupported(f'neon float A={A} B={B} U={U} hi={hi}')
        return self.lanewise(d, n, m, q, 32, exprs[key], 'neon_float', flt=True)

    # ------------------------------------------------------------------ modified immediate
    def modimm(self, w):
        q = bit(w, 6)
        op = bit(w, 5)
        cmode = bits(w, 8, 4)
        imm8 = (bit(w, 24) << 7) | (bits(w, 16, 3) << 4) | bits(w, 0, 4)
        d = (bit(w, 22) << 4) | bits(w, 12, 4)
        self.check_q(q, d)
        c3 = cmode >> 1
        if c3 < 4:
            imm = (imm8 << (8 * c3)) * 0x100000001
        elif c3 < 6:
            imm = (imm8 << (8 * (c3 & 1))) * 0x0001000100010001
        elif c3 == 6:
            v = (imm8 << 8 | 0xFF) if not (cmode & 1) else (imm8 << 16 | 0xFFFF)
            imm = v * 0x100000001
        elif cmode == 14:
            if op:
                imm = 0
                for i in range(8):
                    if bit(imm8, i):
                        imm |= 0xFF << (8 * i)
            else:
                imm = imm8 * 0x0101010101010101
        else:
            if op:
                raise Unsupported('vmov imm f64')
            b6 = bit(imm8, 6)
            f = (bit(imm8, 7) << 31) | ((b6 ^ 1) << 30) | ((0x1F if b6 else 0) << 25) | (bits(imm8, 0, 6) << 19)
            imm = f * 0x100000001
        imm &= 0xFFFFFFFFFFFFFFFF
        k = f'0x{imm:x}ull'
        regs = [d, d + 1] if q else [d]
        if cmode in (14, 15) or (cmode & 1) == 0 or c3 == 6:
            # VMOV / VMVN
            if op and cmode != 14:
                k = f'~0x{imm:x}ull'
            return Insn('op', ' '.join(f'c->d[{r}] = {k};' for r in regs), cls='neon_modimm')
        # VORR / VBIC
        if op:
            return Insn('op', ' '.join(f'c->d[{r}] &= ~{k};' for r in regs), cls='neon_modimm')
        return Insn('op', ' '.join(f'c->d[{r}] |= {k};' for r in regs), cls='neon_modimm')

    # ------------------------------------------------------------------ shifts by immediate
    def shift(self, w):
        U = bit(w, 24)
        A = bits(w, 8, 4)
        L = bit(w, 7)
        q = bit(w, 6)
        imm6 = bits(w, 16, 6)
        d, _, m = self.regs(w)
        lim = (L << 6) | imm6
        if L:
            e = 64
        elif imm6 & 0x20:
            e = 32
        elif imm6 & 0x10:
            e = 16
        elif imm6 & 0x08:
            e = 8
        else:
            raise Unsupported('neon shift size')
        rsh = 2 * e - lim if not L else 64 - imm6   # right shift amount
        lsh = lim - e if not L else imm6            # left shift amount
        S = 0 if U else 1
        X = 'sa' if S else 'ua'
        if A <= 3:                                   # VSHR / VSRA / VRSHR / VRSRA
            self.check_q(q, d, m)
            rnd = A & 2
            acc = A & 1
            r = f'(uint64_t)(((i128){X.replace("a", "b")} + {"((i128)1 << (" + str(rsh) + " - 1))" if rnd else "0"}) >> {rsh})'
            expr = f'ud + {r}' if acc else r
            return self.lanewise(d, None, m, q, e, expr, 'neon_shr')
        if A == 4 and U:                             # VSRI
            self.check_q(q, d, m)
            mask = ((1 << e) - 1) >> rsh if rsh < e else 0
            return self.lanewise(d, None, m, q, e,
                                 f'(ud & ~0x{mask:x}ull) | ((ub >> {rsh if rsh < e else 0}) & 0x{mask:x}ull)', 'neon_sri')
        if A == 5:                                   # VSHL / VSLI
            self.check_q(q, d, m)
            if U:
                mask = (((1 << e) - 1) << lsh) & ((1 << e) - 1)
                return self.lanewise(d, None, m, q, e, f'(ud & ~0x{mask:x}ull) | ((ub << {lsh}) & 0x{mask:x}ull)', 'neon_sli')
            return self.lanewise(d, None, m, q, e, f'ub << {lsh}', 'neon_shl')
        if A in (6, 7):                              # VQSHLU (A=6, U=1) / VQSHL imm (A=7)
            self.check_q(q, d, m)
            if A == 6:
                if not U:
                    raise Unsupported('vqshlu U=0')
                return self.lanewise(d, None, m, q, e, f'nsat((i128)sb * ((i128)1 << {lsh}), {e}, 0, &qc_)', 'neon_qshl', qc=True)
            src = 'sb' if S else 'ub'
            return self.lanewise(d, None, m, q, e, f'nsat((i128){src} * ((i128)1 << {lsh}), {e}, {S}, &qc_)', 'neon_qshl', qc=True)
        if A in (8, 9):                              # narrowing shifts
            if L:
                raise Unsupported('narrow L')
            self.check_q(1, m)
            rnd = q
            e2 = e                                   # result element size; source is 2e
            rs = rsh
            src_e = 2 * e2
            if A == 8 and not U:                     # VSHRN / VRSHRN
                sat, out_s, in_s = False, 0, 0
            elif A == 8:                             # VQSHRUN / VQRSHRUN: signed in, unsigned out
                sat, out_s, in_s = True, 0, 1
            else:                                    # VQSHRN / VQRSHRN
                sat, out_s, in_s = True, S, S
            Lr = 64 // e2
            sv = f'm_.s{src_e}[i]' if in_s else f'm_.u{src_e}[i]'
            v = f'(((i128){sv} + {"((i128)1 << (" + str(rs) + " - 1))" if rnd else "0"}) >> {rs})'
            res = f'nsat({v}, {e2}, {out_s}, &qc_)' if sat else f'(uint64_t){v}'
            code = (f'{{ {vdecl("m_", m, 1)} V128 r_ = {{{{0}}}}; int qc_ = 0; for (int i = 0; i < {Lr}; i++) '
                    f'r_.u{e2}[i] = (uint{e2}_t){res};' + (' if (qc_) QC_SET(c);' if sat else ' (void)qc_;') +
                    f' c->d[{d}] = r_.d[0]; }}')
            return Insn('op', code, cls='neon_narrow')
        if A == 10:                                  # VSHLL / VMOVL
            if q or L:
                raise Unsupported('vshll form')
            self.check_q(1, d)
            src_e = e
            Lr = 64 // src_e
            sv = f'm_.s{src_e}[i]' if S else f'm_.u{src_e}[i]'
            code = (f'{{ {vdecl("m_", m, 0)} V128 r_; for (int i = 0; i < {Lr}; i++) '
                    f'r_.u{2 * src_e}[i] = (uint{2 * src_e}_t)((uint64_t)(int64_t){sv} << {lsh}); VST(c, {d}, 1, r_); }}')
            if not S:
                code = code.replace('(uint64_t)(int64_t)', '(uint64_t)')
            return Insn('op', code, cls='neon_widen')
        if A in (14, 15):                            # VCVT fixed point
            if L or e != 32 or not (imm6 & 0x20):
                raise Unsupported('vcvt fixed form')
            self.check_q(q, d, m)
            fbits = 64 - imm6
            if A == 14:
                expr = f'fixed_to_s(fb, FP_STD, {fbits}, 32, {S})'
            else:
                expr = f's_to_fixed(fb, FP_STD, {fbits}, 32, {S}, 3)'
            return self.lanewise(d, None, m, q, 32, expr, 'neon_cvt', flt=True)
        raise Unsupported(f'neon shift A={A} U={U}')

    # ------------------------------------------------------------------ three registers of different lengths
    def three_diff(self, w):
        U = bit(w, 24)
        size = bits(w, 20, 2)
        A = bits(w, 8, 4)
        d, n, m = self.regs(w)
        e = 8 << size
        E = 2 * e
        S = 0 if U else 1
        T = f'{"s" if S else "u"}{e}'
        L = 64 // e
        cast = '(int64_t)' if S else '(uint64_t)'
        if A in (0, 1, 2, 3):                        # VADDL / VADDW / VSUBL / VSUBW
            self.check_q(1, d)
            if A & 1:
                self.check_q(1, n)
                a = f'n_.{"s" if S else "u"}{E}[i]'
                nq = 1
            else:
                a = f'{cast}n_.{T}[i]'
                nq = 0
            op = '-' if A & 2 else '+'
            code = (f'{{ {vdecl("n_", n, nq)} {vdecl("m_", m, 0)} V128 r_; for (int i = 0; i < {L}; i++) '
                    f'r_.u{E}[i] = (uint{E}_t)((uint64_t){a} {op} (uint64_t){cast}m_.{T}[i]); VST(c, {d}, 1, r_); }}')
            return Insn('op', code, cls='neon_long')
        if A in (4, 6):                              # VADDHN / VRADDHN / VSUBHN / VRSUBHN
            self.check_q(1, n, m)
            op = '+' if A == 4 else '-'
            rnd = f' + 0x{1 << (e - 1):x}ull' if U else ''
            code = (f'{{ {vdecl("n_", n, 1)} {vdecl("m_", m, 1)} V128 r_ = {{{{0}}}}; for (int i = 0; i < {L}; i++) '
                    f'r_.u{e}[i] = (uint{e}_t)(((uint64_t)n_.u{E}[i] {op} m_.u{E}[i]{rnd}) >> {e}); c->d[{d}] = r_.d[0]; }}')
            return Insn('op', code, cls='neon_narrow')
        if A in (5, 7):                              # VABAL / VABDL
            self.check_q(1, d)
            ab = f'(uint64_t)(a_ > b_ ? a_ - b_ : b_ - a_)'
            acc = f'd_.u{E}[i] + ' if A == 5 else ''
            code = (f'{{ {vdecl("n_", n, 0)} {vdecl("m_", m, 0)} {vdecl("d_", d, 1)} V128 r_; for (int i = 0; i < {L}; i++) '
                    f'{{ int64_t a_ = {cast}n_.{T}[i], b_ = {cast}m_.{T}[i]; r_.u{E}[i] = (uint{E}_t)({acc}{ab}); }} VST(c, {d}, 1, r_); }}')
            if not S:
                code = code.replace('int64_t a_', 'uint64_t a_').replace('a_ - b_ : b_ - a_', 'a_ - b_ : b_ - a_')
            return Insn('op', code, cls='neon_long')
        if A in (8, 10, 12):                         # VMLAL / VMLSL / VMULL
            self.check_q(1, d)
            prod = f'(uint64_t)({cast}n_.{T}[i] * {cast}m_.{T}[i])'
            if A == 8:
                ex = f'd_.u{E}[i] + {prod}'
            elif A == 10:
                ex = f'd_.u{E}[i] - {prod}'
            else:
                ex = prod
            code = (f'{{ {vdecl("n_", n, 0)} {vdecl("m_", m, 0)} {vdecl("d_", d, 1)} V128 r_; for (int i = 0; i < {L}; i++) '
                    f'r_.u{E}[i] = (uint{E}_t)({ex}); VST(c, {d}, 1, r_); }}')
            return Insn('op', code, cls='neon_mull')
        if A in (9, 11, 13) and not U:               # VQDMLAL / VQDMLSL / VQDMULL
            if e not in (16, 32):
                raise Unsupported('vqdmull size')
            self.check_q(1, d)
            p = f'nsat((i128)n_.s{e}[i] * m_.s{e}[i] * 2, {E}, 1, &qc_)'
            if A == 13:
                ex = p
            else:
                op = '+' if A == 9 else '-'
                ex = f'nsat((i128)d_.s{E}[i] {op} (int64_t){p}, {E}, 1, &qc_)'
            code = (f'{{ {vdecl("n_", n, 0)} {vdecl("m_", m, 0)} {vdecl("d_", d, 1)} V128 r_; int qc_ = 0; for (int i = 0; i < {L}; i++) '
                    f'r_.u{E}[i] = (uint{E}_t)({ex}); if (qc_) QC_SET(c); VST(c, {d}, 1, r_); }}')
            return Insn('op', code, cls='neon_qdmull')
        if A == 14 and not U:                        # VMULL.P8 / P64
            self.check_q(1, d)
            if size == 0:
                code = (f'{{ {vdecl("n_", n, 0)} {vdecl("m_", m, 0)} V128 r_; for (int i = 0; i < 8; i++) '
                        f'r_.u16[i] = (uint16_t)pmul(n_.u8[i], m_.u8[i], 8); VST(c, {d}, 1, r_); }}')
            elif size == 2:
                code = f'{{ uint64_t lo_, hi_; pmul64(c->d[{n}], c->d[{m}], &lo_, &hi_); c->d[{d}] = lo_; c->d[{d + 1}] = hi_; }}'
            else:
                raise Unsupported('vmull.p size')
            return Insn('op', code, cls='neon_mull')
        raise Unsupported(f'neon three diff A={A} U={U}')

    # ------------------------------------------------------------------ two registers and a scalar
    def scalar(self, w):
        Q = bit(w, 24)
        size = bits(w, 20, 2)
        A = bits(w, 8, 4)
        d, n, _ = self.regs(w)
        e = 8 << size
        if size == 1:
            mreg, idx = bits(w, 0, 3), (bit(w, 5) << 1) | bit(w, 3)
        elif size == 2:
            mreg, idx = bits(w, 0, 4), bit(w, 5)
        else:
            raise Unsupported('neon scalar size')
        sc = f'(uint32_t)(c->d[{mreg}] >> {e * idx})' if e == 32 else f'(uint16_t)(c->d[{mreg}] >> {e * idx})'
        F = bit(w, 8)
        if A in (0, 1, 4, 5, 8, 9):                  # VMLA / VMLS / VMUL by scalar (int or float)
            self.check_q(Q, d, n)
            L = self.lanes(Q, e)
            if F:
                if e != 32:
                    raise Unsupported('scalar f16')
                p = f's_mul(n_.u32[i], s_, FP_STD)'
                ex = {0: f's_add(d_.u32[i], {p}, FP_STD)', 4: f's_add(d_.u32[i], s_neg({p}), FP_STD)', 8: p}[A & 0b1100]
            else:
                p = f'n_.u{e}[i] * s_'
                ex = {0: f'd_.u{e}[i] + {p}', 4: f'd_.u{e}[i] - {p}', 8: p}[A & 0b1100]
            code = (f'{{ uint32_t s_ = {sc}; {vdecl("n_", n, Q)} {vdecl("d_", d, Q)} V128 r_; '
                    f'for (int i = 0; i < {L}; i++) r_.u{e}[i] = (uint{e}_t)({ex}); VST(c, {d}, {Q}, r_); }}')
            return Insn('op', code, cls='neon_scalar')
        if A in (2, 6, 10):                          # VMLAL / VMLSL / VMULL by scalar
            self.check_q(1, d)
            S = 0 if Q else 1
            T = f'{"s" if S else "u"}{e}'
            cast = '(int64_t)' if S else '(uint64_t)'
            sv = f'{cast}({"int" if S else "uint"}{e}_t){sc}'
            p = f'(uint64_t)({cast}n_.{T}[i] * {sv})'
            E = 2 * e
            ex = {2: f'd_.u{E}[i] + {p}', 6: f'd_.u{E}[i] - {p}', 10: p}[A]
            code = (f'{{ {vdecl("n_", n, 0)} {vdecl("d_", d, 1)} V128 r_; for (int i = 0; i < {64 // e}; i++) '
                    f'r_.u{E}[i] = (uint{E}_t)({ex}); VST(c, {d}, 1, r_); }}')
            return Insn('op', code, cls='neon_scalar')
        if A in (3, 7, 11) and not Q:                # VQDMLAL / VQDMLSL / VQDMULL by scalar
            self.check_q(1, d)
            E = 2 * e
            p = f'nsat((i128)n_.s{e}[i] * (int{e}_t){sc} * 2, {E}, 1, &qc_)'
            ex = p if A == 11 else f'nsat((i128)d_.s{E}[i] {"+" if A == 3 else "-"} (int64_t){p}, {E}, 1, &qc_)'
            code = (f'{{ {vdecl("n_", n, 0)} {vdecl("d_", d, 1)} V128 r_; int qc_ = 0; for (int i = 0; i < {64 // e}; i++) '
                    f'r_.u{E}[i] = (uint{E}_t)({ex}); if (qc_) QC_SET(c); VST(c, {d}, 1, r_); }}')
            return Insn('op', code, cls='neon_scalar')
        if A in (12, 13):                            # VQDMULH / VQRDMULH by scalar
            self.check_q(Q, d, n)
            code = (f'{{ uint64_t s_ = {sc}; {vdecl("n_", n, Q)} V128 r_; int qc_ = 0; for (int i = 0; i < {self.lanes(Q, e)}; i++) '
                    f'r_.u{e}[i] = (uint{e}_t)nqdmulh(n_.u{e}[i], s_, {e}, {A & 1}, &qc_); if (qc_) QC_SET(c); VST(c, {d}, {Q}, r_); }}')
            return Insn('op', code, cls='neon_scalar')
        raise Unsupported(f'neon scalar A={A}')

    # ------------------------------------------------------------------ VEXT, VTBL, VDUP
    def vext(self, w):
        q = bit(w, 6)
        d, n, m = self.regs(w)
        self.check_q(q, d, n, m)
        imm4 = bits(w, 8, 4)
        if not q and imm4 > 7:
            raise Unsupported('vext imm')
        nb = 16 if q else 8
        code = (f'{{ uint8_t t_[32]; memcpy(t_, &c->d[{n}], {nb}); memcpy(t_ + {nb}, &c->d[{m}], {nb}); '
                f'memcpy(&c->d[{d}], t_ + {imm4}, {nb}); }}')
        return Insn('op', code, cls='neon_ext')

    def vtbl(self, w):
        d, n, m = self.regs(w)
        ln = bits(w, 8, 2) + 1
        X = bit(w, 6)
        if n + ln > 32:
            raise Unsupported('vtbl range')
        code = (f'{{ uint8_t t_[32]; memcpy(t_, &c->d[{n}], {8 * ln}); uint64_t idx_ = c->d[{m}], old_ = c->d[{d}], r_ = 0; '
                f'for (int i = 0; i < 8; i++) {{ uint32_t k_ = (idx_ >> (8 * i)) & 0xFF; uint64_t b_ = k_ < {8 * ln} ? t_[k_] : '
                f'{"(old_ >> (8 * i)) & 0xFF" if X else "0"}; r_ |= b_ << (8 * i); }} c->d[{d}] = r_; }}')
        return Insn('op', code, cls='neon_tbl')

    def vdup_scalar(self, w):
        q = bit(w, 6)
        d, _, m = self.regs(w)
        self.check_q(q, d)
        imm4 = bits(w, 16, 4)
        if imm4 & 1:
            e, idx = 8, imm4 >> 1
            rep = '0x0101010101010101ull'
        elif imm4 & 2:
            e, idx = 16, imm4 >> 2
            rep = '0x0001000100010001ull'
        elif imm4 & 4:
            e, idx = 32, imm4 >> 3
            rep = '0x100000001ull'
        else:
            raise Unsupported('vdup scalar size')
        code = f'{{ uint64_t v_ = ((c->d[{m}] >> {e * idx}) & 0x{(1 << e) - 1:x}ull) * {rep}; c->d[{d}] = v_;' + \
               (f' c->d[{d + 1}] = v_;' if q else '') + ' }'
        return Insn('op', code, cls='neon_dup')

    # ------------------------------------------------------------------ two registers, miscellaneous
    def misc(self, w):
        size = bits(w, 18, 2)
        A = bits(w, 16, 2)
        B = bits(w, 7, 4)
        q = bit(w, 6)
        d, _, m = self.regs(w)
        e = 8 << size
        if A == 0:
            self.check_q(q, d, m)
            if B in (0, 1, 2):                       # VREV64 / VREV32 / VREV16
                grp = {0: 64, 1: 32, 2: 16}[B]
                if e >= grp:
                    raise Unsupported('vrev size')
                per = grp // e
                return self.lanewise(d, None, m, q, e, f'm_.u{e}[(i / {per}) * {per} + ({per} - 1 - i % {per})]', 'neon_rev')
            if B in (4, 5, 12, 13):                  # VPADDL / VPADAL
                if e == 64:
                    raise Unsupported('vpaddl 64')
                U = B & 1
                E = 2 * e
                T = f'{"u" if U else "s"}{e}'
                Lr = self.lanes(q, E)
                acc = f'd_.u{E}[i] + ' if B >= 12 else ''
                code = (f'{{ {vdecl("m_", m, q)} {vdecl("d_", d, q)} V128 r_; for (int i = 0; i < {Lr}; i++) '
                        f'r_.u{E}[i] = (uint{E}_t)({acc}(uint64_t)((int64_t)m_.{T}[2 * i] + (int64_t)m_.{T}[2 * i + 1])); '
                        f'VST(c, {d}, {q}, r_); }}')
                return Insn('op', code, cls='neon_paddl')
            if B == 8:
                return self.lanewise(d, None, m, q, e, f'ncls(ub, {e})', 'neon_cls')
            if B == 9:
                return self.lanewise(d, None, m, q, e, f'nclz(ub, {e})', 'neon_cls')
            if B == 10:
                if size:
                    raise Unsupported('vcnt size')
                return self.lanewise(d, None, m, q, 8, '__builtin_popcount((unsigned)ub)', 'neon_cls')
            if B == 11:
                if size:
                    raise Unsupported('vmvn size')
                return self.lanewise(d, None, m, q, 64 if True else 8, '~ub', 'neon_logic')
            if B in (14, 15):                        # VQABS / VQNEG
                ex = f'nsat({"sb < 0 ? -(i128)sb : (i128)sb" if B == 14 else "-(i128)sb"}, {e}, 1, &qc_)'
                return self.lanewise(d, None, m, q, e, ex, 'neon_qabs', qc=True)
            raise Unsupported(f'neon misc A=0 B={B}')
        if A == 1:
            self.check_q(q, d, m)
            F = bit(w, 10)
            op = B & 7
            if F:
                if e != 32:
                    raise Unsupported('neon misc float size')
                fexprs = {
                    0: 's_cmp(fb, 0, FP_STD) == 0x20000000u ? ~0u : 0u',
                    1: '(s_cmp(fb, 0, FP_STD) == 0x20000000u || s_cmp(fb, 0, FP_STD) == 0x60000000u) ? ~0u : 0u',
                    2: 's_cmp(fb, 0, FP_STD) == 0x60000000u ? ~0u : 0u',
                    3: '(s_cmp(fb, 0, FP_STD) == 0x80000000u || s_cmp(fb, 0, FP_STD) == 0x60000000u) ? ~0u : 0u',
                    4: 's_cmp(fb, 0, FP_STD) == 0x80000000u ? ~0u : 0u',
                    6: 's_abs(fb)', 7: 's_neg(fb)'}
                if op not in fexprs:
                    raise Unsupported('neon misc float op')
                return self.lanewise(d, None, m, q, 32, fexprs[op], 'neon_fmisc', flt=True)
            iex = {0: '(sb > 0) ? ~0ull : 0', 1: '(sb >= 0) ? ~0ull : 0', 2: '(sb == 0) ? ~0ull : 0',
                   3: '(sb <= 0) ? ~0ull : 0', 4: '(sb < 0) ? ~0ull : 0', 6: '(uint64_t)(sb < 0 ? -sb : sb)', 7: '(uint64_t)(-sb)'}
            if op not in iex or e == 64:
                raise Unsupported('neon misc int op')
            return self.lanewise(d, None, m, q, e, iex[op], 'neon_imisc')
        if A == 2:
            if B == 0:                               # VSWP
                self.check_q(q, d, m)
                k = 2 if q else 1
                code = ' '.join(f'{{ uint64_t t_ = c->d[{d + i}]; c->d[{d + i}] = c->d[{m + i}]; c->d[{m + i}] = t_; }}' for i in range(k))
                return Insn('op', code, cls='neon_perm')
            if B in (1, 2, 3):                       # VTRN / VUZP / VZIP
                self.check_q(q, d, m)
                if d == m:
                    raise Unsupported('vtrn/vuzp/vzip d == m')
                if e == 64 or (B != 1 and not q and e == 32):
                    raise Unsupported('vtrn/vuzp/vzip size')
                L = self.lanes(q, e)
                pre = f'{vdecl("a_", d, q)} {vdecl("b_", m, q)} V128 x_ = a_, y_ = b_;'
                if B == 1:
                    body = (f'for (int i = 0; i < {L}; i += 2) {{ x_.u{e}[i + 1] = b_.u{e}[i]; y_.u{e}[i] = a_.u{e}[i + 1]; }}')
                elif B == 2:
                    body = (f'for (int i = 0; i < {L}; i++) {{ uint64_t v_ = i < {L // 2} ? a_.u{e}[2 * i] : b_.u{e}[2 * (i - {L // 2})]; '
                            f'uint64_t u_ = i < {L // 2} ? a_.u{e}[2 * i + 1] : b_.u{e}[2 * (i - {L // 2}) + 1]; '
                            f'x_.u{e}[i] = (uint{e}_t)v_; y_.u{e}[i] = (uint{e}_t)u_; }}')
                else:
                    body = (f'for (int i = 0; i < {L}; i++) {{ uint64_t v_ = (i & 1) ? b_.u{e}[i / 2] : a_.u{e}[i / 2]; '
                            f'uint64_t u_ = (i & 1) ? b_.u{e}[{L // 2} + i / 2] : a_.u{e}[{L // 2} + i / 2]; '
                            f'x_.u{e}[i] = (uint{e}_t)v_; y_.u{e}[i] = (uint{e}_t)u_; }}')
                code = f'{{ {pre} {body} VST(c, {d}, {q}, x_); VST(c, {m}, {q}, y_); }}'
                return Insn('op', code, cls='neon_perm')
            if B in (4, 5):                          # VMOVN / VQMOVUN / VQMOVN
                self.check_q(1, m)
                if e == 64:
                    raise Unsupported('vmovn size')
                E = 2 * e
                if B == 4 and not q:
                    ex = f'm_.u{E}[i]'
                    qc = False
                elif B == 4:
                    ex = f'nsat(m_.s{E}[i], {e}, 0, &qc_)'
                    qc = True
                else:
                    ex = f'nsat(m_.u{E}[i], {e}, 0, &qc_)' if q else f'nsat(m_.s{E}[i], {e}, 1, &qc_)'
                    qc = True
                code = (f'{{ {vdecl("m_", m, 1)} V128 r_ = {{{{0}}}}; int qc_ = 0; for (int i = 0; i < {64 // e}; i++) '
                        f'r_.u{e}[i] = (uint{e}_t)({ex});' + (' if (qc_) QC_SET(c);' if qc else ' (void)qc_;') +
                        f' c->d[{d}] = r_.d[0]; }}')
                return Insn('op', code, cls='neon_narrow')
            if B == 6 and not q and e < 64:          # VSHLL (shift = size)
                self.check_q(1, d)
                E = 2 * e
                code = (f'{{ {vdecl("m_", m, 0)} V128 r_; for (int i = 0; i < {64 // e}; i++) '
                        f'r_.u{E}[i] = (uint{E}_t)((uint64_t)m_.u{e}[i] << {e}); VST(c, {d}, 1, r_); }}')
                return Insn('op', code, cls='neon_widen')
            if B in (12, 14) and not q and size == 1:   # VCVT f32 <-> f16
                if B == 12:
                    self.check_q(1, m)
                    code = (f'{{ {vdecl("m_", m, 1)} V128 r_ = {{{{0}}}}; for (int i = 0; i < 4; i++) '
                            f'r_.u16[i] = s_to_h(m_.u32[i], (FP_STD & ~FP_FZ) | (c->fpscr & FP_AHP)); c->d[{d}] = r_.d[0]; }}')
                else:
                    self.check_q(1, d)
                    code = (f'{{ {vdecl("m_", m, 0)} V128 r_; for (int i = 0; i < 4; i++) '
                            f'r_.u32[i] = h_to_s(m_.u16[i], (FP_STD & ~FP_FZ) | (c->fpscr & FP_AHP)); VST(c, {d}, 1, r_); }}')
                return Insn('op', code, cls='neon_cvt')
            if B in (8, 9, 10, 11, 13, 15) and size == 2:   # VRINT{N,X,A,Z,M,P}
                self.check_q(q, d, m)
                rm = {8: 0, 9: 5, 10: 4, 11: 3, 13: 2, 15: 1}[B]
                return self.lanewise(d, None, m, q, 32, f's_rint(fb, FP_STD, {rm})', 'neon_rint', flt=True)
            raise Unsupported(f'neon misc A=2 B={B}')
        # A == 3
        self.check_q(q, d, m)
        if B in (8, 9, 10, 11):                      # VRECPE / VRSQRTE (u32 / f32)
            if e != 32:
                raise Unsupported('vrecpe size')
            F = bit(w, 8)
            fn = ('s_rsqrte' if B & 1 else 's_recpe') if F else ('u_rsqrte' if B & 1 else 'u_recpe')
            return self.lanewise(d, None, m, q, 32, f'{fn}(fb)', 'neon_recpe', flt=True)
        if B in (12, 13, 14, 15):                    # VCVT between f32 and s32/u32
            if e != 32:
                raise Unsupported('vcvt size')
            op = bits(w, 7, 2)
            ex = {0: 'i_to_s(fb, FP_STD, 1)', 1: 'i_to_s(fb, FP_STD, 0)',
                  2: 's_to_i(fb, FP_STD, 3, 1)', 3: 's_to_i(fb, FP_STD, 3, 0)'}[op]
            return self.lanewise(d, None, m, q, 32, ex, 'neon_cvt', flt=True)
        if B in (0, 1, 2, 3, 4, 5, 6, 7):            # VCVTA/N/P/M
            if e != 32:
                raise Unsupported('vcvta size')
            rmf = bits(w, 8, 2)
            rm = {0: 4, 1: 0, 2: 1, 3: 2}[rmf]
            ex = f's_to_i(fb, FP_STD, {rm}, {1 - bit(w, 7)})'
            return self.lanewise(d, None, m, q, 32, ex, 'neon_cvt', flt=True)
        raise Unsupported(f'neon misc A=3 B={B}')

    # ------------------------------------------------------------------ loads and stores
    def ldst(self, w, pc):
        A = bit(w, 23)
        L = bit(w, 21)
        rn, rm = bits(w, 16, 4), bits(w, 0, 4)
        d = (bit(w, 22) << 4) | bits(w, 12, 4)
        if rn == 15 or bit(w, 20):
            raise Unsupported('neon ldst pc / not a load-store')
        if not A:
            return self.ldst_multi(w, L, rn, rm, d)
        if bits(w, 10, 2) == 3:
            return self.ldst_all(w, L, rn, rm, d)
        return self.ldst_lane(w, L, rn, rm, d)

    def wb(self, rn, rm, total):
        if rm == 15:
            return ''
        if rm == 13:
            return f'c->r[{rn}] += {total}u;'
        return f'c->r[{rn}] += c->r[{rm}];'

    def ldst_multi(self, w, L, rn, rm, d):
        typ = bits(w, 8, 4)
        size = bits(w, 6, 2)
        e = 8 << size
        eb = e // 8
        tbl = {7: (1, 1, 1), 10: (1, 2, 1), 6: (1, 3, 1), 2: (1, 4, 1),
               8: (2, 1, 1), 9: (2, 1, 2), 3: (2, 2, 2), 4: (3, 1, 1), 5: (3, 1, 2), 0: (4, 1, 1), 1: (4, 1, 2)}
        if typ not in tbl:
            raise Unsupported('vld multi type')
        nst, regs, inc = tbl[typ]
        if nst > 1 and size == 3:
            raise Unsupported('vldn size 64')
        if nst == 1:
            dregs = [d + r for r in range(regs)]
        else:
            dregs = [d + r for r in range(regs)]
        top = max(dregs) + (nst - 1) * inc
        if top > 31:
            raise Unsupported('vld multi range')
        nel = 8 // eb
        out = ['uint32_t a_ = c->r[%d];' % rn]
        off = 0
        if nst == 1:
            # whole registers: 8 bytes each, element size doesn't change the bytes (little endian)
            for r in dregs:
                out.append(f'c->d[{r}] = LD64(a_ + {off}u);' if L else f'ST64(a_ + {off}u, c->d[{r}]);')
                off += 8
        else:
            for r in range(regs):
                for el in range(nel):
                    for s in range(nst):
                        reg = d + r + s * inc
                        lane = f'((uint{e}_t *)&c->d[{reg}])[{el}]'
                        if L:
                            out.append(f'{lane} = LD{e}(a_ + {off}u);')
                        else:
                            out.append(f'ST{e}(a_ + {off}u, {lane});')
                        off += eb
        out.append(self.wb(rn, rm, off))
        return Insn('op', '{ ' + ' '.join(out) + ' }', cls=f'neon_vld{nst}' if L else f'neon_vst{nst}')

    def ldst_lane(self, w, L, rn, rm, d):
        size = bits(w, 10, 2)
        nst = bits(w, 8, 2) + 1
        ia = bits(w, 4, 4)
        e = 8 << size
        eb = e // 8
        if size == 0:
            idx, inc = ia >> 1, 1
        elif size == 1:
            idx, inc = ia >> 2, 2 if (ia & 2) and nst > 1 else 1
        else:
            idx, inc = ia >> 3, 2 if (ia & 4) and nst > 1 else 1
        if d + (nst - 1) * inc > 31:
            raise Unsupported('vld lane range')
        out = [f'uint32_t a_ = c->r[{rn}];']
        for s in range(nst):
            reg = d + s * inc
            lane = f'((uint{e}_t *)&c->d[{reg}])[{idx}]'
            out.append(f'{lane} = LD{e}(a_ + {s * eb}u);' if L else f'ST{e}(a_ + {s * eb}u, {lane});')
        out.append(self.wb(rn, rm, nst * eb))
        return Insn('op', '{ ' + ' '.join(out) + ' }', cls=f'neon_vld{nst}_lane' if L else f'neon_vst{nst}_lane')

    def ldst_all(self, w, L, rn, rm, d):
        if not L:
            raise Unsupported('vst all lanes')
        nst = bits(w, 8, 2) + 1
        size = bits(w, 6, 2)
        T = bit(w, 5)
        a = bit(w, 4)
        if size == 3 or (nst == 1 and size == 0 and a) or (nst == 3 and a):
            raise Unsupported('vld all lanes size / alignment (UNDEFINED)')
        e = 8 << size
        eb = e // 8
        rep = {8: '0x0101010101010101ull', 16: '0x0001000100010001ull', 32: '0x100000001ull'}[e]
        out = [f'uint32_t a_ = c->r[{rn}];']
        if nst == 1:
            regs = T + 1
            if d + regs > 32:                      # (d31 with two registers: UNPREDICTABLE; found by the difftest)
                raise Unsupported('vld1 all range')
            out.append(f'uint64_t v_ = (uint64_t)LD{e}(a_) * {rep};')
            for r in range(regs):
                out.append(f'c->d[{d + r}] = v_;')
        else:
            inc = T + 1
            if d + (nst - 1) * inc > 31:
                raise Unsupported('vld all range')
            for s in range(nst):
                out.append(f'c->d[{d + s * inc}] = (uint64_t)LD{e}(a_ + {s * eb}u) * {rep};')
        out.append(self.wb(rn, rm, nst * eb))
        return Insn('op', '{ ' + ' '.join(out) + ' }', cls=f'neon_vld{nst}_all')
