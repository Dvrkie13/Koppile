// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the dispatch idea (runtime/dispatch.c: guest address -> function).
// Copyright (c) 2026 Koppile contributors (MIT): flat per-module tables for a 32-bit guest.
//
// Guest address -> recompiled function. With a 32-bit guest a flat table per module is affordable (one pointer per
// instruction slot of .text: main's 17 MB of code is 4.4 M slots), so an indirect call is one load, no search.
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "rt.h"

typedef struct { uint32_t lo, hi; GuestFn *slots; } FlatTable;
static FlatTable g_flat[8];
static int g_nflat;

// No game code linked (the M0 build): no modules.
__attribute__((weak)) const GameModule *const koppile_modules[1] = {0};
__attribute__((weak)) const int koppile_module_count = 0;
__attribute__((weak)) const uint32_t koppile_imm_sites[1] = {0};
__attribute__((weak)) const int koppile_imm_count = 0;

void dispatch_init(void) {
    for (int i = 0; i < koppile_module_count && g_nflat < 8; i++) {
        const GameModule *m = koppile_modules[i];
        FlatTable *t = &g_flat[g_nflat++];
        t->lo = m->text_lo;
        t->hi = m->text_hi;
        t->slots = calloc((t->hi - t->lo) / 4 + 1, sizeof(GuestFn));
        for (uint32_t k = 0; k < m->count; k++)
            if (m->addrs[k] >= t->lo && m->addrs[k] < t->hi) t->slots[(m->addrs[k] - t->lo) / 4] = m->fns[k];
        LOG("[dispatch] %s: %u functions, text %08x-%08x\n", m->name, m->count, t->lo, t->hi);
    }
}

GuestFn dispatch_override(uint32_t addr, GuestFn fn) {
    for (int i = 0; i < g_nflat; i++)
        if (addr >= g_flat[i].lo && addr < g_flat[i].hi && !(addr & 3)) {
            GuestFn old = g_flat[i].slots[(addr - g_flat[i].lo) / 4];
            g_flat[i].slots[(addr - g_flat[i].lo) / 4] = fn;
            return old;
        }
    return NULL;
}

// Host functions the game can call through a pointer (our replacements handed out by address, such as NVN's
// procedures): guest addresses in a range no module uses, one slot each. The function finds its own address in c->pc.
#define HOST_FN_BASE 0xBFF00000u
#define HOST_FN_MAX  16384
static GuestFn g_host_fn[HOST_FN_MAX];
static volatile long g_nhost;

uint32_t dispatch_host_fn(GuestFn fn) {
    long i = InterlockedIncrement(&g_nhost) - 1;
    if (i >= HOST_FN_MAX) FATAL("[dispatch] out of host function slots\n");
    g_host_fn[i] = fn;
    return HOST_FN_BASE + (uint32_t)i * 4;
}

GuestFn dispatch_lookup(uint32_t addr) {
    for (int i = 0; i < g_nflat; i++)
        if (addr >= g_flat[i].lo && addr < g_flat[i].hi && !(addr & 3)) return g_flat[i].slots[(addr - g_flat[i].lo) / 4];
    if (addr >= HOST_FN_BASE && addr < HOST_FN_BASE + HOST_FN_MAX * 4 && !(addr & 3))
        return g_host_fn[(addr - HOST_FN_BASE) / 4];
    return NULL;
}

int dispatch_lookup_text_any(uint32_t addr) {
    for (int i = 0; i < g_nflat; i++)
        if (addr >= g_flat[i].lo && addr < g_flat[i].hi) return 1;
    return 0;
}
#define dispatch_lookup_text dispatch_lookup_text_any

void rt_dispatch(Cpu *c) {
    GuestFn f = dispatch_lookup(c->pc);
    if (__builtin_expect(!f, 0)) {
        // A return through a register other than lr (rtld's init callback ends `mov r0, lr ... bx r0`): the address
        // follows a call, and every guest call is a host call, so returning from here continues right after it.
        uint32_t a = c->pc;
        if (dispatch_lookup_text(a - 4)) {
            uint32_t w;
            memcpy(&w, rt_mem + a - 4, 4);
            int call = (w & 0x0F000000u) == 0x0B000000u && (w >> 28) != 0xF;    // BL
            call |= (w >> 25) == 0x7D;                                          // BLX imm
            call |= (w & 0x0FFFFFF0u) == 0x012FFF30u;                           // BLX reg
            if (call) {
                static volatile long seen;
                if (seen < 16) { seen++; LOG("[dispatch] return through a register to %08x\n", a); }
                return;
            }
        }
        // An address the analysis missed: written down so the next generation adds it (engine/tools/gen.py --hints).
        LOG("[dispatch] no function at %08x (lr %08x)\n", c->pc, c->r[14]);
        rt_udf(c, c->pc, "no recompiled function at this address");
    }
    __attribute__((musttail)) return f(c);
}
