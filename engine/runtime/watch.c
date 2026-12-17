// Copyright (c) 2026 Koppile contributors (MIT).
// Research aid, off by default: a write breakpoint on guest memory. KOPPILE_WATCH=<guest addr hex>,<bytes hex>,<ms>[,<unit hex>]
// guards the pages holding the range (VirtualProtect read-only) <ms> after start; each write the guarded pages take is
// stepped over (trap flag) and the page guarded again. Writes inside the range are logged once per (writer, offset)
// with the guest function the faulting host code belongs to (the nearest function entry at or below it), the value
// written, the time and the guest call chain (the host stack unwound: guest calls are host calls); with <unit>, once
// per (writer, offset / unit), such as one line per writer per pooled object; at most 400 lines. Other threads writing the page while it is open for one write are missed.
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include "rt.h"

static uint32_t g_lo, g_n, g_unit = 1;
static uintptr_t g_pg0, g_pg1;   // host pages guarded
static DWORD g_t0;
static volatile LONG g_lines;
static __declspec(thread) uintptr_t t_open;   // the page this thread is stepping a write on
static __declspec(thread) uint32_t t_off, t_fn;
static __declspec(thread) char t_chain[160];

static const char *g_mod;   // (the module of the last guest_fn_of)
static uint32_t g_modbase;
static uint32_t guest_fn_of(uintptr_t rip) {   // the recompiled function holding host code rip (nearest entry below)
    uint32_t best = 0;
    uintptr_t bd = (uintptr_t)-1;
    for (int i = 0; i < koppile_module_count; i++) {
        const GameModule *m = koppile_modules[i];
        for (uint32_t k = 0; k < m->count; k++) {
            uintptr_t h = (uintptr_t)m->fns[k];
            if (h <= rip && rip - h < bd) bd = rip - h, best = m->addrs[k], g_mod = m->name, g_modbase = m->base;
        }
    }
    return best;
}
static void guard(uintptr_t pg, int on) {
    DWORD old;
    if (!VirtualProtect((void *)pg, 4096, on ? PAGE_READONLY : PAGE_READWRITE, &old) && g_lines < 400)
        InterlockedIncrement(&g_lines), LOG("[watch] VirtualProtect(%p) failed: %lu\n", (void *)pg, GetLastError());
}
static LONG CALLBACK on_exc(EXCEPTION_POINTERS *e) {
    EXCEPTION_RECORD *r = e->ExceptionRecord;
    if (r->ExceptionCode == EXCEPTION_SINGLE_STEP && t_open) {
        uintptr_t pg = t_open;
        t_open = 0;
        if (t_fn && g_lines < 400) {
            static uint64_t seen[512];
            static int ns;
            uint64_t key = (uint64_t)t_fn << 32 | t_off / g_unit;
            int dup = 0;
            for (int i = 0; i < ns && !dup; i++) dup = seen[i] == key;
            if (!dup) {
                if (ns < 512) seen[ns++] = key;
                InterlockedIncrement(&g_lines);
                uint32_t v;
                memcpy(&v, rt_mem + g_lo + t_off, 4);
                LOG("[watch] +%#x written by %s+%#x (guest %08x), now %08x, %lu ms; from%s\n", t_off, g_mod, t_fn - g_modbase, t_fn,
                    v, GetTickCount() - g_t0, t_chain);
            }
        }
        guard(pg, 1);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->ExceptionInformation[0] != 1) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t a = (uintptr_t)r->ExceptionInformation[1], pg = a & ~(uintptr_t)4095;
    if (pg < g_pg0 || pg > g_pg1) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t ga = a - (uintptr_t)rt_mem;
    t_fn = ga >= g_lo && ga < (uintptr_t)g_lo + g_n ? guest_fn_of((uintptr_t)e->ContextRecord->Rip) : 0;
    t_off = (uint32_t)(ga - g_lo);
    t_chain[0] = 0;
    if (t_fn) {   // the callers: unwind a copy of the faulting context
        CONTEXT cx = *e->ContextRecord;
        int n = 0;
        for (int d = 0; d < 10 && cx.Rip; d++) {
            DWORD64 ib;
            PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(cx.Rip, &ib, NULL);
            if (!rf) break;
            void *hd;
            DWORD64 fr;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, ib, cx.Rip, rf, &cx, &hd, &fr, NULL);
            uint32_t g = cx.Rip ? guest_fn_of((uintptr_t)cx.Rip) : 0;
            if (g && n < (int)sizeof t_chain - 16) n += snprintf(t_chain + n, sizeof t_chain - n, " %s+%x", g_mod, g - g_modbase);
        }
    }
    t_open = pg;
    guard(pg, 0);
    e->ContextRecord->EFlags |= 0x100;   // trap after this one instruction
    return EXCEPTION_CONTINUE_EXECUTION;
}
static DWORD WINAPI arm(void *p) {
    Sleep((DWORD)(uintptr_t)p);
    for (uintptr_t pg = g_pg0; pg <= g_pg1; pg += 4096) guard(pg, 1);
    LOG("[watch] guarding %08x..%08x\n", g_lo, g_lo + g_n);
    return 0;
}
void watch_start(void) {
    const char *e = getenv("KOPPILE_WATCH");
    unsigned ms = 0;
    if (!e || sscanf(e, "%x,%x,%u,%x", &g_lo, &g_n, &ms, &g_unit) < 2 || !g_n) return;
    if (!g_unit) g_unit = 1;
    g_pg0 = ((uintptr_t)rt_mem + g_lo) & ~(uintptr_t)4095;
    g_pg1 = ((uintptr_t)rt_mem + g_lo + g_n - 1) & ~(uintptr_t)4095;
    g_t0 = GetTickCount();
    AddVectoredExceptionHandler(1, on_exc);
    CloseHandle(CreateThread(NULL, 0, arm, (void *)(uintptr_t)ms, 0, NULL));
}
