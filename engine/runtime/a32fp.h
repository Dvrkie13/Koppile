// Copyright (c) 2026 Koppile contributors (MIT).
// VFP / NEON floating point matching the Switch CPU (Cortex-A57, AArch32): Arm NaN propagation (signalling NaNs
// first, then the first operand), the default NaN, flush-to-zero, saturating conversions and the reciprocal
// estimates. Values travel as raw bits (uint32_t / uint64_t) so the host never rewrites a NaN. `m` is the FPSCR the
// operation uses: the guest's for VFP, FP_STD (flush-to-zero, default NaN, round to nearest) for NEON.
// Written from the Arm Architecture Reference Manual's pseudocode; checked against Unicorn (engine/tests/difftest.py).
// Not modelled: the cumulative exception flags (FPSCR bits 0-7) and flushing by the unrounded result.
#pragma once
#include <math.h>
#include <fenv.h>

#define FP_FZ (1u << 24)
#define FP_DN (1u << 25)
#define FP_AHP (1u << 26)
#define FP_RM(m) (((m) >> 22) & 3)
#define FP_STD (FP_FZ | FP_DN)

static inline float u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline double u2d(uint64_t u) { double f; memcpy(&f, &u, 8); return f; }
static inline uint64_t d2u(double f) { uint64_t u; memcpy(&u, &f, 8); return u; }

