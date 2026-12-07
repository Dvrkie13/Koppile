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
typedef struct { char name[96]; uint32_t addr; const NvnProc *impl; volatile long calls; } ProcSlot;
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
    if (s && InterlockedIncrement(&s->calls) == 1)
        LOG("[nvn] first call: %s (r0 %08x r1 %08x r2 %08x r3 %08x, from %08x)%s\n", name, c->r[0], c->r[1], c->r[2],
            c->r[3], c->r[14], s->impl || !strcmp(name, "nvnDeviceGetProcAddress") ? "" : ": not implemented yet");
    if (s && s->impl) {
        NvnArgs a;
        nvn_decode(c, s->impl->sig, &a);
        s->impl->fn(c, &a);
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
