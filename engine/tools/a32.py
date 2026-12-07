# Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the Insn / Lifter shape (tools/lifter.py).
# Copyright (c) 2026 Koppile contributors (MIT): the A32 and VFP decoder and C emitter.
"""A32 (+ VFPv4) instruction -> C, for runtime/cpu.h.

lift(word, pc) returns an Insn:
  kind 'op'     plain code (Insn.code)
  kind 'b'      direct branch to Insn.target
  kind 'bl'     direct call (lr = pc + 4)
  kind 'calli'  indirect call: Insn.code sets c->pc (BLX reg)
  kind 'ret'    return: Insn.code does the loads / writeback and sets c->pc (BX LR, POP {..pc}, MOV PC, LR)
  kind 'jmpi'   indirect jump: Insn.code sets c->pc (BX Rm, LDR PC, ADD PC, ...); Insn.table_hint for switches
  kind 'trap'   UDF / BKPT: Insn.code never returns
Insn.cond is the condition (14 = always). Unsupported encodings raise Unsupported(reason).
Semantics follow the Arm Architecture Reference Manual (ARMv8-A, AArch32); engine/tests/difftest.py checks them
against Unicorn.
"""
import struct


class Unsupported(Exception):
    pass


class Insn:
    __slots__ = ('kind', 'code', 'target', 'cond', 'cls', 'table_hint', 'reads_pc_lit')

    def __init__(self, kind, code='', target=None, cond=14, cls='', table_hint=None):
        self.kind = kind
        self.code = code
        self.target = target
        self.cond = cond
        self.cls = cls              # instruction class (coverage report, difftest)
        self.table_hint = table_hint
        self.reads_pc_lit = None    # (address, size) of a PC-relative literal this reads


COND_C = ['C_EQ', 'C_NE', 'C_CS', 'C_CC', 'C_MI', 'C_PL', 'C_VS', 'C_VC',
          'C_HI', 'C_LS', 'C_GE', 'C_LT', 'C_GT', 'C_LE', '1', '1']


def bits(w, lo, n):
    return (w >> lo) & ((1 << n) - 1)


def bit(w, i):
    return (w >> i) & 1


def sext(v, n):
    return v - (1 << n) if v & (1 << (n - 1)) else v


def ror32(v, r):
    r &= 31
    return ((v >> r) | (v << (32 - r))) & 0xFFFFFFFF if r else v


def hx(v):
    return f'0x{v & 0xFFFFFFFF:x}u'


def hx64(v):
    return f'0x{v & 0xFFFFFFFFFFFFFFFF:x}ull'


def popcount(v):
    return bin(v).count('1')


def vfp_expand_imm(imm8, double):
    s, b6 = bit(imm8, 7), bit(imm8, 6)
    if double:
        exp = ((b6 ^ 1) << 10) | ((0xFF if b6 else 0) << 2) | bits(imm8, 4, 2)
        return (s << 63) | (exp << 52) | (bits(imm8, 0, 4) << 48)
    exp = ((b6 ^ 1) << 7) | ((0x1F if b6 else 0) << 2) | bits(imm8, 4, 2)
    return (s << 31) | (exp << 23) | (bits(imm8, 0, 4) << 19)


