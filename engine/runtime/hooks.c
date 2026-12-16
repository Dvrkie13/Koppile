// Copyright (c) 2026 Koppile contributors (MIT).
// Hook sites (engine/tools/patches.py HOOKS) and watched functions. rt_hook returns 0 to run the original
// instruction, 1 to skip it, k >= 2 to jump to the site's target k - 2.
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "kernel.h"

#define GA_ADDR(name, off) static const uint32_t GA_##name = off;
#include "game_addresses/patches_v1_1_3.h"
#undef GA_ADDR

static uint32_t g_main_base;
static volatile LONG64 g_frames;

int rt_hook(Cpu *c, uint32_t site) {
    if (site == g_main_base + GA_FRAME_LOOP) {
        LONG64 n = InterlockedIncrement64(&g_frames);
        ach_tick(g_main_base);
        static int report = -1;   // KOPPILE_GAMEOPTS_LOG=1: what the Cheats / Silly options hold, every 300 passes
        if (report < 0) report = getenv("KOPPILE_GAMEOPTS_LOG") != NULL;
        if (report && n % 300 == 0) gameopts_report();
        if (n == 1) LOG("[m2] the game reached its frame loop (main+%#x)\n", GA_FRAME_LOOP);
        else if ((n & 1023) == 0) LOG("[m2] frame loop: %lld passes\n", (long long)n);
    } else if (site == g_main_base + GA_PARAM_CTOR) frames_note(c->r[0]), gameopts_note(c->r[0]);
    else if (site == g_main_base + GA_DEMO_SKIP_BTN) {   // the demo player: its name is a string at *(r4 + 0xc0)
        uint32_t k;
        char nm[8] = "";
        memcpy(&k, rt_mem + c->r[4] + 0xc0, 4);
        if (k >= 0x08000000u) memcpy(nm, rt_mem + k, 7);
        if (gameopts_demo(nm) && !c->r[0]) c->r[0] = 1;
    } else if (site == g_main_base + GA_PIKI_POOL_CAP) gameopts_pool(c);
    (void)c;
    return 0;
}

// The game's graphics lock (main+GFX_LOCK, patched to come here). A mode word picks its lock: 1 a spinlock (obj+0x10),
// else a mutex (obj+0x1c); the mode switch (main+0xa2d094) changes the word while holding the current mode's lock, and
// the unlock reads the word again to pick what to release. A thread that was waiting on the old mode's lock during a
// switch gets it with the new mode in the word, so its unlock released the other lock and the mutex stayed held for
// good (the boot hang on the black loading screen, about 1 boot in 10). On the console the two threads share core 0 at
// the same priority, so a switch never interleaves with a lock. Here: after taking a lock, check the mode is still
// the one it belongs to, else release it and go again. r0 is returned unchanged, as the original does.
static void guest_call(Cpu *c, uint32_t fn, uint32_t r0) {
    c->r[0] = r0;
    c->r[14] = g_main_base + GA_GFX_LOCK + 4;   // (for backtraces: the callee returns through the C call)
    c->pc = fn;
    rt_dispatch(c);
}
void game_gfx_lock(Cpu *c) {
    uint32_t keep = c->r[0], lr = c->r[14], b = g_main_base, cell, obj;
    memcpy(&cell, rt_mem + b + GA_GFX_LOCK_LIT, 4);
    memcpy(&cell, rt_mem + b + GA_GFX_LOCK_PC + cell, 4);    // the global holding the lock object
    memcpy(&obj, rt_mem + cell, 4);
    if (rt_mem[obj + 0x44]) {
        for (;;) {
            uint32_t mode, now;
            memcpy(&mode, rt_mem + obj + 0x40, 4);
            int spin = mode == 1;
            guest_call(c, b + (spin ? GA_SPIN_LOCK : GA_MUTEX_LOCK), obj + (spin ? 0x10 : 0x1c));
            memcpy(&now, rt_mem + obj + 0x40, 4);
            if ((now == 1) == spin) break;
            static volatile LONG retries;                // (the original would have released the wrong lock)
            if (InterlockedIncrement(&retries) <= 8)
                LOG("[hooks] graphics lock: mode %u -> %u while waiting for it; taking the other lock\n", mode, now);
            guest_call(c, b + (spin ? GA_SPIN_UNLOCK : GA_MUTEX_UNLOCK), obj + (spin ? 0x10 : 0x1c));
        }
    }
    c->r[0] = keep;
    c->r[14] = lr;
    c->pc = lr & ~1u;
}

