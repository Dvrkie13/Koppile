// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): layout and helper style from LAS runtime/cpu.h.
// Copyright (c) 2026 Koppile contributors (MIT): the AArch32 (A32/VFP/NEON) guest state and helpers.
//
// Guest CPU state and the helpers recompiled code uses. The guest is 32-bit: its 4 GiB address space is one host
// block (rt_mem), and a guest address is an offset into it. Every function the lifter emits starts with
// `uint8_t *const M = rt_mem;` so the block's base sits in a register and memory stores can't make the compiler
// reload it.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct __attribute__((aligned(16))) Cpu {
    uint32_t r[16];          // 0: r0-r14 (r[15] unused: the lifter knows every pc as a constant)
    uint8_t n, z, cf, v;     // 64: NZCV flags, one byte each (0 or 1)
    uint8_t q;               // 68: sticky saturation flag (APSR.Q)
    uint8_t ge;              // 69: APSR.GE in bits 0-3
    uint8_t _pad0[2];
    uint32_t fpscr;          // 72: FPSCR (NZCV, cumulative flags, FZ/DN/RMode)
    uint32_t pc;             // 76: target for indirect dispatch (rt_dispatch)
    uint32_t tpidrurw;       // 80: CP15 c13,c0,2 (user read/write thread register)
    uint32_t tpidruro;       // 84: CP15 c13,c0,3 (user read-only thread register: the TLS block)
    uint32_t excl_addr;      // 88: exclusive monitor: address (~0 = open)
    uint32_t excl_size;      // 92
    uint64_t excl_val;       // 96: value read by the LDREX
    void *thread;            // 104: runtime thread object
    uint64_t _pad1[2];       // 112
    union {                  // 128: VFP/NEON registers: S0-S31 alias D0-D15, Q0-Q15 alias D pairs
        uint64_t d[32];
        uint32_t s[64];
        uint16_t h[128];
        uint8_t b[256];
    };
} Cpu;

_Static_assert(offsetof(Cpu, n) == 64, "n");
_Static_assert(offsetof(Cpu, fpscr) == 72, "fpscr");
_Static_assert(offsetof(Cpu, d) == 128, "d");
_Static_assert(sizeof(Cpu) == 384, "size");

typedef void (*GuestFn)(Cpu *);

// ---- runtime (runtime/*.c)
extern uint8_t *rt_mem;                    // base of the guest's 4 GiB
void rt_dispatch(Cpu *c);                  // call the guest function at c->pc
int rt_hook(Cpu *c, uint32_t site);        // hook site: 0 = run the instruction, 1 = done, 2.. = jump to target k-2
void game_gfx_lock(Cpu *c);                // hooks.c: patched over the game's graphics lock
extern uint32_t rt_imm[];                  // patch.c: per imm site (patches.imm_sites), 0 = the game's own constant
static inline uint32_t rt_fmul_bits(uint32_t a, uint32_t b) {   // float bits a * float bits b
    float x, y;
    memcpy(&x, &a, 4), memcpy(&y, &b, 4);
    x *= y;
    memcpy(&a, &x, 4);
    return a;
}
void rt_svc(Cpu *c, uint32_t imm, uint32_t pc);
void rt_udf(Cpu *c, uint32_t pc, const char *why) __attribute__((noreturn));
void rt_bkpt(Cpu *c, uint32_t imm, uint32_t pc) __attribute__((noreturn));
void rt_yield(void);                       // YIELD / WFE / WFI hints
uint64_t rt_cntvct(void);                  // CNTVCT / CNTPCT (19.2 MHz)
uint32_t rt_cntfrq(void);

// Function-entry hook (FN_ENTER): one predictable branch per call when off. Used by the profiler and KOPPILE_WATCH.
extern volatile int g_fnprof;
void fnprof_hit(uint32_t addr, Cpu *c);
#define FN_ENTER(a) do { if (__builtin_expect(g_fnprof, 0)) fnprof_hit(a, c); } while (0)
#define FN_PROLOGUE uint8_t *const M = rt_mem