// ---- classification
static inline int s_nan(uint32_t a) { return (a & 0x7FFFFFFFu) > 0x7F800000u; }
static inline int s_snan(uint32_t a) { return s_nan(a) && !(a & 0x00400000u); }
static inline int s_den(uint32_t a) { return (a & 0x7F800000u) == 0 && (a & 0x007FFFFFu); }
static inline int d_nan(uint64_t a) { return (a & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull; }
static inline int d_snan(uint64_t a) { return d_nan(a) && !(a & 0x0008000000000000ull); }
static inline int d_den(uint64_t a) { return (a & 0x7FF0000000000000ull) == 0 && (a & 0x000FFFFFFFFFFFFFull); }
#define S_DNAN 0x7FC00000u
#define D_DNAN 0x7FF8000000000000ull

static inline uint32_t s_fzin(uint32_t a, uint32_t m) { return ((m & FP_FZ) && s_den(a)) ? (a & 0x80000000u) : a; }
static inline uint64_t d_fzin(uint64_t a, uint32_t m) { return ((m & FP_FZ) && d_den(a)) ? (a & 0x8000000000000000ull) : a; }

static inline uint32_t s_qnan(uint32_t a, uint32_t m) { return (m & FP_DN) ? S_DNAN : (a | 0x00400000u); }
static inline uint64_t d_qnan(uint64_t a, uint32_t m) { return (m & FP_DN) ? D_DNAN : (a | 0x0008000000000000ull); }
static inline uint32_t s_nan2(uint32_t a, uint32_t b, uint32_t m) {
    uint32_t r = s_snan(a) ? a : s_snan(b) ? b : s_nan(a) ? a : b;
    return s_qnan(r, m);
}
static inline uint64_t d_nan2(uint64_t a, uint64_t b, uint32_t m) {
    uint64_t r = d_snan(a) ? a : d_snan(b) ? b : d_nan(a) ? a : b;
    return d_qnan(r, m);
}
static inline uint32_t s_nan3(uint32_t a, uint32_t b, uint32_t c3, uint32_t m) {
    uint32_t r = s_snan(a) ? a : s_snan(b) ? b : s_snan(c3) ? c3 : s_nan(a) ? a : s_nan(b) ? b : c3;
    return s_qnan(r, m);
}
static inline uint64_t d_nan3(uint64_t a, uint64_t b, uint64_t c3, uint32_t m) {
    uint64_t r = d_snan(a) ? a : d_snan(b) ? b : d_snan(c3) ? c3 : d_nan(a) ? a : d_nan(b) ? b : c3;
    return d_qnan(r, m);
}
// a result of an operation on non-NaN inputs: NaN = invalid (default NaN); flush a denormal result under FZ
static inline uint32_t s_res(uint32_t r, uint32_t m) {
    if (s_nan(r)) return S_DNAN;
    return ((m & FP_FZ) && s_den(r)) ? (r & 0x80000000u) : r;
}
static inline uint64_t d_res(uint64_t r, uint32_t m) {
    if (d_nan(r)) return D_DNAN;
    return ((m & FP_FZ) && d_den(r)) ? (r & 0x8000000000000000ull) : r;
}

// Rounding other than to nearest is rare: the host's rounding mode is switched around the operation.
static const int fp_host_rm[4] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
#define FP_WITH_RM(m, stmt)                                                                         \
    do {                                                                                            \
        if (__builtin_expect(FP_RM(m) != 0, 0)) {                                                   \
            int old_ = fegetround(); fesetround(fp_host_rm[FP_RM(m)]); stmt; fesetround(old_);      \
        } else { stmt; }                                                                            \
    } while (0)

// Flush-to-zero looks at the result before rounding: an exact result just below the smallest normal number that rounds
// up to it is still flushed to zero. So when FZ is on and the rounded result is exactly +-smallest normal, the exact
// result is checked. Singles: the operation in double is exact (add, sub, mul) or close enough (div, fma). Doubles: the
// rounding error's sign, from an error-free transformation, says which side of the rounded value the exact one is.
#define S_MIN_NORMAL 0x00800000u
#define D_MIN_NORMAL 0x0010000000000000ull
static inline int d_err_below(double r, double err) { return err != 0 && ((r > 0) != (err > 0)); }
static inline int s_tiny_add(float x, float y) { return fabs((double)x + (double)y) < 0x1p-126; }
static inline int s_tiny_sub(float x, float y) { return fabs((double)x - (double)y) < 0x1p-126; }
static inline int s_tiny_mul(float x, float y) { return fabs((double)x * (double)y) < 0x1p-126; }
static inline int s_tiny_div(float x, float y) { return fabs((double)x / (double)y) < 0x1p-126; }
static inline int d_tiny_add(double x, double y, double r) {
    double bb = r - x, e = (x - (r - bb)) + (y - bb);          // TwoSum: x + y == r + e exactly
    return d_err_below(r, e);
}
static inline int d_tiny_sub(double x, double y, double r) { return d_tiny_add(x, -y, r); }
static inline int d_tiny_mul(double x, double y, double r) { return d_err_below(r, __builtin_fma(x, y, -r)); }
static inline int d_tiny_div(double x, double y, double r) {
    double rem = __builtin_fma(-r, y, x);                       // x - r*y exactly; the quotient's error is rem / y
    return rem != 0 && d_err_below(r, (rem > 0) == (y > 0) ? 1.0 : -1.0);
}

#define FP_BIN(name, expr)                                                                          \
    static inline uint32_t s_##name(uint32_t a, uint32_t b, uint32_t m) {                           \
        a = s_fzin(a, m); b = s_fzin(b, m);                                                         \
        if (__builtin_expect(s_nan(a) || s_nan(b), 0)) return s_nan2(a, b, m);                      \
        float x = u2f(a), y = u2f(b); float r;                                             \
        FP_WITH_RM(m, r = (expr));                                                                  \
        if (__builtin_expect((m & FP_FZ) && (f2u(r) & 0x7FFFFFFFu) == S_MIN_NORMAL, 0) &&           \
            s_tiny_##name(x, y))                                                                    \
            return f2u(r) & 0x80000000u;                                                            \
        return s_res(f2u(r), m);                                                                    \
    }                                                                                               \
    static inline uint64_t d_##name(uint64_t a, uint64_t b, uint32_t m) {                           \
        a = d_fzin(a, m); b = d_fzin(b, m);                                                         \
        if (__builtin_expect(d_nan(a) || d_nan(b), 0)) return d_nan2(a, b, m);                      \
        double x = u2d(a), y = u2d(b); double r;                                           \
        FP_WITH_RM(m, r = (expr));                                                                  \
        if (__builtin_expect((m & FP_FZ) && (d2u(r) & 0x7FFFFFFFFFFFFFFFull) == D_MIN_NORMAL, 0) && \
            d_tiny_##name(x, y, r))                                                                 \
            return d2u(r) & 0x8000000000000000ull;                                                  \
        return d_res(d2u(r), m);                                                                    \
    }
FP_BIN(add, x + y)
FP_BIN(sub, x - y)
FP_BIN(mul, x * y)
FP_BIN(div, x / y)

static inline uint32_t s_neg(uint32_t a) { return a ^ 0x80000000u; }
static inline uint64_t d_neg(uint64_t a) { return a ^ 0x8000000000000000ull; }
static inline uint32_t s_abs(uint32_t a) { return a & 0x7FFFFFFFu; }
static inline uint64_t d_abs(uint64_t a) { return a & 0x7FFFFFFFFFFFFFFFull; }

static inline uint32_t s_sqrt(uint32_t a, uint32_t m) {
    a = s_fzin(a, m);
    if (s_nan(a)) return s_qnan(a, m);
    float x = u2f(a); float r;
    FP_WITH_RM(m, r = sqrtf(x));
    return s_res(f2u(r), m);
}
static inline uint64_t d_sqrt(uint64_t a, uint32_t m) {
    a = d_fzin(a, m);
    if (d_nan(a)) return d_qnan(a, m);
    double x = u2d(a); double r;
    FP_WITH_RM(m, r = sqrt(x));
    return d_res(d2u(r), m);
}

// fused multiply-add: addend + a*b, one rounding (VFMA and friends; operands already negated by the caller)
static inline uint32_t s_fma(uint32_t addend, uint32_t a, uint32_t b, uint32_t m) {
    addend = s_fzin(addend, m); a = s_fzin(a, m); b = s_fzin(b, m);
    int inf_zero = ((a & 0x7FFFFFFFu) == 0x7F800000u && (b & 0x7FFFFFFFu) == 0) ||
                   ((b & 0x7FFFFFFFu) == 0x7F800000u && (a & 0x7FFFFFFFu) == 0);
    if (__builtin_expect(s_nan(addend) || s_nan(a) || s_nan(b), 0)) {
        if (!s_snan(addend) && s_nan(addend) && inf_zero) return S_DNAN;
        return s_nan3(addend, a, b, m);
    }
    float x = u2f(a), y = u2f(b), z = u2f(addend); float r;
    FP_WITH_RM(m, r = __builtin_fmaf(x, y, z));
    if (__builtin_expect((m & FP_FZ) && (f2u(r) & 0x7FFFFFFFu) == S_MIN_NORMAL, 0) &&
        fabs(__builtin_fma((double)x, (double)y, (double)z)) < 0x1p-126)
        return f2u(r) & 0x80000000u;
    return s_res(f2u(r), m);
}
static inline uint64_t d_fma(uint64_t addend, uint64_t a, uint64_t b, uint32_t m) {
    addend = d_fzin(addend, m); a = d_fzin(a, m); b = d_fzin(b, m);
    int inf_zero = ((a & 0x7FFFFFFFFFFFFFFFull) == 0x7FF0000000000000ull && (b & 0x7FFFFFFFFFFFFFFFull) == 0) ||
                   ((b & 0x7FFFFFFFFFFFFFFFull) == 0x7FF0000000000000ull && (a & 0x7FFFFFFFFFFFFFFFull) == 0);
    if (__builtin_expect(d_nan(addend) || d_nan(a) || d_nan(b), 0)) {
        if (!d_snan(addend) && d_nan(addend) && inf_zero) return D_DNAN;
        return d_nan3(addend, a, b, m);
    }
    double x = u2d(a), y = u2d(b), z = u2d(addend); double r;
    FP_WITH_RM(m, r = __builtin_fma(x, y, z));
    return d_res(d2u(r), m);
}

// ---- compare: returns FPSCR NZCV in bits 31..28 (VCMP / VCMPE; the E only changes exception flags)
static inline uint32_t s_cmp(uint32_t a, uint32_t b, uint32_t m) {
    a = s_fzin(a, m); b = s_fzin(b, m);
    if (s_nan(a) || s_nan(b)) return 0x30000000u;
    float x = u2f(a), y = u2f(b);
    return x == y ? 0x60000000u : x < y ? 0x80000000u : 0x20000000u;
}
static inline uint32_t d_cmp(uint64_t a, uint64_t b, uint32_t m) {
    a = d_fzin(a, m); b = d_fzin(b, m);
    if (d_nan(a) || d_nan(b)) return 0x30000000u;
    double x = u2d(a), y = u2d(b);
    return x == y ? 0x60000000u : x < y ? 0x80000000u : 0x20000000u;
}

// ---- max / min (NEON VMAX/VMIN: NaN wins) and maxNum / minNum (VMAXNM / VMINNM: a quiet NaN loses)
static inline uint32_t s_maxmin(uint32_t a, uint32_t b, uint32_t m, int is_max, int num) {
    a = s_fzin(a, m); b = s_fzin(b, m);
    if (num) {
        if (s_nan(a) && !s_snan(a) && !s_nan(b)) a = is_max ? 0xFF800000u : 0x7F800000u;
        else if (s_nan(b) && !s_snan(b) && !s_nan(a)) b = is_max ? 0xFF800000u : 0x7F800000u;
    }
    if (s_nan(a) || s_nan(b)) return s_nan2(a, b, m);
    float x = u2f(a), y = u2f(b);
    uint32_t r;
    if (x == y && x == 0) r = is_max ? (a & b) : (a | b);       // +0 beats -0 for max, -0 for min
    else r = (is_max ? x > y : x < y) ? a : b;
    return s_res(r, m);
}
static inline uint64_t d_maxmin(uint64_t a, uint64_t b, uint32_t m, int is_max, int num) {
    a = d_fzin(a, m); b = d_fzin(b, m);
    if (num) {
        if (d_nan(a) && !d_snan(a) && !d_nan(b)) a = is_max ? 0xFFF0000000000000ull : 0x7FF0000000000000ull;
        else if (d_nan(b) && !d_snan(b) && !d_nan(a)) b = is_max ? 0xFFF0000000000000ull : 0x7FF0000000000000ull;
    }
    if (d_nan(a) || d_nan(b)) return d_nan2(a, b, m);
    double x = u2d(a), y = u2d(b);
    uint64_t r;
    if (x == y && x == 0) r = is_max ? (a & b) : (a | b);
    else r = (is_max ? x > y : x < y) ? a : b;
    return d_res(r, m);
}

// ---- precision conversion
static inline uint64_t s_to_d(uint32_t a, uint32_t m) {
    a = s_fzin(a, m);
    if (s_nan(a)) {
        if (m & FP_DN) return D_DNAN;
        return ((uint64_t)(a >> 31) << 63) | 0x7FF8000000000000ull | ((uint64_t)(a & 0x003FFFFFu) << 29);
    }
    return d2u((double)u2f(a));
}
static inline uint32_t d_to_s(uint64_t a, uint32_t m) {
    a = d_fzin(a, m);
    if (d_nan(a)) {
        if (m & FP_DN) return S_DNAN;
        return (uint32_t)(a >> 63) << 31 | 0x7FC00000u | (uint32_t)((a >> 29) & 0x003FFFFFu);
    }
    double x = u2d(a); float r;
    if ((m & FP_FZ) && x != 0 && fabs(x) < 0x1p-126)    // Arm flushes on the value before rounding
        return (uint32_t)(a >> 63) << 31;
    FP_WITH_RM(m, r = (float)x);
    return s_res(f2u(r), m);
}

// ---- integer conversion. rm: 0 nearest-even, 1 +inf, 2 -inf, 3 zero, 4 nearest-away
static inline double fp_round_rm(double x, int rm) {
    switch (rm) {
    case 0: return __builtin_roundeven(x);
    case 1: return ceil(x);
    case 2: return floor(x);
    case 3: return trunc(x);
    default: return round(x);
    }
}
static inline uint32_t fp_to_int(double x, int rm, int is_signed) {        // x: not NaN
    double r = fp_round_rm(x, rm);
    if (is_signed) {
        if (r >= 2147483648.0) return 0x7FFFFFFFu;
        if (r < -2147483648.0) return 0x80000000u;
        return (uint32_t)(int32_t)r;
    }
    if (r >= 4294967296.0) return 0xFFFFFFFFu;
    if (r < 0) return 0;
    return (uint32_t)r;
}
static inline uint32_t s_to_i(uint32_t a, uint32_t m, int rm, int is_signed) {
    a = s_fzin(a, m);
    if (s_nan(a)) return 0;
    return fp_to_int(u2f(a), rm, is_signed);
}
static inline uint32_t d_to_i(uint64_t a, uint32_t m, int rm, int is_signed) {
    a = d_fzin(a, m);
    if (d_nan(a)) return 0;
    return fp_to_int(u2d(a), rm, is_signed);
}
static inline uint32_t i_to_s(uint32_t v, uint32_t m, int is_signed) {
    float r;
    FP_WITH_RM(m, r = is_signed ? (float)(int32_t)v : (float)v);
    return s_res(f2u(r), m);
}
static inline uint64_t i_to_d(uint32_t v, int is_signed) { return d2u(is_signed ? (double)(int32_t)v : (double)v); }

// fixed point (VCVT with fraction bits): to fixed rounds toward zero, saturating to `size` bits
static inline uint32_t fp_to_fixed(double x, int fbits, int size, int is_signed, int rm) {
    double r = fp_round_rm(ldexp(x, fbits), rm);
    if (is_signed) {
        double hi = ldexp(1.0, size - 1) - 1, lo = -ldexp(1.0, size - 1);
        if (r > hi) r = hi;
        if (r < lo) r = lo;
        return (uint32_t)(int32_t)(int64_t)r;     // a 16-bit result comes back sign-extended (SignExtend(result, 32))
    }
    double hi = ldexp(1.0, size) - 1;
    if (r > hi) r = hi;
    if (r < 0) r = 0;
    return (uint32_t)(uint64_t)r;
}
static inline uint32_t s_to_fixed(uint32_t a, uint32_t m, int fbits, int size, int is_signed, int rm) {
    a = s_fzin(a, m);
    if (s_nan(a)) return 0;
    return fp_to_fixed(u2f(a), fbits, size, is_signed, rm);
}
static inline uint32_t d_to_fixed(uint64_t a, uint32_t m, int fbits, int size, int is_signed, int rm) {
    a = d_fzin(a, m);
    if (d_nan(a)) return 0;
    return fp_to_fixed(u2d(a), fbits, size, is_signed, rm);
}
static inline int64_t fixed_src(uint32_t v, int size, int is_signed) {
    if (size == 16) return is_signed ? (int64_t)(int16_t)v : (int64_t)(uint16_t)v;
    return is_signed ? (int64_t)(int32_t)v : (int64_t)v;
}
static inline uint32_t fixed_to_s(uint32_t v, uint32_t m, int fbits, int size, int is_signed) {
    double x = ldexp((double)fixed_src(v, size, is_signed), -fbits);   // exact (at most 32 significant bits)
    float r;
    FP_WITH_RM(m, r = (float)x);
    return s_res(f2u(r), m);
}
static inline uint64_t fixed_to_d(uint32_t v, uint32_t m, int fbits, int size, int is_signed) {
    (void)m;
    return d2u(ldexp((double)fixed_src(v, size, is_signed), -fbits));
}

// ---- round to integral (VRINT*): rm as above; 5 = the FPSCR's mode
static inline uint32_t s_rint(uint32_t a, uint32_t m, int rm) {
    a = s_fzin(a, m);
    if (s_nan(a)) return s_qnan(a, m);
    if (rm == 5) rm = (int[]){0, 1, 2, 3}[FP_RM(m)];
    float x = u2f(a);
    if (isinf(x) || x == 0) return a;
    float r = (float)fp_round_rm(x, rm);
    if (r == 0) return (a & 0x80000000u);                         // keep the sign of a value rounded to zero
    return f2u(r);
}
static inline uint64_t d_rint(uint64_t a, uint32_t m, int rm) {
    a = d_fzin(a, m);
    if (d_nan(a)) return d_qnan(a, m);
    if (rm == 5) rm = (int[]){0, 1, 2, 3}[FP_RM(m)];
    double x = u2d(a);
    if (isinf(x) || x == 0) return a;
    double r = fp_round_rm(x, rm);
    if (r == 0) return (a & 0x8000000000000000ull);
    return d2u(r);
}

// ---- half precision (VCVTB / VCVTT, NEON VCVT.F16.F32)
static inline uint32_t h_to_s(uint16_t h, uint32_t m) {
    uint32_t sign = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31, f = h & 0x3FF;
    if (e == 31 && !(m & FP_AHP)) {
        if (!f) return sign | 0x7F800000u;
        if (m & FP_DN) return S_DNAN;
        return sign | 0x7FC00000u | (f << 13);
    }
    if (e == 0) {
        if (!f) return sign;
        if (m & FP_FZ) {}                     // half denormals are never flushed (FZ16 is AArch64 only)
        float v = ldexpf((float)f, -24);
        return sign | f2u(v);
    }
    return sign | ((e + 112) << 23) | (f << 13);
}
static inline uint16_t s_to_h(uint32_t a, uint32_t m) {
    a = s_fzin(a, m);
    uint32_t sign = (a >> 16) & 0x8000;
    if (s_nan(a)) {
        if (m & FP_AHP) return (uint16_t)sign;
        if (m & FP_DN) return 0x7E00;
        return (uint16_t)(sign | 0x7E00 | ((a >> 13) & 0x1FF));
    }
    uint32_t ab = a & 0x7FFFFFFFu;
    if (ab == 0x7F800000u) return (m & FP_AHP) ? (uint16_t)(sign | 0x7FFF) : (uint16_t)(sign | 0x7C00);
    // round the magnitude to half precision with the FPSCR mode
    double x = u2f(ab);
    int rm = FP_RM(m);
    double maxh = (m & FP_AHP) ? 131008.0 : 65504.0;
    // scale so the half ulp is 1
    int e;
    frexp(x, &e);                 // x = f * 2^e, f in [0.5, 1)
    int ulp_exp = e - 11;         // 11 significant bits
    if (ulp_exp < -24) ulp_exp = -24;
    double q = ldexp(x, -ulp_exp);
    double r = rm == 0 ? __builtin_roundeven(q) : rm == 1 ? (sign ? floor(q) : ceil(q)) : rm == 2 ? (sign ? ceil(q) : floor(q)) : trunc(q);
    double v = ldexp(r, ulp_exp);
    if (v > maxh) {
        if (m & FP_AHP) return (uint16_t)(sign | 0x7FFF);
        int to_inf = rm == 0 || (rm == 1 && !sign) || (rm == 2 && sign);
        return (uint16_t)(sign | (to_inf ? 0x7C00 : 0x7BFF));
    }
    if (v == 0) return (uint16_t)sign;
    int he;
    double hf = frexp(v, &he);    // v = hf * 2^he
    if (he - 1 < -14) {           // denormal half
        return (uint16_t)(sign | (uint32_t)ldexp(v, 24));
    }
    uint32_t mant = (uint32_t)(ldexp(hf, 11)) & 0x3FF;
    return (uint16_t)(sign | ((uint32_t)(he - 1 + 15) << 10) | mant);
}

// ---- reciprocal / reciprocal square root estimates (NEON VRECPE / VRSQRTE, Armv7-style tables)
static inline double recip_estimate(double a) {          // a in [0.5, 1)
    int q = (int)(a * 512.0);
    double r = 1.0 / (((double)q + 0.5) / 512.0);
    int s = (int)(256.0 * r + 0.5);
    return (double)s / 256.0;
}
static inline double rsqrt_estimate(double a) {          // a in [0.25, 1)
    double r;
    if (a < 0.5) { int q0 = (int)(a * 512.0); r = 1.0 / sqrt(((double)q0 + 0.5) / 512.0); }
    else { int q1 = (int)(a * 256.0); r = 1.0 / sqrt(((double)q1 + 0.5) / 256.0); }
    int s = (int)(256.0 * r + 0.5);
    return (double)s / 256.0;
}
static inline uint32_t s_recpe(uint32_t a) {             // standard FPSCR
    a = s_fzin(a, FP_STD);
    uint32_t sign = a & 0x80000000u, e = (a >> 23) & 0xFF;
    if (s_nan(a)) return S_DNAN;
    if ((a & 0x7FFFFFFFu) == 0) return sign | 0x7F800000u;
    if (e == 0xFF) return sign;
    if (e >= 253) return sign;                            // result would be denormal: flushed
    uint64_t dp = 0x3FE0000000000000ull | ((uint64_t)(a & 0x7FFFFF) << 29);
    uint64_t est = d2u(recip_estimate(u2d(dp)));
    uint32_t re = 253 - e;
    return sign | (re << 23) | (uint32_t)((est >> 29) & 0x7FFFFF);
}
static inline uint32_t s_rsqrte(uint32_t a) {
    a = s_fzin(a, FP_STD);
    uint32_t sign = a & 0x80000000u, e = (a >> 23) & 0xFF;
    if (s_nan(a)) return S_DNAN;
    if ((a & 0x7FFFFFFFu) == 0) return sign | 0x7F800000u;
    if (sign) return S_DNAN;
    if (e == 0xFF) return 0;
    uint64_t dp = (e & 1) ? (0x3FD0000000000000ull | ((uint64_t)(a & 0x7FFFFF) << 29))
                          : (0x3FE0000000000000ull | ((uint64_t)(a & 0x7FFFFF) << 29));
    uint64_t est = d2u(rsqrt_estimate(u2d(dp)));
    uint32_t re = (380 - e) / 2;
    return (re << 23) | (uint32_t)((est >> 29) & 0x7FFFFF);
}
static inline uint32_t u_recpe(uint32_t a) {
    if (!(a >> 31)) return 0xFFFFFFFFu;
    uint64_t dp = 0x3FE0000000000000ull | ((uint64_t)(a & 0x7FFFFFFFu) << 21);
    uint64_t est = d2u(recip_estimate(u2d(dp)));
    return 0x80000000u | (uint32_t)((est >> 21) & 0x7FFFFFFFu);
}
static inline uint32_t u_rsqrte(uint32_t a) {
    if (!(a >> 30)) return 0xFFFFFFFFu;
    uint64_t dp = (a >> 31) ? (0x3FE0000000000000ull | ((uint64_t)(a & 0x7FFFFFFFu) << 21))
                            : (0x3FD0000000000000ull | ((uint64_t)(a & 0x3FFFFFFFu) << 22));
    uint64_t est = d2u(rsqrt_estimate(u2d(dp)));
    return 0x80000000u | (uint32_t)((est >> 21) & 0x7FFFFFFFu);
}
static inline uint32_t s_recps(uint32_t a, uint32_t b) {          // 2 - a*b, standard FPSCR, not fused
    a = s_fzin(a, FP_STD); b = s_fzin(b, FP_STD);
    if (s_nan(a) || s_nan(b)) return S_DNAN;
    int az = (a & 0x7FFFFFFFu) == 0, bz = (b & 0x7FFFFFFFu) == 0;
    int ai = (a & 0x7FFFFFFFu) == 0x7F800000u, bi = (b & 0x7FFFFFFFu) == 0x7F800000u;
    if ((ai && bz) || (bi && az)) return 0x40000000u;              // 2.0
    return s_sub(0x40000000u, s_mul(a, b, FP_STD), FP_STD);
}
static inline uint32_t s_rsqrts(uint32_t a, uint32_t b) {         // (3 - a*b) / 2
    a = s_fzin(a, FP_STD); b = s_fzin(b, FP_STD);
    if (s_nan(a) || s_nan(b)) return S_DNAN;
    int az = (a & 0x7FFFFFFFu) == 0, bz = (b & 0x7FFFFFFFu) == 0;
    int ai = (a & 0x7FFFFFFFu) == 0x7F800000u, bi = (b & 0x7FFFFFFFu) == 0x7F800000u;
    if ((ai && bz) || (bi && az)) return 0x3FC00000u;              // 1.5
    uint32_t p = s_sub(0x40400000u, s_mul(a, b, FP_STD), FP_STD);
    return s_mul(p, 0x3F000000u, FP_STD);
}
