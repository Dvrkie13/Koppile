// Copyright (c) 2026 Koppile contributors (MIT).
// NEON (Advanced SIMD) helpers for lifted code. Vectors are copied into V128 locals, worked on lane by lane and
// written back, so overlapping source and destination registers behave as on hardware. Saturation sets FPSCR.QC.
#pragma once

typedef union {
    uint64_t d[2];
    uint8_t u8[16]; int8_t s8[16];
    uint16_t u16[8]; int16_t s16[8];
    uint32_t u32[4]; int32_t s32[4];
    uint64_t u64[2]; int64_t s64[2];
} V128;

#define VLD(c, r, q) ((V128){.d = {(c)->d[(r)], (q) ? (c)->d[(r) + 1] : 0}})
#define VST(c, r, q, v) do { V128 t_ = (v); (c)->d[(r)] = t_.d[0]; if (q) (c)->d[(r) + 1] = t_.d[1]; } while (0)
#define QC_SET(c) ((c)->fpscr |= 0x08000000u)

typedef __int128 i128;

static inline uint64_t nsat(i128 x, int e, int sgn, int *qc) {
    if (sgn) {
        i128 hi = ((i128)1 << (e - 1)) - 1, lo = -((i128)1 << (e - 1));
        if (x > hi) { *qc = 1; x = hi; } else if (x < lo) { *qc = 1; x = lo; }
    } else {
        i128 hi = ((i128)1 << e) - 1;
        if (x > hi) { *qc = 1; x = hi; } else if (x < 0) { *qc = 1; x = 0; }
    }
    return (uint64_t)x;
}
static inline uint64_t nmask(int e) { return e == 64 ? ~0ull : (1ull << e) - 1; }
static inline int64_t nsx(uint64_t v, int e) { return e == 64 ? (int64_t)v : (int64_t)(v << (64 - e)) >> (64 - e); }

// VSHL / VRSHL / VQSHL / VQRSHL by register: shift = signed low byte of the shift lane
static inline uint64_t nshl(uint64_t v, int sh, int e, int sgn, int rnd, int sat, int *qc) {
    i128 x = sgn ? (i128)nsx(v, e) : (i128)(v & nmask(e));
    i128 r;
    if (sh >= 0) {
        if (sh >= 127) r = x ? (x > 0 ? ((i128)1 << 126) : -((i128)1 << 126)) : 0;
        else r = x * ((i128)1 << sh);
        if (sh >= 64 && x) r = x > 0 ? ((i128)1 << 100) : -((i128)1 << 100);   // far out of range either way
    } else {
        int s = -sh;
        if (s > 100) s = 100;
        i128 add = rnd ? ((i128)1 << (s - 1)) : 0;
        r = (x + add) >> s;
    }
    if (sat) return nsat(r, e, sgn, qc) & nmask(e);
    return (uint64_t)r & nmask(e);
}

// VQDMULH / VQRDMULH
static inline uint64_t nqdmulh(uint64_t a, uint64_t b, int e, int rnd, int *qc) {
    i128 p = (i128)nsx(a, e) * nsx(b, e) * 2 + (rnd ? ((i128)1 << (e - 1)) : 0);
    return nsat(p >> e, e, 1, qc) & nmask(e);
}

// polynomial multiply (VMUL.P8 / VMULL.P8 / VMULL.P64)
static inline uint64_t pmul(uint64_t a, uint64_t b, int e) {
    uint64_t r = 0;
    for (int i = 0; i < e; i++) if ((b >> i) & 1) r ^= a << i;
    return r;
}
static inline void pmul64(uint64_t a, uint64_t b, uint64_t *lo, uint64_t *hi) {
    uint64_t l = 0, h = 0;
    for (int i = 0; i < 64; i++)
        if ((b >> i) & 1) { l ^= a << i; if (i) h ^= a >> (64 - i); }
    *lo = l; *hi = h;
}

static inline uint32_t ncls(uint64_t v, int e) {
    int64_t s = nsx(v, e);
    uint64_t x = (uint64_t)(s ^ (s >> 63)) & nmask(e);
    int n = 0;
    for (int i = e - 2; i >= 0 && !((x >> i) & 1); i--) n++;
    return (uint32_t)n;
}
static inline uint32_t nclz(uint64_t v, int e) {
    v &= nmask(e);
    int n = 0;
    for (int i = e - 1; i >= 0 && !((v >> i) & 1); i--) n++;
    return (uint32_t)n;
}