// ---- memory: little-endian, unaligned allowed (the Switch allows it for normal memory)
typedef uint16_t __attribute__((aligned(1), may_alias)) u16u;
typedef uint32_t __attribute__((aligned(1), may_alias)) u32u;
typedef uint64_t __attribute__((aligned(1), may_alias)) u64u;
typedef uint8_t __attribute__((may_alias)) u8a;
#define GP(a) (M + (uint32_t)(a))
#define LD8(a)  (*(const u8a *)GP(a))
#define LD16(a) (*(const u16u *)GP(a))
#define LD32(a) (*(const u32u *)GP(a))
#define LD64(a) (*(const u64u *)GP(a))
#define ST8(a, v)  (*(u8a *)GP(a) = (uint8_t)(v))
#define ST16(a, v) (*(u16u *)GP(a) = (uint16_t)(v))
#define ST32(a, v) (*(u32u *)GP(a) = (uint32_t)(v))
#define ST64(a, v) (*(u64u *)GP(a) = (uint64_t)(v))

// ---- exclusive monitor (emulated with compare-and-swap on the value the LDREX saw)
#define EXCL(N, T)                                                                              \
    static inline uint32_t ldrex##N(Cpu *c, uint8_t *M, uint32_t a) {                           \
        T v = __atomic_load_n((T *)GP(a), __ATOMIC_ACQUIRE);                                    \
        c->excl_addr = a; c->excl_size = N; c->excl_val = v;                                    \
        return (uint32_t)v;                                                                     \
    }                                                                                           \
    static inline uint32_t strex##N(Cpu *c, uint8_t *M, uint32_t a, T v) {                      \
        if (c->excl_addr != a || c->excl_size != N) { c->excl_addr = ~0u; return 1; }           \
        c->excl_addr = ~0u;                                                                     \
        T expected = (T)c->excl_val;                                                            \
        return !__atomic_compare_exchange_n((T *)GP(a), &expected, v, 0, __ATOMIC_SEQ_CST,      \
                                            __ATOMIC_SEQ_CST);                                  \
    }
EXCL(8, uint8_t)
EXCL(16, uint16_t)
EXCL(32, uint32_t)
static inline uint64_t ldrex64(Cpu *c, uint8_t *M, uint32_t a) {
    uint64_t v = __atomic_load_n((uint64_t *)GP(a), __ATOMIC_ACQUIRE);
    c->excl_addr = a; c->excl_size = 64; c->excl_val = v;
    return v;
}
static inline uint32_t strex64(Cpu *c, uint8_t *M, uint32_t a, uint64_t v) {
    if (c->excl_addr != a || c->excl_size != 64) { c->excl_addr = ~0u; return 1; }
    c->excl_addr = ~0u;
    uint64_t expected = c->excl_val;
    return !__atomic_compare_exchange_n((uint64_t *)GP(a), &expected, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
#define LDA(T, a) __atomic_load_n((T *)GP(a), __ATOMIC_ACQUIRE)
#define STL(T, a, v) __atomic_store_n((T *)GP(a), (T)(v), __ATOMIC_RELEASE)
#define BARRIER() __atomic_thread_fence(__ATOMIC_SEQ_CST)

// ---- conditions
#define C_EQ (c->z)
#define C_NE (!c->z)
#define C_CS (c->cf)
#define C_CC (!c->cf)
#define C_MI (c->n)
#define C_PL (!c->n)
#define C_VS (c->v)
#define C_VC (!c->v)
#define C_HI (c->cf && !c->z)
#define C_LS (!c->cf || c->z)
#define C_GE (c->n == c->v)
#define C_LT (c->n != c->v)
#define C_GT (!c->z && c->n == c->v)
#define C_LE (c->z || c->n != c->v)

#include "a32rt.h"