class Lifter:
    def __init__(self):
        from neon import Neon
        self.neon = Neon(self)

    # ------------------------------------------------------------------ registers
    def R(self, n, pc):
        """Read Rn (PC reads as the instruction's address + 8)."""
        return hx(pc + 8) if n == 15 else f'c->r[{n}]'

    def lift(self, w, pc):
        cond = w >> 28
        if cond == 15:
            ins = self.uncond(w, pc)
        else:
            ins = self.cond_space(w, pc)
            if ins.cond == 14:
                ins.cond = cond
        return ins

    # ------------------------------------------------------------------ the conditional space
    def cond_space(self, w, pc):
        op1 = bits(w, 25, 3)
        if op1 in (0, 1):
            return self.dp_misc(w, pc)
        if op1 == 2:
            return self.ldst(w, pc)
        if op1 == 3:
            if bit(w, 4):
                return self.media(w, pc)
            return self.ldst(w, pc)
        if op1 == 4:
            return self.ldm(w, pc)
        if op1 == 5:
            t = (pc + 8 + sext(bits(w, 0, 24), 24) * 4) & 0xFFFFFFFF
            return Insn('bl' if bit(w, 24) else 'b', target=t, cls='branch')
        # coprocessor / SVC
        if op1 == 7 and bit(w, 24):
            imm = bits(w, 0, 24)
            return Insn('op', f'rt_svc(c, {hx(imm)}, {hx(pc)});', cls='svc')
        coproc = bits(w, 8, 4)
        if coproc in (10, 11):
            return self.vfp(w, pc)
        if coproc == 15:
            return self.cp15(w, pc)
        raise Unsupported(f'coprocessor {coproc}')

    # ------------------------------------------------------------------ data processing and misc
    def shift_imm(self, m, typ, imm5):
        """(value expr, carry expr or None) for Rm shifted by an immediate; m is a C expression (a temp)."""
        if typ == 0:
            if imm5 == 0:
                return m, None
            return f'({m} << {imm5})', f'(({m} >> {32 - imm5}) & 1)'
        if typ == 1:
            n = imm5 or 32
            if n == 32:
                return '0u', f'({m} >> 31)'
            return f'({m} >> {n})', f'(({m} >> {n - 1}) & 1)'
        if typ == 2:
            n = imm5 or 32
            if n == 32:
                return f'(uint32_t)((int32_t){m} >> 31)', f'({m} >> 31)'
            return f'(uint32_t)((int32_t){m} >> {n})', f'(({m} >> {n - 1}) & 1)'
        if imm5 == 0:
            return f'(((uint32_t)c->cf << 31) | ({m} >> 1))', f'({m} & 1)'
        return f'ROR32({m}, {imm5})', f'(({m} >> {imm5 - 1}) & 1)'

    def dp_misc(self, w, pc):
        op = bits(w, 20, 5)
        imm = bit(w, 25)
        if not imm:
            if bit(w, 4) and bit(w, 7):
                if bits(w, 5, 2) == 0:
                    if bit(w, 24):
                        return self.sync(w, pc)
                    return self.multiply(w, pc)
                return self.extra_ldst(w, pc)
            if (op & 0b11001) == 0b10000:
                if bit(w, 7) == 0:
                    return self.misc(w, pc)
                return self.halfmul(w, pc)
        else:
            if op == 0b10000:        # MOVW
                imm16 = (bits(w, 16, 4) << 12) | bits(w, 0, 12)
                rd = bits(w, 12, 4)
                if rd == 15:
                    raise Unsupported('movw pc')
                return Insn('op', f'c->r[{rd}] = {hx(imm16)};', cls='movw')
            if op == 0b10100:        # MOVT
                imm16 = (bits(w, 16, 4) << 12) | bits(w, 0, 12)
                rd = bits(w, 12, 4)
                if rd == 15:
                    raise Unsupported('movt pc')
                return Insn('op', f'c->r[{rd}] = (c->r[{rd}] & 0xFFFFu) | {hx(imm16 << 16)};', cls='movw')
            if op in (0b10010, 0b10110):  # MSR imm / hints
                if op == 0b10010 and bits(w, 16, 4) == 0:
                    hint = bits(w, 0, 8)
                    if hint in (0, 1, 2, 3, 4, 5, 0x14):   # nop yield wfe wfi sev sevl csdb
                        return Insn('op', '/* hint */' if hint not in (1, 2, 3) else 'rt_yield();', cls='hint')
                    if (hint & 0xF0) == 0xF0:              # dbg
                        return Insn('op', '/* dbg */', cls='hint')
                    raise Unsupported(f'hint {hint}')
                if op == 0b10110:
                    raise Unsupported('msr spsr')
                mask = bits(w, 16, 4)
                v = ror32(bits(w, 0, 8), bits(w, 8, 4) * 2)
                return Insn('op', f'apsr_set(c, {hx(v)}, {bit(mask, 3)}, {bit(mask, 2)});', cls='msr')
        return self.dataproc(w, pc)

    def dataproc(self, w, pc):
        opc = bits(w, 21, 4)
        S = bit(w, 20)
        rn, rd = bits(w, 16, 4), bits(w, 12, 4)
        logical = opc in (0, 1, 8, 9, 12, 13, 14, 15)
        pre = []
        carry = None
        if bit(w, 25):
            rot = bits(w, 8, 4) * 2
            v = ror32(bits(w, 0, 8), rot)
            b = hx(v)
            if rot:
                carry = str(v >> 31)
            cls = 'dp_imm'
        elif not bit(w, 4):
            rm, typ, imm5 = bits(w, 0, 4), bits(w, 5, 2), bits(w, 7, 5)
            pre.append(f'uint32_t m_ = {self.R(rm, pc)};')
            b, carry = self.shift_imm('m_', typ, imm5)
            cls = 'dp_reg'
        else:
            rm, typ, rs = bits(w, 0, 4), bits(w, 5, 2), bits(w, 8, 4)
            if 15 in (rm, rs, rn, rd):
                raise Unsupported('register-shifted register with pc')
            fn = ['lsl', 'lsr', 'asr', 'ror'][typ]
            if S and logical:
                b = f'sh_{fn}_c(c, c->r[{rm}], c->r[{rs}])'
            else:
                b = f'sh_{fn}(c->r[{rm}], c->r[{rs}])'
            carry = None
            cls = 'dp_rsr'
        a = self.R(rn, pc)
        pre.append(f'uint32_t b_ = {b};')
        if S and logical and carry is not None:
            pre.append(f'c->cf = {carry};')
        if opc in (8, 9, 10, 11) and not S:
            raise Unsupported('dp compare without S')
        expr = {
            0: f'{a} & b_', 1: f'{a} ^ b_', 12: f'{a} | b_', 13: 'b_', 14: f'{a} & ~b_', 15: '~b_',
            8: f'{a} & b_', 9: f'{a} ^ b_',
        }.get(opc)
        if expr is not None:
            body = f'uint32_t r_ = {expr};' + (' setnz(c, r_);' if S else '')
        else:
            if S:
                fn = {2: f'subs32(c, {a}, b_)', 3: f'subs32(c, b_, {a})', 4: f'adds32(c, {a}, b_)',
                      5: f'adcs32(c, {a}, b_)', 6: f'sbcs32(c, {a}, b_)', 7: f'sbcs32(c, b_, {a})',
                      10: f'subs32(c, {a}, b_)', 11: f'adds32(c, {a}, b_)'}[opc]
            else:
                fn = {2: f'{a} - b_', 3: f'b_ - {a}', 4: f'{a} + b_', 5: f'{a} + b_ + c->cf',
                      6: f'{a} + ~b_ + c->cf', 7: f'b_ + ~{a} + c->cf'}[opc]
            body = f'uint32_t r_ = {fn};'
        if opc in (8, 9, 10, 11):
            return Insn('op', '{ ' + ' '.join(pre) + ' ' + body + ' (void)r_; }', cls=cls)
        if rd == 15:
            if S:
                raise Unsupported('dp to pc with S (exception return)')
            code = '{ ' + ' '.join(pre) + ' ' + body + ' c->pc = r_ & ~1u; }'
            is_ret = opc == 13 and not bit(w, 25) and not bit(w, 4) and bits(w, 0, 4) == 14 and bits(w, 7, 5) == 0 \
                and bits(w, 5, 2) == 0
            if is_ret:
                return Insn('ret', code, cls='ret')
            hint = ('addpc', rn, bits(w, 0, 4)) if opc == 4 and not bit(w, 25) and not bit(w, 4) else None
            return Insn('jmpi', code, cls='jmp_reg', table_hint=hint)
        return Insn('op', '{ ' + ' '.join(pre) + ' ' + body + f' c->r[{rd}] = r_; }}', cls=cls)

    def misc(self, w, pc):
        op = bits(w, 21, 2)
        op2 = bits(w, 4, 3)
        rd, rm = bits(w, 12, 4), bits(w, 0, 4)
        if op2 == 0:
            if bit(w, 9):
                raise Unsupported('banked mrs/msr')
            if op in (0, 2):        # MRS
                if rd == 15:
                    raise Unsupported('mrs pc')
                if op == 2:
                    raise Unsupported('mrs spsr')
                return Insn('op', f'c->r[{rd}] = apsr_get(c);', cls='mrs')
            if op == 1:             # MSR reg (APSR)
                mask = bits(w, 16, 4)
                return Insn('op', f'apsr_set(c, {self.R(rm, pc)}, {bit(mask, 3)}, {bit(mask, 2)});', cls='msr')
            raise Unsupported('msr spsr')
        if op2 == 1:
            if op == 1:             # BX
                code = f'c->pc = {self.R(rm, pc)} & ~1u;'
                return Insn('ret' if rm == 14 else 'jmpi', code, cls='ret' if rm == 14 else 'bx')
            if op == 3:             # CLZ
                if 15 in (rd, rm):
                    raise Unsupported('clz pc')
                return Insn('op', f'c->r[{rd}] = clz32(c->r[{rm}]);', cls='clz')
        if op2 == 3 and op == 1:    # BLX reg
            if rm == 15:
                raise Unsupported('blx pc')
            return Insn('calli', f'c->pc = c->r[{rm}] & ~1u;', cls='blx')
        if op2 == 4:                # CRC32
            sz = op
            rn = bits(w, 16, 4)
            if sz == 3 or (w >> 28) != 14 or 15 in (rd, rn, rm):
                raise Unsupported('crc32 size, condition or pc')
            fn = 'CRC32C' if bit(w, 9) else 'CRC32'
            n = 1 << sz
            mask = {1: '0xFFu', 2: '0xFFFFu', 4: '0xFFFFFFFFu'}[n]
            return Insn('op', f'c->r[{rd}] = {fn}(c->r[{rn}], c->r[{rm}] & {mask}, {n});', cls='crc32')
        if op2 == 5:                # QADD and friends
            rn = bits(w, 16, 4)
            if 15 in (rd, rn, rm):
                raise Unsupported('qadd pc')
            fn = ['qadd32', 'qsub32', 'qdadd32', 'qdsub32'][op]
            return Insn('op', f'c->r[{rd}] = {fn}(c, c->r[{rm}], c->r[{rn}]);', cls='qaddsub')
        if op2 == 7 and op == 1:    # BKPT
            imm = (bits(w, 8, 12) << 4) | bits(w, 0, 4)
            return Insn('trap', f'rt_bkpt(c, {hx(imm)}, {hx(pc)});', cls='trap')
        raise Unsupported(f'misc op={op} op2={op2}')

    def halfmul(self, w, pc):
        op = bits(w, 21, 2)
        rd, ra, rm, rn = bits(w, 16, 4), bits(w, 12, 4), bits(w, 8, 4), bits(w, 0, 4)
        N, Mb = bit(w, 5), bit(w, 6)
        if 15 in (rd, rm, rn) or (op in (0, 2) or (op == 1 and N == 0)) and ra == 15:
            raise Unsupported('halfword multiply with pc')
        hn = f'(int32_t)(int16_t)(c->r[{rn}] >> {16 * N})'
        hm = f'(int32_t)(int16_t)(c->r[{rm}] >> {16 * Mb})'
        if op == 0:
            return Insn('op', f'c->r[{rd}] = smla_q(c, {hn} * {hm}, c->r[{ra}]);', cls='halfmul')
        if op == 1:
            prod = f'(int32_t)(((int64_t)(int32_t)c->r[{rn}] * {hm}) >> 16)'
            if N == 0:
                return Insn('op', f'c->r[{rd}] = smla_q(c, {prod}, c->r[{ra}]);', cls='halfmul')
            return Insn('op', f'c->r[{rd}] = (uint32_t){prod};', cls='halfmul')
        if op == 2:
            lo, hi = ra, rd
            return Insn('op', f'{{ uint64_t a_ = ((uint64_t)c->r[{hi}] << 32 | c->r[{lo}]) + (uint64_t)(int64_t)({hn} * {hm}); '
                        f'c->r[{lo}] = (uint32_t)a_; c->r[{hi}] = (uint32_t)(a_ >> 32); }}', cls='halfmul')
        return Insn('op', f'c->r[{rd}] = (uint32_t)({hn} * {hm});', cls='halfmul')

    def multiply(self, w, pc):
        op = bits(w, 21, 3)
        S = bit(w, 20)
        rd, ra, rm, rn = bits(w, 16, 4), bits(w, 12, 4), bits(w, 8, 4), bits(w, 0, 4)
        if 15 in (rd, rm, rn):
            raise Unsupported('multiply with pc')
        if op in (0, 1, 3):
            if op == 0:
                e = f'c->r[{rn}] * c->r[{rm}]'
            elif op == 1:
                if ra == 15:
                    raise Unsupported('mla ra pc')
                e = f'c->r[{rn}] * c->r[{rm}] + c->r[{ra}]'
            else:
                if S or ra == 15:
                    raise Unsupported('mls s / ra pc')
                e = f'c->r[{ra}] - c->r[{rn}] * c->r[{rm}]'
            code = f'{{ uint32_t r_ = {e};' + (' setnz(c, r_);' if S else '') + f' c->r[{rd}] = r_; }}'
            return Insn('op', code, cls='mul')
        if op == 2:
            if S:
                raise Unsupported('umaal s')
            lo, hi = ra, rd
            if lo == hi or 15 in (lo, hi):
                raise Unsupported('umaal rdlo == rdhi or pc')
            return Insn('op', f'{{ uint64_t r_ = (uint64_t)c->r[{rn}] * c->r[{rm}] + c->r[{hi}] + c->r[{lo}]; '
                              f'c->r[{lo}] = (uint32_t)r_; c->r[{hi}] = (uint32_t)(r_ >> 32); }}', cls='mull')
        lo, hi = ra, rd
        if lo == hi or 15 in (lo, hi):
            raise Unsupported('long multiply rdlo == rdhi or pc')
        signed = op >= 6
        acc = op in (5, 7)
        if signed:
            p = f'(uint64_t)((int64_t)(int32_t)c->r[{rn}] * (int32_t)c->r[{rm}])'
        else:
            p = f'(uint64_t)c->r[{rn}] * c->r[{rm}]'
        if acc:
            p += f' + ((uint64_t)c->r[{hi}] << 32 | c->r[{lo}])'
        code = f'{{ uint64_t r_ = {p};'
        if S:
            code += ' c->n = (uint8_t)(r_ >> 63); c->z = r_ == 0;'
        code += f' c->r[{lo}] = (uint32_t)r_; c->r[{hi}] = (uint32_t)(r_ >> 32); }}'
        return Insn('op', code, cls='mull')

    def sync(self, w, pc):
        if not bit(w, 23):
            raise Unsupported('swp')
        op = bits(w, 21, 2)
        L = bit(w, 20)
        rn, rt, rt2 = bits(w, 16, 4), bits(w, 12, 4), bits(w, 0, 4)
        ex = bits(w, 8, 2)
        if rn == 15 or (L and rt == 15):
            raise Unsupported('exclusive with pc')
        size = {0: 32, 1: 64, 2: 8, 3: 16}[op]
        a = f'c->r[{rn}]'
        T = {8: 'uint8_t', 16: 'uint16_t', 32: 'uint32_t', 64: 'uint64_t'}[size]
        if ex == 1:
            raise Unsupported('sync ex=01')
        if ex == 0:             # LDA / STL
            if size == 64:
                raise Unsupported('lda doubleword')
            if L:
                return Insn('op', f'c->r[{rt}] = (uint32_t)LDA({T}, {a});', cls='ldastl')
            return Insn('op', f'STL({T}, {a}, c->r[{rt2}]);', cls='ldastl')
        # exclusive (ex 2 = acquire/release forms, same here: the CAS is sequentially consistent)
        if L:
            if size == 64:
                if rt & 1 or rt == 14:
                    raise Unsupported('ldrexd rt')
                return Insn('op', f'{{ uint64_t v_ = ldrex64(c, M, {a}); c->r[{rt}] = (uint32_t)v_; '
                                  f'c->r[{rt + 1}] = (uint32_t)(v_ >> 32); }}', cls='excl')
            return Insn('op', f'c->r[{rt}] = ldrex{size}(c, M, {a});', cls='excl')
        rd = rt
        rv = rt2
        if rd in (rn, rv) or rd == 15:
            raise Unsupported('strex rd overlap')
        if size == 64:
            if rv & 1 or rv == 14 or rd == rv + 1:
                raise Unsupported('strexd rt')
            return Insn('op', f'c->r[{rd}] = strex64(c, M, {a}, (uint64_t)c->r[{rv + 1}] << 32 | c->r[{rv}]);',
                        cls='excl')
        return Insn('op', f'c->r[{rd}] = strex{size}(c, M, {a}, ({T})c->r[{rv}]);', cls='excl')

    # ------------------------------------------------------------------ loads and stores
    def _addr(self, w, pc, offset, rn):
        """Address computation pieces: (address expr, writeback stmt or '')."""
        P, U, W = bit(w, 24), bit(w, 23), bit(w, 21)
        base = self.R(rn, pc)
        if rn == 15:
            base = hx((pc + 8) & ~3)
        sign = '+' if U else '-'
        off_addr = f'({base} {sign} {offset})'
        wb = ''
        if not P or W:
            if rn == 15:
                raise Unsupported('writeback to pc')
            wb = f'c->r[{rn}] = {off_addr};'
        addr = off_addr if P else base
        return addr, wb

    def ldst(self, w, pc):
        P, U, B, W, L = bit(w, 24), bit(w, 23), bit(w, 22), bit(w, 21), bit(w, 20)
        rn, rt = bits(w, 16, 4), bits(w, 12, 4)
        if bit(w, 25):
            rm, typ, imm5 = bits(w, 0, 4), bits(w, 5, 2), bits(w, 7, 5)
            if rm == 15:
                raise Unsupported('ldst rm pc')
            off, _ = self.shift_imm(f'c->r[{rm}]', typ, imm5)
            cls = 'ldst_reg'
        else:
            imm = bits(w, 0, 12)
            off = hx(imm)
            cls = 'ldst_imm'
        addr, wb = self._addr(w, pc, off, rn)
        if wb and rt == rn:
            raise Unsupported('ldst writeback rt == rn')
        lit = None
        if rn == 15 and not bit(w, 25) and P:
            lit = (((pc + 8) & ~3) + (imm if U else -imm)) & 0xFFFFFFFF
            addr = hx(lit)
        if L:
            ld = f'LD8(a_)' if B else f'LD32(a_)'
            if rt == 15:
                if B:
                    raise Unsupported('ldrb pc')
                code = f'{{ uint32_t a_ = {addr}; uint32_t v_ = {ld}; {wb} c->pc = v_ & ~1u; }}'
                is_ret = rn == 13 and not P and U and not bit(w, 25) and imm == 4
                ins = Insn('ret' if is_ret else 'jmpi', code, cls='ret' if is_ret else 'ldr_pc')
            else:
                code = f'{{ uint32_t a_ = {addr}; uint32_t v_ = {ld}; {wb} c->r[{rt}] = v_; }}'
                ins = Insn('op', code, cls=cls + ('b' if B else ''))
            if lit is not None:
                ins.reads_pc_lit = (lit, 1 if B else 4)
            return ins
        v = self.R(rt, pc)
        st = f'ST8(a_, {v})' if B else f'ST32(a_, {v})'
        return Insn('op', f'{{ uint32_t a_ = {addr}; {st}; {wb} }}', cls=cls + ('b' if B else ''))

    def extra_ldst(self, w, pc):
        op2 = bits(w, 5, 2)
        P, U, I, W, L = bit(w, 24), bit(w, 23), bit(w, 22), bit(w, 21), bit(w, 20)
        rn, rt = bits(w, 16, 4), bits(w, 12, 4)
        if not P and W:
            raise Unsupported('ldrht/strht')
        if I:
            imm = (bits(w, 8, 4) << 4) | bits(w, 0, 4)
            off = hx(imm)
        else:
            if bits(w, 8, 4):
                raise Unsupported('extra ldst sbz')
            rm = bits(w, 0, 4)
            if rm == 15:
                raise Unsupported('extra ldst rm pc')
            off = f'c->r[{rm}]'
        addr, wb = self._addr(w, pc, off, rn)
        lit = None
        if rn == 15 and I and P:
            lit = (((pc + 8) & ~3) + (imm if U else -imm)) & 0xFFFFFFFF
            addr = hx(lit)
        dual = op2 in (2, 3) and not L
        if dual:
            if rt & 1 or rt == 14:
                raise Unsupported('ldrd/strd rt')
            if wb and rn in (rt, rt + 1) and op2 == 2:
                raise Unsupported('ldrd writeback overlap')
            if not I and op2 == 2 and bits(w, 0, 4) in (rt, rt + 1):
                raise Unsupported('ldrd rm overlap')   # (UNPREDICTABLE; found by the difftest)
            if op2 == 2:     # LDRD
                code = (f'{{ uint32_t a_ = {addr}; uint32_t v0_ = LD32(a_), v1_ = LD32(a_ + 4); {wb} '
                        f'c->r[{rt}] = v0_; c->r[{rt + 1}] = v1_; }}')
                ins = Insn('op', code, cls='ldrd')
                if lit is not None:
                    ins.reads_pc_lit = (lit, 8)
                return ins
            if wb and rn in (rt, rt + 1):
                raise Unsupported('strd writeback overlap')
            code = (f'{{ uint32_t a_ = {addr}; ST32(a_, {self.R(rt, pc)}); ST32(a_ + 4, {self.R(rt + 1, pc)}); {wb} }}')
            return Insn('op', code, cls='ldrd')
        if rt == 15:
            raise Unsupported('extra ldst pc')
        if wb and rt == rn:
            raise Unsupported('extra ldst writeback rt == rn')
        if L:
            ld = {1: 'LD16(a_)', 2: '(uint32_t)(int32_t)(int8_t)LD8(a_)', 3: '(uint32_t)(int32_t)(int16_t)LD16(a_)'}[op2]
            ins = Insn('op', f'{{ uint32_t a_ = {addr}; uint32_t v_ = {ld}; {wb} c->r[{rt}] = v_; }}', cls='ldrh')
            if lit is not None:
                ins.reads_pc_lit = (lit, 2 if op2 != 2 else 1)
            return ins
        return Insn('op', f'{{ uint32_t a_ = {addr}; ST16(a_, {self.R(rt, pc)}); {wb} }}', cls='ldrh')

    def ldm(self, w, pc):
        P, U, S, W, L = bit(w, 24), bit(w, 23), bit(w, 22), bit(w, 21), bit(w, 20)
        rn = bits(w, 16, 4)
        regs = [i for i in range(16) if bit(w, i)]
        if S:
            raise Unsupported('ldm/stm user registers')
        if rn == 15 or not regs:
            raise Unsupported('ldm/stm rn pc or empty list')
        n = len(regs)
        if U:
            start = f'c->r[{rn}]' + (' + 4u' if P else '')
            wbv = f'c->r[{rn}] + {4 * n}u'
        else:
            start = f'c->r[{rn}] - {4 * n - (0 if P else 4)}u'
            wbv = f'c->r[{rn}] - {4 * n}u'
        out = [f'uint32_t a_ = {start};']
        if L:
            if W and rn in regs:
                raise Unsupported('ldm writeback with rn in list')
            for k, r in enumerate(regs):
                out.append(f'uint32_t v{r}_ = LD32(a_ + {4 * k}u);')
            if W:
                out.append(f'c->r[{rn}] = {wbv};')
            for r in regs:
                if r != 15:
                    out.append(f'c->r[{r}] = v{r}_;')
            if 15 in regs:
                out.append('c->pc = v15_ & ~1u;')
                is_ret = rn == 13
                return Insn('ret' if is_ret else 'jmpi', '{ ' + ' '.join(out) + ' }', cls='ret' if is_ret else 'ldm_pc')
            return Insn('op', '{ ' + ' '.join(out) + ' }', cls='ldm')
        if W and rn in regs and regs[0] != rn:
            raise Unsupported('stm writeback with rn in list, not lowest')
        for k, r in enumerate(regs):
            out.append(f'ST32(a_ + {4 * k}u, {self.R(r, pc)});')
        if W:
            out.append(f'c->r[{rn}] = {wbv};')
        return Insn('op', '{ ' + ' '.join(out) + ' }', cls='stm')

    # ------------------------------------------------------------------ media
    def media(self, w, pc):
        op1 = bits(w, 20, 5)
        op2 = bits(w, 5, 3)
        rd, rn, rm = bits(w, 12, 4), bits(w, 16, 4), bits(w, 0, 4)
        if rd == 15 and not (op1 == 0b11111 and op2 == 7) and (op1 & 0b11000) != 0b10000 and op1 != 0b11000:
            raise Unsupported('media rd pc')
        if (op1 & 0b11000) == 0:          # parallel add/subtract
            sgn = 0 if bit(w, 22) else 1
            mode = {1: 0, 2: 1, 3: 2}.get(bits(w, 20, 2))
            if mode is None or op2 in (5, 6) or bits(w, 8, 4) != 15:
                raise Unsupported('parallel add/sub')
            if 15 in (rd, rn, rm):
                raise Unsupported('parallel pc')
            return Insn('op', f'c->r[{rd}] = par_addsub(c, {op2}, {sgn}, {mode}, c->r[{rn}], c->r[{rm}]);', cls='paddsub')
        if (op1 & 0b11000) == 0b01000:    # packing, unpacking, saturation, reversal
            return self.media_pack(w, pc, op1, op2, rd, rn, rm)
        if (op1 & 0b11000) == 0b10000:    # signed multiplies, divide
            return self.media_mul(w, pc, op1, op2)
        if op1 == 0b11000 and op2 == 0:
            ra = bits(w, 12, 4)
            rd = bits(w, 16, 4)
            rn = bits(w, 0, 4)
            rm = bits(w, 8, 4)
            if 15 in (rd, rn, rm):
                raise Unsupported('usad8 with pc (UNPREDICTABLE)')
            e = f'usad8(c->r[{rn}], c->r[{rm}])' + ('' if ra == 15 else f' + c->r[{ra}]')
            return Insn('op', f'c->r[{rd}] = {e};', cls='usad8')
        if (op1 & 0b11110) == 0b11010 and (op2 & 3) == 2:      # SBFX
            lsb, wm1 = bits(w, 7, 5), bits(w, 16, 5)
            rn = bits(w, 0, 4)
            if lsb + wm1 > 31 or 15 in (rd, rn):
                raise Unsupported('sbfx range or pc')
            return Insn('op', f'c->r[{rd}] = (uint32_t)((int32_t)(c->r[{rn}] << {31 - lsb - wm1}) >> {31 - wm1});', cls='bitfield')
        if (op1 & 0b11110) == 0b11110 and (op2 & 3) == 2:      # UBFX
            lsb, wm1 = bits(w, 7, 5), bits(w, 16, 5)
            rn = bits(w, 0, 4)
            if lsb + wm1 > 31 or 15 in (rd, rn):
                raise Unsupported('ubfx range or pc')
            mask = (1 << (wm1 + 1)) - 1
            return Insn('op', f'c->r[{rd}] = (c->r[{rn}] >> {lsb}) & {hx(mask)};', cls='bitfield')
        if (op1 & 0b11110) == 0b11100 and (op2 & 3) == 0:      # BFC / BFI
            lsb, msb = bits(w, 7, 5), bits(w, 16, 5)
            rn = bits(w, 0, 4)
            if msb < lsb:
                raise Unsupported('bfi msb < lsb')
            mask = ((1 << (msb - lsb + 1)) - 1) << lsb
            if rn == 15:
                return Insn('op', f'c->r[{rd}] &= {hx(~mask)};', cls='bitfield')
            return Insn('op', f'c->r[{rd}] = (c->r[{rd}] & {hx(~mask)}) | ((c->r[{rn}] << {lsb}) & {hx(mask)});', cls='bitfield')
        if op1 == 0b11111 and op2 == 7:
            imm = (bits(w, 8, 12) << 4) | bits(w, 0, 4)
            return Insn('trap', f'rt_udf(c, {hx(pc)}, "udf");', cls='trap')
        raise Unsupported(f'media op1={op1:05b} op2={op2:03b}')

    def media_pack(self, w, pc, op1, op2, rd, rn, rm):
        if 15 in (rd, rm):
            raise Unsupported('pack pc')
        rot = bits(w, 10, 2) * 8
        rv = f'ROR32(c->r[{rm}], {rot})' if rot else f'c->r[{rm}]'
        if op1 == 0b01000 and (op2 & 1) == 0:         # PKHBT / PKHTB
            imm5, tb = bits(w, 7, 5), bit(w, 6)
            if rn == 15:
                raise Unsupported('pkh rn pc')
            if tb:
                sh = f'(uint32_t)((int32_t)c->r[{rm}] >> {imm5 or 31})'
                return Insn('op', f'c->r[{rd}] = (c->r[{rn}] & 0xFFFF0000u) | ({sh} & 0xFFFFu);', cls='pack')
            return Insn('op', f'c->r[{rd}] = (c->r[{rn}] & 0xFFFFu) | ((c->r[{rm}] << {imm5}) & 0xFFFF0000u);', cls='pack')
        ext = {(0b01000, 3): ('xtb16', 1), (0b01100, 3): ('xtb16', 0),
               (0b01010, 3): ('b', 1), (0b01110, 3): ('b', 0), (0b01011, 3): ('h', 1), (0b01111, 3): ('h', 0)}
        if (op1, op2) in ext:
            kind, sgn = ext[(op1, op2)]
            if bits(w, 8, 2):
                raise Unsupported('extend sbz')
            if kind == 'xtb16':
                if rn == 15:
                    return Insn('op', f'c->r[{rd}] = xtb16({rv}, {sgn});', cls='extend')
                return Insn('op', f'c->r[{rd}] = xtab16(c->r[{rn}], {rv}, {sgn});', cls='extend')
            t = {('b', 1): '(uint32_t)(int32_t)(int8_t)', ('b', 0): '(uint32_t)(uint8_t)',
                 ('h', 1): '(uint32_t)(int32_t)(int16_t)', ('h', 0): '(uint32_t)(uint16_t)'}[(kind, sgn)]
            e = f'{t}({rv})'
            if rn != 15:
                e = f'c->r[{rn}] + {e}'
            return Insn('op', f'c->r[{rd}] = {e};', cls='extend')
        if op1 == 0b01000 and op2 == 5:
            if 15 in (rd, rn, rm):
                raise Unsupported('sel with pc (UNPREDICTABLE)')
            return Insn('op', f'c->r[{rd}] = sel_ge(c, c->r[{rn}], c->r[{rm}]);', cls='sel')
        if op1 == 0b01011 and op2 == 1:
            return Insn('op', f'c->r[{rd}] = __builtin_bswap32(c->r[{rm}]);', cls='rev')
        if op1 == 0b01011 and op2 == 5:
            return Insn('op', f'c->r[{rd}] = rev16(c->r[{rm}]);', cls='rev')
        if op1 == 0b01111 and op2 == 1:
            return Insn('op', f'c->r[{rd}] = rbit32(c->r[{rm}]);', cls='rev')
        if op1 == 0b01111 and op2 == 5:
            return Insn('op', f'c->r[{rd}] = revsh(c->r[{rm}]);', cls='rev')
        if op1 == 0b01010 and op2 == 1:
            return Insn('op', f'c->r[{rd}] = ssat16(c, c->r[{rm}], {bits(w, 16, 4) + 1});', cls='sat')
        if op1 == 0b01110 and op2 == 1:
            return Insn('op', f'c->r[{rd}] = usat16(c, c->r[{rm}], {bits(w, 16, 4)});', cls='sat')
        if (op1 & 0b11110) in (0b01010, 0b01110) and (op2 & 1) == 0:   # SSAT / USAT
            sh, imm5 = bit(w, 6), bits(w, 7, 5)
            if sh:
                v = f'(int64_t)((int32_t)c->r[{rm}] >> {imm5 or 31})'
            else:
                v = f'(int64_t)(int32_t)(c->r[{rm}] << {imm5})'
            if op1 & 0b00100:
                return Insn('op', f'c->r[{rd}] = sat_u(c, {v}, {bits(w, 16, 5)});', cls='sat')
            return Insn('op', f'c->r[{rd}] = (uint32_t)sat_s(c, {v}, {bits(w, 16, 5) + 1});', cls='sat')
        raise Unsupported(f'pack op1={op1:05b} op2={op2:03b}')

    def media_mul(self, w, pc, op1, op2):
        rd, ra, rm, rn = bits(w, 16, 4), bits(w, 12, 4), bits(w, 8, 4), bits(w, 0, 4)
        if 15 in (rd, rm, rn):
            raise Unsupported('media mul pc')
        X = bit(w, 5)
        m2 = f'ROR32(c->r[{rm}], 16)' if X else f'c->r[{rm}]'
        lo = f'(int32_t)(int16_t)c->r[{rn}] * (int32_t)(int16_t)m_'
        hi = f'(int32_t)(int16_t)(c->r[{rn}] >> 16) * (int32_t)(int16_t)(m_ >> 16)'
        if op1 == 0b10000 and op2 in (0, 1, 2, 3):
            if op2 < 2:      # SMLAD / SMUAD
                if ra == 15:
                    code = f'{{ uint32_t m_ = {m2}; c->r[{rd}] = add_q(c, (uint32_t)({lo}), (uint32_t)({hi})); }}'
                else:
                    code = (f'{{ uint32_t m_ = {m2}; int64_t s_ = (int64_t)({lo}) + (int64_t)({hi}) + (int32_t)c->r[{ra}]; '
                            f'if (s_ != (int32_t)s_) c->q = 1; c->r[{rd}] = (uint32_t)s_; }}')
            else:            # SMLSD / SMUSD
                if ra == 15:
                    code = f'{{ uint32_t m_ = {m2}; c->r[{rd}] = (uint32_t)(({lo}) - ({hi})); }}'
                else:
                    code = (f'{{ uint32_t m_ = {m2}; int64_t s_ = (int64_t)({lo}) - (int64_t)({hi}) + (int32_t)c->r[{ra}]; '
                            f'if (s_ != (int32_t)s_) c->q = 1; c->r[{rd}] = (uint32_t)s_; }}')
            return Insn('op', code, cls='smlad')
        if op1 in (0b10001, 0b10011) and op2 == 0:
            if ra != 15:
                raise Unsupported('div sbo')
            fn = 'sdiv32' if op1 == 0b10001 else 'udiv32'
            return Insn('op', f'c->r[{rd}] = {fn}(c->r[{rn}], c->r[{rm}]);', cls='div')
        if op1 == 0b10100 and op2 in (0, 1, 2, 3):           # SMLALD / SMLSLD
            lo_r, hi_r = ra, rd
            if 15 in (lo_r, hi_r, rn, rm) or lo_r == hi_r:
                raise Unsupported('smlald with pc or RdLo == RdHi (UNPREDICTABLE)')
            sign = '+' if op2 < 2 else '-'
            code = (f'{{ uint32_t m_ = {m2}; uint64_t a_ = ((uint64_t)c->r[{hi_r}] << 32 | c->r[{lo_r}]) + '
                    f'(uint64_t)((int64_t)({lo}) {sign} (int64_t)({hi})); c->r[{lo_r}] = (uint32_t)a_; '
                    f'c->r[{hi_r}] = (uint32_t)(a_ >> 32); }}')
            return Insn('op', code, cls='smlald')
        if op1 == 0b10101 and op2 in (0, 1, 6, 7):           # SMMLA / SMMUL / SMMLS
            R = bit(w, 5)
            prod = f'(int64_t)(int32_t)c->r[{rn}] * (int32_t)c->r[{rm}]'
            rnd = ' + 0x80000000ll' if R else ''
            if op2 < 2:
                acc = '0' if ra == 15 else f'((int64_t)(int32_t)c->r[{ra}] << 32)'
                code = f'c->r[{rd}] = (uint32_t)((uint64_t)({acc} + {prod}{rnd}) >> 32);'
            else:
                if ra == 15:
                    raise Unsupported('smmls ra pc')
                code = f'c->r[{rd}] = (uint32_t)((uint64_t)(((int64_t)(int32_t)c->r[{ra}] << 32) - {prod}{rnd}) >> 32);'
            return Insn('op', code, cls='smmul')
        raise Unsupported(f'media mul op1={op1:05b} op2={op2:03b}')

    # ------------------------------------------------------------------ CP15
    def cp15(self, w, pc):
        if bits(w, 24, 4) == 0b1100 and bits(w, 21, 3) == 0b010:     # MCRR / MRRC
            L = bit(w, 20)
            rt2, rt = bits(w, 16, 4), bits(w, 12, 4)
            opc1, crm = bits(w, 4, 4), bits(w, 0, 4)
            if L and crm == 14 and opc1 in (0, 1):
                return Insn('op', f'{{ uint64_t t_ = rt_cntvct(); c->r[{rt}] = (uint32_t)t_; c->r[{rt2}] = (uint32_t)(t_ >> 32); }}',
                            cls='cp15')
            raise Unsupported(f'mrrc/mcrr p15 opc1={opc1} crm={crm}')
        if bits(w, 24, 4) != 0b1110 or not bit(w, 4):
            raise Unsupported('cp15 ldc/cdp')
        L = bit(w, 20)
        opc1, crn, rt, opc2, crm = bits(w, 21, 3), bits(w, 16, 4), bits(w, 12, 4), bits(w, 5, 3), bits(w, 0, 4)
        key = (opc1, crn, crm, opc2)
        if L:
            if rt == 15:
                raise Unsupported('mrc to apsr')
            if key == (0, 13, 0, 3):
                return Insn('op', f'c->r[{rt}] = c->tpidruro;', cls='cp15')
            if key == (0, 13, 0, 2):
                return Insn('op', f'c->r[{rt}] = c->tpidrurw;', cls='cp15')
            if key == (0, 14, 0, 0):
                return Insn('op', f'c->r[{rt}] = rt_cntfrq();', cls='cp15')
            raise Unsupported(f'mrc p15 {key}')
        if key == (0, 13, 0, 2):
            return Insn('op', f'c->tpidrurw = c->r[{rt}];', cls='cp15')
        if key in ((0, 7, 10, 5), (0, 7, 10, 4), (0, 7, 5, 4)):     # CP15DMB / DSB / ISB
            return Insn('op', 'BARRIER();', cls='barrier')
        raise Unsupported(f'mcr p15 {key}')

    # ------------------------------------------------------------------ the unconditional space
    def uncond(self, w, pc):
        if bits(w, 25, 7) == 0b1111001 or bits(w, 24, 8) == 0b11110100:
            return self.neon.lift(w, pc)
        if (w & 0xFFFFFFF0) == 0xF57FF040 or (w & 0xFFFFFFF0) == 0xF57FF050:
            return Insn('op', 'BARRIER();', cls='barrier')
        if (w & 0xFFFFFFF0) == 0xF57FF060:
            return Insn('op', '/* isb */', cls='barrier')
        if w == 0xF57FF01F:
            return Insn('op', 'c->excl_addr = ~0u;', cls='barrier')
        if (w & 0xFD70F000) == 0xF550F000 or (w & 0xFD70F000) == 0xF450F000 or (w & 0xFF30F000) == 0xF510F000:
            return Insn('op', '/* pld/pli */', cls='hint')
        if bits(w, 24, 4) == 0b1110 and bits(w, 9, 3) == 0b101 and not bit(w, 4):
            return self.vfp_v8(w, pc)
        if bits(w, 25, 3) == 0b101:
            raise Unsupported('blx imm (thumb)')
        raise Unsupported(f'unconditional {w:08x}')

    # ------------------------------------------------------------------ VFP
    def sreg(self, v, d):
        return (v << 1) | d

    def dreg(self, v, d):
        return (d << 4) | v

    def vfp(self, w, pc):
        top = bits(w, 24, 4)
        if top in (0b1100, 0b1101):
            if bits(w, 21, 4) == 0b0010 and top == 0b1100:
                return self.vfp_mov64(w, pc)
            return self.vfp_ldst(w, pc)
        if top != 0b1110:
            raise Unsupported('vfp space')
        if bit(w, 4):
            return self.vfp_xfer(w, pc)
        return self.vfp_dp(w, pc)

    def vfp_ldst(self, w, pc):
        P, U, D, W, L = bit(w, 24), bit(w, 23), bit(w, 22), bit(w, 21), bit(w, 20)
        rn, vd, dbl, imm8 = bits(w, 16, 4), bits(w, 12, 4), bit(w, 8), bits(w, 0, 8)
        if P and not W:            # VLDR / VSTR
            base = hx((pc + 8) & ~3) if rn == 15 else f'c->r[{rn}]'
            off = imm8 * 4
            addr = f'({base} {"+" if U else "-"} {hx(off)})'
            lit = None
            if rn == 15:
                lit = (((pc + 8) & ~3) + (off if U else -off)) & 0xFFFFFFFF
                addr = hx(lit)
            if dbl:
                r = f'c->d[{self.dreg(vd, D)}]'
                code = f'{r} = LD64({addr});' if L else f'ST64({addr}, {r});'
            else:
                r = f'c->s[{self.sreg(vd, D)}]'
                code = f'{r} = LD32({addr});' if L else f'ST32({addr}, {r});'
            ins = Insn('op', code, cls='vldr')
            if lit is not None and L:
                ins.reads_pc_lit = (lit, 8 if dbl else 4)
            return ins
        if P == U and W:
            raise Unsupported('vldm P==U W')
        if rn == 15:
            raise Unsupported('vldm pc')
        if dbl:
            first, n = self.dreg(vd, D), imm8 // 2
            if n == 0 or n > 16 or first + n > 32:
                raise Unsupported('vldm range')
            regs = [f'c->d[{first + i}]' for i in range(n)]
            step = 8
        else:
            first, n = self.sreg(vd, D), imm8
            if n == 0 or first + n > 32:
                raise Unsupported('vldm range')
            regs = [f'c->s[{first + i}]' for i in range(n)]
            step = 4
        total = imm8 * 4
        out = [f'uint32_t a_ = c->r[{rn}]' + ('' if U else f' - {total}u') + ';']
        for i, r in enumerate(regs):
            a = f'a_ + {i * step}u'
            if L:
                out.append(f'{r} = LD{step * 8}({a});')
            else:
                out.append(f'ST{step * 8}({a}, {r});')
        if W:
            out.insert(1, f'c->r[{rn}] = c->r[{rn}] {"+" if U else "-"} {total}u;')
        return Insn('op', '{ ' + ' '.join(out) + ' }', cls='vldm')

    def vfp_mov64(self, w, pc):
        op = bit(w, 20)
        rt2, rt = bits(w, 16, 4), bits(w, 12, 4)
        dbl = bit(w, 8)
        M, vm = bit(w, 5), bits(w, 0, 4)
        if 15 in (rt, rt2) or (op and rt == rt2):
            raise Unsupported('vmov64 regs')
        if bits(w, 6, 2) != 0 or not bit(w, 4):
            raise Unsupported('vmov64 form')
        if dbl:
            d = f'c->d[{self.dreg(vm, M)}]'
            if op:
                return Insn('op', f'{{ uint64_t v_ = {d}; c->r[{rt}] = (uint32_t)v_; c->r[{rt2}] = (uint32_t)(v_ >> 32); }}', cls='vmov')
            return Insn('op', f'{d} = (uint64_t)c->r[{rt2}] << 32 | c->r[{rt}];', cls='vmov')
        m = self.sreg(vm, M)
        if m == 31:
            raise Unsupported('vmov s31,s32')
        if op:
            return Insn('op', f'{{ uint32_t a_ = c->s[{m}], b_ = c->s[{m + 1}]; c->r[{rt}] = a_; c->r[{rt2}] = b_; }}', cls='vmov')
        return Insn('op', f'{{ uint32_t a_ = c->r[{rt}], b_ = c->r[{rt2}]; c->s[{m}] = a_; c->s[{m + 1}] = b_; }}', cls='vmov')

    def vfp_xfer(self, w, pc):
        L = bit(w, 20)
        rt = bits(w, 12, 4)
        if bit(w, 8) == 0:                      # coproc 10: core <-> single, VMRS / VMSR
            opc = bits(w, 21, 3)
            if opc == 0:
                n = self.sreg(bits(w, 16, 4), bit(w, 7))
                if rt == 15:
                    raise Unsupported('vmov pc')
                if L:
                    return Insn('op', f'c->r[{rt}] = c->s[{n}];', cls='vmov')
                return Insn('op', f'c->s[{n}] = c->r[{rt}];', cls='vmov')
            if opc == 7:
                reg = bits(w, 16, 4)
                if reg != 1:
                    if L and reg in (0, 6, 7, 8):
                        raise Unsupported(f'vmrs reg {reg}')
                    raise Unsupported(f'vmsr/vmrs reg {reg}')
                if L:
                    if rt == 15:
                        return Insn('op', '{ uint32_t f_ = c->fpscr; c->n = f_ >> 31; c->z = (f_ >> 30) & 1; '
                                          'c->cf = (f_ >> 29) & 1; c->v = (f_ >> 28) & 1; }', cls='vmrs')
                    return Insn('op', f'c->r[{rt}] = c->fpscr;', cls='vmrs')
                if rt == 15:
                    raise Unsupported('vmsr pc')
                return Insn('op', f'c->fpscr = c->r[{rt}] & 0xFFF7FF9Fu;', cls='vmsr')
            raise Unsupported(f'vfp xfer opc {opc}')
        # coproc 11: scalar <-> core, VDUP
        opc1 = bits(w, 21, 2)
        opc2 = bits(w, 5, 2)
        if rt == 15:
            raise Unsupported('vmov scalar pc')
        if not bit(w, 23) or L:
            d = self.dreg(bits(w, 16, 4), bit(w, 7))
            if L:
                U = bit(w, 23)
                if opc1 & 2:
                    idx = ((opc1 & 1) << 2) | opc2
                    e = f'(uint32_t)({"(uint8_t)" if U else "(int32_t)(int8_t)"}(c->d[{d}] >> {8 * idx}))'
                elif opc2 & 1:
                    idx = ((opc1 & 1) << 1) | (opc2 >> 1)
                    e = f'(uint32_t)({"(uint16_t)" if U else "(int32_t)(int16_t)"}(c->d[{d}] >> {16 * idx}))'
                elif opc2 == 0 and not U:
                    idx = opc1 & 1
                    e = f'(uint32_t)(c->d[{d}] >> {32 * idx})'
                else:
                    raise Unsupported('vmov scalar form')
                return Insn('op', f'c->r[{rt}] = {e};', cls='vmov_scalar')
            if opc1 & 2:
                idx = ((opc1 & 1) << 2) | opc2
                return Insn('op', f'c->b[{d * 8 + idx}] = (uint8_t)c->r[{rt}];', cls='vmov_scalar')
            if opc2 & 1:
                idx = ((opc1 & 1) << 1) | (opc2 >> 1)
                return Insn('op', f'c->h[{d * 4 + idx}] = (uint16_t)c->r[{rt}];', cls='vmov_scalar')
            if opc2 == 0:
                return Insn('op', f'c->s[{d * 2 + (opc1 & 1)}] = c->r[{rt}];', cls='vmov_scalar')
            raise Unsupported('vmov scalar form')
        # VDUP (core)
        B, Q, E = bit(w, 22), bit(w, 21), bit(w, 5)
        d = self.dreg(bits(w, 16, 4), bit(w, 7))
        if Q and d & 1:
            raise Unsupported('vdup q odd')
        if B and E:
            raise Unsupported('vdup size')
        rep = {(0, 0): f'(uint64_t)c->r[{rt}] * 0x100000001ull',
               (0, 1): f'(uint64_t)(uint16_t)c->r[{rt}] * 0x0001000100010001ull',
               (1, 0): f'(uint64_t)(uint8_t)c->r[{rt}] * 0x0101010101010101ull'}[(B, E)]
        code = f'{{ uint64_t v_ = {rep}; c->d[{d}] = v_;' + (f' c->d[{d + 1}] = v_;' if Q else '') + ' }'
        return Insn('op', code, cls='vdup')

    def vfp_dp(self, w, pc):
        dbl = bit(w, 8)
        D, N, Mb = bit(w, 22), bit(w, 7), bit(w, 5)
        vd, vn, vm = bits(w, 12, 4), bits(w, 16, 4), bits(w, 0, 4)
        if dbl:
            d, n, m = self.dreg(vd, D), self.dreg(vn, N), self.dreg(vm, Mb)
            R, T = 'c->d', 'd'
        else:
            d, n, m = self.sreg(vd, D), self.sreg(vn, N), self.sreg(vm, Mb)
            R, T = 'c->s', 's'
        Dd, Dn, Dm = f'{R}[{d}]', f'{R}[{n}]', f'{R}[{m}]'
        FM = 'c->fpscr'
        opc1 = (bit(w, 23) << 2) | bits(w, 20, 2)
        op6 = bit(w, 6)
        neg = f'{T}_neg'

        def emit(expr, cls):
            return Insn('op', f'{Dd} = {expr};', cls=cls)

        if opc1 == 0:      # VMLA / VMLS
            p = f'{T}_mul({Dn}, {Dm}, {FM})'
            if op6:
                p = f'{neg}({p})'
            return emit(f'{T}_add({Dd}, {p}, {FM})', 'vfp_mla')
        if opc1 == 1:      # VNMLS (op 0) / VNMLA (op 1)
            p = f'{T}_mul({Dn}, {Dm}, {FM})'
            if op6:
                p = f'{neg}({p})'
            return emit(f'{T}_add({neg}({Dd}), {p}, {FM})', 'vfp_mla')
        if opc1 == 2:
            e = f'{T}_mul({Dn}, {Dm}, {FM})'
            return emit(f'{neg}({e})' if op6 else e, 'vfp_arith')
        if opc1 == 3:
            return emit(f'{T}_{"sub" if op6 else "add"}({Dn}, {Dm}, {FM})', 'vfp_arith')
        if opc1 == 4:
            if op6:
                raise Unsupported('vdiv op')
            return emit(f'{T}_div({Dn}, {Dm}, {FM})', 'vfp_arith')
        if opc1 == 5:      # VFNMS (op 0): -d + n*m ; VFNMA (op 1): -d - n*m
            a = f'{neg}({Dn})' if op6 else Dn
            return emit(f'{T}_fma({neg}({Dd}), {a}, {Dm}, {FM})', 'vfp_fma')
        if opc1 == 6:      # VFMA (op 0) / VFMS (op 1)
            a = f'{neg}({Dn})' if op6 else Dn
            return emit(f'{T}_fma({Dd}, {a}, {Dm}, {FM})', 'vfp_fma')
        # opc1 == 7: other
        if not op6:        # VMOV immediate
            imm8 = (bits(w, 16, 4) << 4) | bits(w, 0, 4)
            if bits(w, 4, 4) & 0b1010:
                raise Unsupported('vmov imm sbz')
            v = vfp_expand_imm(imm8, dbl)
            return Insn('op', f'{Dd} = {hx64(v) if dbl else hx(v)};', cls='vmov_imm')
        opc2 = bits(w, 16, 4)
        b7 = bit(w, 7)
        if opc2 == 0:
            return emit(f'{T}_abs({Dm})' if b7 else Dm, 'vfp_mov')
        if opc2 == 1:
            return emit(f'{T}_sqrt({Dm}, {FM})' if b7 else f'{neg}({Dm})', 'vfp_unary')
        if opc2 in (2, 3):                    # VCVTB / VCVTT half <-> single
            if dbl:
                raise Unsupported('vcvt half double')
            top = b7
            sd, sm = d, m
            if opc2 == 2:                     # half -> single
                return Insn('op', f'c->s[{sd}] = h_to_s((uint16_t)(c->s[{sm}] >> {16 * top}), {FM});', cls='vcvt_half')
            return Insn('op', f'c->s[{sd}] = (c->s[{sd}] & {hx(0xFFFF if top else 0xFFFF0000)}) | '
                              f'((uint32_t)s_to_h(c->s[{sm}], {FM}) << {16 * top});', cls='vcvt_half')
        if opc2 in (4, 5):                    # VCMP / VCMPE
            other = (hx64(0) if dbl else '0u') if opc2 == 5 else Dm
            if opc2 == 5 and (vm or Mb):
                raise Unsupported('vcmp #0 sbz')
            return Insn('op', f'c->fpscr = (c->fpscr & 0x0FFFFFFFu) | {T}_cmp({Dd}, {other}, {FM});', cls='vcmp')
        if opc2 == 6:                         # VRINTR / VRINTZ
            return emit(f'{T}_rint({Dm}, {FM}, {3 if b7 else 5})', 'vrint')
        if opc2 == 7:
            if not b7:                        # VRINTX
                return emit(f'{T}_rint({Dm}, {FM}, 5)', 'vrint')
            # VCVT between double and single
            if dbl:
                sd = self.sreg(vd, D)
                return Insn('op', f'c->s[{sd}] = d_to_s(c->d[{m}], {FM});', cls='vcvt_fp')
            dd = self.dreg(vd, D)
            return Insn('op', f'c->d[{dd}] = s_to_d(c->s[{m}], {FM});', cls='vcvt_fp')
        if opc2 == 8:                         # VCVT int -> float
            sm = self.sreg(vm, Mb)
            if dbl:
                return Insn('op', f'c->d[{d}] = i_to_d(c->s[{sm}], {b7});', cls='vcvt_int')
            return Insn('op', f'c->s[{d}] = i_to_s(c->s[{sm}], {FM}, {b7});', cls='vcvt_int')
        if opc2 in (12, 13):                  # VCVT / VCVTR float -> int
            sd = self.sreg(vd, D)
            rm = '3' if b7 else f'(int)FP_RM({FM})'
            return Insn('op', f'c->s[{sd}] = {T}_to_i({Dm}, {FM}, {rm}, {opc2 & 1});', cls='vcvt_int')
        if opc2 in (10, 11, 14, 15):          # VCVT fixed point
            U = bit(w, 16)
            sx = bit(w, 7)
            size = 32 if sx else 16
            imm = (bits(w, 0, 4) << 1) | bit(w, 5)
            fbits = size - imm
            if fbits < 0:
                raise Unsupported('vcvt fixed fbits')
            signed = 0 if U else 1
            if opc2 in (10, 11):              # fixed -> float (in place)
                if dbl:
                    return Insn('op', f'c->d[{d}] = fixed_to_d((uint32_t)c->d[{d}], {FM}, {fbits}, {size}, {signed});', cls='vcvt_fixed')
                return Insn('op', f'c->s[{d}] = fixed_to_s(c->s[{d}], {FM}, {fbits}, {size}, {signed});', cls='vcvt_fixed')
            if dbl:
                ext = '(uint64_t)(int64_t)(int32_t)' if signed else '(uint64_t)'   # Sign/ZeroExtend(result, 64)
                return Insn('op', f'c->d[{d}] = {ext}d_to_fixed(c->d[{d}], {FM}, {fbits}, {size}, {signed}, 3);',
                            cls='vcvt_fixed')
            return Insn('op', f'c->s[{d}] = s_to_fixed(c->s[{d}], {FM}, {fbits}, {size}, {signed}, 3);', cls='vcvt_fixed')
        raise Unsupported(f'vfp other opc2={opc2}')

    def vfp_v8(self, w, pc):
        """VSEL, VMAXNM / VMINNM, VRINTA/N/P/M, VCVTA/N/P/M (the unconditional VFP space)."""
        dbl = bit(w, 8)
        D, N, Mb = bit(w, 22), bit(w, 7), bit(w, 5)
        vd, vn, vm = bits(w, 12, 4), bits(w, 16, 4), bits(w, 0, 4)
        if dbl:
            d, n, m = self.dreg(vd, D), self.dreg(vn, N), self.dreg(vm, Mb)
            R, T = 'c->d', 'd'
        else:
            d, n, m = self.sreg(vd, D), self.sreg(vn, N), self.sreg(vm, Mb)
            R, T = 'c->s', 's'
        Dd, Dn, Dm = f'{R}[{d}]', f'{R}[{n}]', f'{R}[{m}]'
        if bit(w, 23) == 0:                  # VSEL
            cc = bits(w, 20, 2)
            cond = {0: 'C_EQ', 1: 'C_VS', 2: 'C_GE', 3: 'C_GT'}[cc]
            return Insn('op', f'{Dd} = {cond} ? {Dn} : {Dm};', cls='vsel')
        if bits(w, 20, 2) == 0:              # VMAXNM / VMINNM
            if bit(w, 6) and False:
                pass
            is_max = 0 if bit(w, 6) else 1
            return Insn('op', f'{Dd} = {T}_maxmin({Dn}, {Dm}, c->fpscr, {is_max}, 1);', cls='vmaxnm')
        if bits(w, 20, 2) == 3 and bits(w, 18, 2) == 2 and bit(w, 6):     # VRINTA/N/P/M
            rmf = bits(w, 16, 2)
            rm = {0: 4, 1: 0, 2: 1, 3: 2}[rmf]
            return Insn('op', f'{Dd} = {T}_rint({Dm}, c->fpscr, {rm});', cls='vrint')
        if bits(w, 20, 2) == 3 and bits(w, 18, 2) == 3 and bit(w, 6):     # VCVTA/N/P/M
            rmf = bits(w, 16, 2)
            rm = {0: 4, 1: 0, 2: 1, 3: 2}[rmf]
            sd = self.sreg(vd, D)
            signed = bit(w, 7)
            return Insn('op', f'c->s[{sd}] = {T}_to_i({Dm}, c->fpscr, {rm}, {signed});', cls='vcvt_int')
        raise Unsupported(f'vfp v8 {w:08x}')