// nvnBootstrapLoader: where graphics start. Our stand-in NVN (nvn_stub.c) answers, unless KOPPILE_NVN=game asks for
// the game's own NVN driver (which needs a real GPU behind nvdrv, so it stops early).
static GuestFn g_nvn_boot;
void nvn_stub_bootstrap(Cpu *c);
static void watch_nvn_boot(Cpu *c) {
    static volatile LONG once;
    static int own = -1;
    if (own < 0) {
        const char *e = getenv("KOPPILE_NVN");
        own = e && !strcmp(e, "game");
    }
    if (!InterlockedExchange(&once, 1)) {
        char name[64] = {0};
        for (int i = 0; i < 63 && rt_mem[c->r[0] + i]; i++) name[i] = (char)rt_mem[c->r[0] + i];
        LOG("[m2] the game called nvnBootstrapLoader(\"%s\") from %08x (%s)\n", name, c->r[14],
            own ? "the game's own NVN" : "our stand-in NVN");
    }
    if (own) g_nvn_boot(c);
    else nvn_stub_bootstrap(c);
}

// KOPPILE_WATCH=addr,addr,... (hex guest addresses of functions): logs the arguments of each call on entry, the
// first 64 calls of each. A debugging aid for following the game's code when it goes wrong.
#define NWATCH 16
static struct { uint32_t addr; volatile LONG calls; } g_watch[NWATCH];
static int g_nwatch;
extern void (*volatile g_fnprof_cb)(Cpu *c, uint32_t addr);
static void watch_hit(Cpu *c, uint32_t at) {
    for (int i = 0; i < g_nwatch; i++)
        if (g_watch[i].addr == at) {
            static long max = -1;                            // KOPPILE_WATCH_MAX: calls logged per function (64)
            if (max < 0) { const char *m = getenv("KOPPILE_WATCH_MAX"); max = m ? atol(m) : 64; }
            if (InterlockedIncrement(&g_watch[i].calls) > max) return;
            LOG("[watch] %08x(%08x, %08x, %08x, %08x) sp %08x from %08x\n", at, c->r[0], c->r[1], c->r[2],
                c->r[3], c->r[13], c->r[14]);
            // KOPPILE_WATCH_DUMP=<bytes> (hex, 1 = 0x80): also the memory r0 points to (when that memory is mapped)
            static long dump = -1;
            if (dump < 0) {
                const char *d = getenv("KOPPILE_WATCH_DUMP");
                dump = d ? strtol(d, NULL, 16) : 0;
                if (dump == 1) dump = 0x80;
                dump = (dump + 0x1F) & ~0x1F;
            }
            MemRegion r;
            kmem_query(c->r[0], &r);
            if (dump && r.state != MS_FREE && c->r[0] + dump <= r.addr + r.size)
                for (int k = 0; k < dump; k += 0x20) {
                    uint32_t w[8];
                    memcpy(w, rt_mem + c->r[0] + k, 32);
                    LOG("[watch]   +%02x: %08x %08x %08x %08x %08x %08x %08x %08x\n", k, w[0], w[1], w[2], w[3],
                        w[4], w[5], w[6], w[7]);
                }
            return;
        }
}

static void watch_init(void) {
    const char *e = getenv("KOPPILE_WATCH");
    while (e && *e && g_nwatch < NWATCH) {
        char *end;
        uint32_t a = (uint32_t)strtoul(e, &end, 16);
        if (end == e) break;
        g_watch[g_nwatch++].addr = a;
        e = *end == ',' ? end + 1 : end;
    }
    if (g_nwatch) { g_fnprof_cb = watch_hit; g_fnprof = 1; }
}

void input_init(void);                                          // input.c
void movie_init(void);                                          // movie.c
int fnrec_init(void);                                           // fnrec.c

void hooks_init(void) {
    if (!fnrec_init()) watch_init();                             // KOPPILE_RECORD takes the entry hook
    input_init();
    movie_init();
    for (int i = 0; i < koppile_module_count; i++) {
        const GameModule *m = koppile_modules[i];
        if (!strcmp(m->name, "main")) g_main_base = m->base;
        if (!strcmp(m->name, "sdk")) {
            // the export's address: read from the loaded image's symbol table would be cleaner; the address is
            // recorded per build in game_addresses (sdk offset)
            uint32_t a = m->base + GA_SDK_NVN_BOOTSTRAP_LOADER;
            g_nvn_boot = dispatch_override(a, watch_nvn_boot);
            if (!g_nvn_boot) LOG("[hooks] nvnBootstrapLoader at %08x has no recompiled function\n", a);
        }
    }
    if (g_main_base) patch_init(g_main_base), gameopts_start(g_main_base);
}
