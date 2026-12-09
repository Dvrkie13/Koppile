// Copyright (c) 2026 Koppile contributors (MIT).
// The NVN loader: nvnBootstrapLoader and nvnDeviceGetProcAddress hand out one host function per procedure name. A
// procedure written in runtime/nvn/ (objects.c, cmdbuf.c) gets its arguments decoded and runs; any other still does
// nothing and returns a neutral value (logged once as "not implemented"), so the game keeps going.
// Every procedure the game asks for is logged once, with its first call.
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "kernel.h"
#include "nvn/nvn.h"

#define MAXPROC 2048
typedef struct { char name[96]; uint32_t addr; const NvnProc *impl; volatile long calls; volatile LONG64 ticks, n; } ProcSlot;
static ProcSlot g_proc_tab[MAXPROC];                    // in address order (slots are handed out in order)
static volatile long g_nproc;
static SRWLOCK g_lk = SRWLOCK_INIT;

static void read_name(uint32_t a, char *out, size_t n) {
    size_t i = 0;
    if (a)
        for (; i + 1 < n && rt_mem[a + i]; i++) out[i] = (char)rt_mem[a + i];
    out[i] = 0;
}

static void nvn_proc(Cpu *c);

static uint32_t proc_addr(const char *name) {
    AcquireSRWLockExclusive(&g_lk);
    for (int i = 0; i < g_nproc; i++)
        if (!strcmp(g_proc_tab[i].name, name)) { uint32_t a = g_proc_tab[i].addr; ReleaseSRWLockExclusive(&g_lk); return a; }
    uint32_t a = 0;
    if (g_nproc < MAXPROC) {
        ProcSlot *s = &g_proc_tab[g_nproc];
        a = dispatch_host_fn(nvn_proc);
        strncpy(s->name, name, sizeof s->name - 1);
        s->addr = a;
        s->impl = nvn_find_proc(name);
        MemoryBarrier();
        g_nproc++;
    }
    ReleaseSRWLockExclusive(&g_lk);
    return a;
}

static void prof_report(void) {
    static volatile LONG64 next;
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    LONG64 n0 = next;
    if (now.QuadPart < n0 || InterlockedCompareExchange64(&next, now.QuadPart + 10 * f.QuadPart, n0) != n0) return;
    if (!n0) return;                                   // (the first call only starts the clock)
    int top[12] = {0}, nt = 0;
    LONG64 total = 0;
    for (int i = 0; i < (int)g_nproc; i++) {
        LONG64 t = g_proc_tab[i].ticks;
        total += t;
        int k = nt < 12 ? nt++ : 11;
        if (nt == 12 && k == 11 && t <= g_proc_tab[top[11]].ticks) continue;
        top[k] = i;
        for (; k > 0 && g_proc_tab[top[k]].ticks > g_proc_tab[top[k - 1]].ticks; k--) { int x = top[k]; top[k] = top[k - 1]; top[k - 1] = x; }
    }
    LOG("[nvn] profile, 10 s: %.0f ms in procedures (all threads)\n", (double)total * 1000.0 / (double)f.QuadPart);
    for (int i = 0; i < nt; i++) {
        ProcSlot *p = &g_proc_tab[top[i]];
        LOG("[nvn]   %8.1f ms %9lld calls  %s\n", (double)p->ticks * 1000.0 / (double)f.QuadPart, (long long)p->n, p->name);
    }
    for (int i = 0; i < (int)g_nproc; i++) { g_proc_tab[i].ticks = 0; g_proc_tab[i].n = 0; }
}

static ProcSlot *slot_of(uint32_t pc) {                // binary search: slots are in address order
    int lo = 0, hi = (int)g_nproc - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (g_proc_tab[mid].addr == pc) return &g_proc_tab[mid];
        if (g_proc_tab[mid].addr < pc) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

static void nvn_proc(Cpu *c) {
    ProcSlot *s = slot_of(c->pc);
    const char *name = s ? s->name : "?";
    if (s && !s->calls && InterlockedIncrement(&s->calls) == 1)   // (read first: a locked add each call is costly)
        LOG("[nvn] first call: %s (r0 %08x r1 %08x r2 %08x r3 %08x, from %08x)%s\n", name, c->r[0], c->r[1], c->r[2],
            c->r[3], c->r[14], s->impl || !strcmp(name, "nvnDeviceGetProcAddress") ? "" : ": not implemented yet");
    if (s && s->impl) {
        static int prof = -1;                          // KOPPILE_NVN_PROFILE=1: time per procedure, top 12 every 10 s
        if (prof < 0) prof = getenv("KOPPILE_NVN_PROFILE") != NULL;
        LARGE_INTEGER t0, t1;
        if (prof) QueryPerformanceCounter(&t0);
        NvnArgs a;
        nvn_decode(c, s->impl->sig, &a);
        s->impl->fn(c, &a);
        if (prof) {
            QueryPerformanceCounter(&t1);
            InterlockedAdd64(&s->ticks, t1.QuadPart - t0.QuadPart);
            InterlockedIncrement64(&s->n);
            prof_report();
        }
        return;
    }
    if (!strcmp(name, "nvnDeviceGetProcAddress")) {    // (device, name)
        char n[96];
        read_name(c->r[1], n, sizeof n);
        c->r[0] = proc_addr(n);
        return;
    }
    if (!strcmp(name, "nvnBootstrapLoader")) {
        char n[96];
        read_name(c->r[0], n, sizeof n);
        c->r[0] = proc_addr(n);
        return;
    }
    // not written yet: ...Initialize and ...SetShaders -> true, anything else -> 0
    c->r[0] = strstr(name, "Initialize") || strstr(name, "SetShaders") ? 1 : 0;
    c->r[1] = 0;
}

// the game's call to nvnBootstrapLoader (hooks.c): our procedures instead of the console's driver
void nvn_stub_bootstrap(Cpu *c) {
    char n[96];
    read_name(c->r[0], n, sizeof n);
    c->r[0] = proc_addr(n);
}
