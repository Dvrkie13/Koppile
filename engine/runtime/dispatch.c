// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the dispatch idea (runtime/dispatch.c: guest address -> function).
// Copyright (c) 2026 Koppile contributors (MIT): flat per-module tables for a 32-bit guest.
//
// Guest address -> recompiled function. With a 32-bit guest a flat table per module is affordable (one pointer per
// instruction slot of .text: main's 17 MB of code is 4.4 M slots), so an indirect call is one load, no search.
#include <stdlib.h>
#include "rt.h"

typedef struct { uint32_t lo, hi; GuestFn *slots; } FlatTable;
static FlatTable g_flat[8];
static int g_nflat;

// No game code linked (the M0 build): no modules.
__attribute__((weak)) const GameModule *const koppile_modules[1] = {0};
__attribute__((weak)) const int koppile_module_count = 0;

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

GuestFn dispatch_lookup(uint32_t addr) {
    for (int i = 0; i < g_nflat; i++)
        if (addr >= g_flat[i].lo && addr < g_flat[i].hi && !(addr & 3)) return g_flat[i].slots[(addr - g_flat[i].lo) / 4];
    return NULL;
}

void rt_dispatch(Cpu *c) {
    GuestFn f = dispatch_lookup(c->pc);
    if (__builtin_expect(!f, 0)) {
        // An address the analysis missed: written down so the next generation adds it (engine/tools/gen.py --hints).
        LOG("[dispatch] no function at %08x (lr %08x)\n", c->pc, c->r[14]);
        rt_udf(c, c->pc, "no recompiled function at this address");
    }
    __attribute__((musttail)) return f(c);
}
