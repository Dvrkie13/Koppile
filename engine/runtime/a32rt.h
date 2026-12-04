// Copyright (c) 2026 Koppile contributors (MIT).
// A32 integer helpers for lifted code: flag-setting arithmetic, shifts with carry-out, saturation, the media
// (parallel add/sub, packing, reversal) instructions. Written from the Arm Architecture Reference Manual's
// pseudocode; checked against Unicorn by engine/tests/difftest.py.
#pragma once

static inline void setnz(Cpu *c, uint32_t r) { c->n = r >> 31; c->z = r == 0; }

static inline uint32_t adds32(Cpu *c, uint32_t a, uint32_t b) {
    uint32_t r = a + b;
    c->n = r >> 31; c->z = r == 0; c->cf = r < a; c->v = ((a ^ r) & (b ^ r)) >> 31;
    return r;
}
static inline uint32_t subs32(Cpu *c, uint32_t a, uint32_t b) {
    uint32_t r = a - b;
    c->n = r >> 31; c->z = r == 0; c->cf = a >= b; c->v = ((a ^ b) & (a ^ r)) >> 31;
    return r;
}
static inline uint32_t adcs32(Cpu *c, uint32_t a, uint32_t b) {
    uint64_t u = (uint64_t)a + b + c->cf;
    uint32_t r = (uint32_t)u;
    c->n = r >> 31; c->z = r == 0; c->cf = (uint8_t)(u >> 32); c->v = ((a ^ r) & (b ^ r)) >> 31;
    return r;
}
static inline uint32_t sbcs32(Cpu *c, uint32_t a, uint32_t b) { return adcs32(c, a, ~b); }
static inline uint32_t logic32(Cpu *c, uint32_t r) { c->n = r >> 31; c->z = r == 0; return r; }

// ---- shifts by register (amount = low byte of Rs); the _c forms also set the shifter carry-out
static inline uint32_t sh_lsl(uint32_t v, uint32_t s) { s &= 0xFF; return s >= 32 ? 0 : v << s; }
static inline uint32_t sh_lsr(uint32_t v, uint32_t s) { s &= 0xFF; return s >= 32 ? 0 : v >> s; }
static inline uint32_t sh_asr(uint32_t v, uint32_t s) { s &= 0xFF; return (uint32_t)((int32_t)v >> (s >= 32 ? 31 : s)); }
static inline uint32_t sh_ror(uint32_t v, uint32_t s) { s &= 31; return s ? (v >> s) | (v << (32 - s)) : v; }
static inline uint32_t sh_lsl_c(Cpu *c, uint32_t v, uint32_t s) {
    s &= 0xFF;
    if (s == 0) return v;
    if (s < 32) { c->cf = (v >> (32 - s)) & 1; return v << s; }
    c->cf = s == 32 ? (v & 1) : 0;
    return 0;
}
static inline uint32_t sh_lsr_c(Cpu *c, uint32_t v, uint32_t s) {
    s &= 0xFF;
    if (s == 0) return v;
    if (s < 32) { c->cf = (v >> (s - 1)) & 1; return v >> s; }
    c->cf = s == 32 ? (v >> 31) : 0;
    return 0;
}
static inline uint32_t sh_asr_c(Cpu *c, uint32_t v, uint32_t s) {
    s &= 0xFF;
    if (s == 0) return v;
    if (s < 32) { c->cf = ((int32_t)v >> (s - 1)) & 1; return (uint32_t)((int32_t)v >> s); }
    c->cf = v >> 31;
    return (uint32_t)((int32_t)v >> 31);
}
static inline uint32_t sh_ror_c(Cpu *c, uint32_t v, uint32_t s) {
    s &= 0xFF;
    if (s == 0) return v;
    s &= 31;
    uint32_t r = s ? (v >> s) | (v << (32 - s)) : v;
    c->cf = r >> 31;
    return r;
}
#define ROR32(v, r) ((uint32_t)(v) >> ((r) & 31) | (uint32_t)(v) << ((32 - ((r) & 31)) & 31))

// ---- saturation
static inline int32_t sat_s(Cpu *c, int64_t v, int bits) {       // signed to `bits` (1..32)
    int64_t hi = (1ll << (bits - 1)) - 1, lo = -(1ll << (bits - 1));
    if (v > hi) { c->q = 1; return (int32_t)hi; }
    if (v < lo) { c->q = 1; return (int32_t)lo; }
    return (int32_t)v;
}
static inline uint32_t sat_u(Cpu *c, int64_t v, int bits) {      // unsigned to `bits` (0..31)
    int64_t hi = (1ll << bits) - 1;
    if (v > hi) { c->q = 1; return (uint32_t)hi; }
    if (v < 0) { c->q = 1; return 0; }
    return (uint32_t)v;
}
static inline uint32_t qadd32(Cpu *c, uint32_t a, uint32_t b) { return (uint32_t)sat_s(c, (int64_t)(int32_t)a + (int32_t)b, 32); }
static inline uint32_t qsub32(Cpu *c, uint32_t a, uint32_t b) { return (uint32_t)sat_s(c, (int64_t)(int32_t)a - (int32_t)b, 32); }
static inline uint32_t qdadd32(Cpu *c, uint32_t a, uint32_t b) {
    uint32_t d = (uint32_t)sat_s(c, 2 * (int64_t)(int32_t)b, 32);
    return (uint32_t)sat_s(c, (int64_t)(int32_t)a + (int32_t)d, 32);
}
static inline uint32_t qdsub32(Cpu *c, uint32_t a, uint32_t b) {
    uint32_t d = (uint32_t)sat_s(c, 2 * (int64_t)(int32_t)b, 32);
    return (uint32_t)sat_s(c, (int64_t)(int32_t)a - (int32_t)d, 32);
}
static inline uint32_t ssat16(Cpu *c, uint32_t v, int bits) {
    uint32_t lo = (uint16_t)sat_s(c, (int16_t)v, bits), hi = (uint16_t)sat_s(c, (int16_t)(v >> 16), bits);
    return lo | hi << 16;
}
static inline uint32_t usat16(Cpu *c, uint32_t v, int bits) {
    uint32_t lo = (uint16_t)sat_u(c, (int16_t)v, bits), hi = (uint16_t)sat_u(c, (int16_t)(v >> 16), bits);
    return lo | hi << 16;
}

// ---- bit ops
static inline uint32_t clz32(uint32_t v) { return v ? (uint32_t)__builtin_clz(v) : 32; }
static inline uint32_t rbit32(uint32_t v) { return __builtin_bitreverse32(v); }
static inline uint32_t rev16(uint32_t v) { return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu); }
static inline uint32_t revsh(uint32_t v) { return (uint32_t)(int32_t)(int16_t)(((v & 0xFF) << 8) | ((v >> 8) & 0xFF)); }
static inline uint32_t udiv32(uint32_t a, uint32_t b) { return b ? a / b : 0; }
static inline uint32_t sdiv32(uint32_t a, uint32_t b) {
    if (!b) return 0;
    if ((int32_t)a == INT32_MIN && (int32_t)b == -1) return a;
    return (uint32_t)((int32_t)a / (int32_t)b);
}
static inline uint32_t sel_ge(Cpu *c, uint32_t a, uint32_t b) {
    uint32_t r = 0;
    for (int i = 0; i < 4; i++) r |= ((c->ge >> i) & 1 ? a : b) & (0xFFu << (8 * i));
    return r;
}
static inline uint32_t usad8(uint32_t a, uint32_t b) {
    uint32_t s = 0;
    for (int i = 0; i < 32; i += 8) {
        int d = (int)((a >> i) & 0xFF) - (int)((b >> i) & 0xFF);
        s += (uint32_t)(d < 0 ? -d : d);
    }
    return s;
}

// ---- halfword multiplies
static inline uint32_t smla_q(Cpu *c, int32_t prod, uint32_t acc) {          // SMLAxy, SMLAWy: Q on overflow
    int64_t r = (int64_t)prod + (int32_t)acc;
    if (r != (int32_t)r) c->q = 1;
    return (uint32_t)r;
}
static inline uint32_t add_q(Cpu *c, uint32_t a, uint32_t b) {               // SMLAD and friends: Q on overflow
    int64_t r = (int64_t)(int32_t)a + (int32_t)b;
    if (r != (int32_t)r) c->q = 1;
    return (uint32_t)r;
}

// ---- parallel add/subtract (ADD16, ASX, SAX, SUB16, ADD8, SUB8 with prefixes S, Q, SH, U, UQ, UH)
// op: 0 ADD16, 1 ASX, 2 SAX, 3 SUB16, 4 ADD8, 7 SUB8 (the encoding's op2 field)
static inline uint32_t par_addsub(Cpu *c, int op, int sgn, int mode, uint32_t a, uint32_t b) {
    // mode: 0 plain (sets GE), 1 saturating, 2 halving
    int lanes = op >= 4 ? 4 : 2, w = op >= 4 ? 8 : 16;
    uint32_t mask = (1u << w) - 1, r = 0;
    uint8_t ge = 0;
    for (int i = 0; i < lanes; i++) {
        int64_t x, y, s;
        int sh = i * w;
        int bsh = sh;
        int add;
        if (op == 1) { bsh = i ? 0 : 16; add = i == 1; }        // ASX: lo = a.lo - b.hi, hi = a.hi + b.lo
        else if (op == 2) { bsh = i ? 0 : 16; add = i == 0; }   // SAX: lo = a.lo + b.hi, hi = a.hi - b.lo
        else add = op == 0 || op == 4;
        if (sgn) {
            x = w == 16 ? (int16_t)(a >> sh) : (int8_t)(a >> sh);
            y = w == 16 ? (int16_t)(b >> bsh) : (int8_t)(b >> bsh);
        } else {
            x = (a >> sh) & mask;
            y = (b >> bsh) & mask;
        }
        s = add ? x + y : x - y;
        int64_t out;
        if (mode == 1) {
            int64_t hi = sgn ? (1ll << (w - 1)) - 1 : (int64_t)mask, lo = sgn ? -(1ll << (w - 1)) : 0;
            out = s > hi ? hi : s < lo ? lo : s;
        } else if (mode == 2) {
            out = s >> 1;
        } else {
            out = s;
            int g = sgn ? s >= 0 : (add ? s >= (int64_t)(mask + 1) : s >= 0);
            if (g) ge |= (w == 16 ? 3 : 1) << (w == 16 ? i * 2 : i);
        }
        r |= ((uint32_t)out & mask) << sh;
    }
    if (mode == 0) c->ge = ge;
    return r;
}

// ---- extend-and-add (SXTAB16 / UXTB16 and friends)
static inline uint32_t xtb16(uint32_t v, int sgn) {
    uint32_t lo = sgn ? (uint32_t)(int32_t)(int8_t)v : (v & 0xFF);
    uint32_t hi = sgn ? (uint32_t)(int32_t)(int8_t)(v >> 16) : ((v >> 16) & 0xFF);
    return (lo & 0xFFFF) | (hi << 16);
}
static inline uint32_t xtab16(uint32_t a, uint32_t v, int sgn) {
    uint32_t x = xtb16(v, sgn);
    return ((a + x) & 0xFFFF) | (((a >> 16) + (x >> 16)) << 16);
}

// ---- CRC32 / CRC32C (bit-reflected, as the Arm instructions define them)
static inline uint32_t crc32_bits(uint32_t acc, uint32_t val, int nbytes, uint32_t poly) {
    acc ^= val;
    for (int i = 0; i < nbytes * 8; i++) acc = (acc >> 1) ^ (poly & (0u - (acc & 1)));
    return acc;
}
#define CRC32(acc, v, n)  crc32_bits(acc, v, n, 0xEDB88320u)
#define CRC32C(acc, v, n) crc32_bits(acc, v, n, 0x82F63B78u)

// ---- APSR as MRS sees it
static inline uint32_t apsr_get(Cpu *c) {
    return (uint32_t)c->n << 31 | (uint32_t)c->z << 30 | (uint32_t)c->cf << 29 | (uint32_t)c->v << 28 |
           (uint32_t)c->q << 27 | (uint32_t)(c->ge & 15) << 16 | 0x10;   // 0x10: user mode
}
static inline void apsr_set(Cpu *c, uint32_t v, int nzcvq, int g) {
    if (nzcvq) { c->n = v >> 31; c->z = (v >> 30) & 1; c->cf = (v >> 29) & 1; c->v = (v >> 28) & 1; c->q = (v >> 27) & 1; }
    if (g) c->ge = (v >> 16) & 15;
}

#include "a32fp.h"
#include "a32neon.h"
