// Copyright (c) 2026 Koppile contributors (MIT).
// Hook sites (engine/tools/patches.py HOOKS) and watched functions. rt_hook returns 0 to run the original
// instruction, 1 to skip it, k >= 2 to jump to the site's target k - 2.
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
        if (n == 1) LOG("[m2] the game reached its frame loop (main+%#x)\n", GA_FRAME_LOOP);
        else if ((n & 1023) == 0) LOG("[m2] frame loop: %lld passes\n", (long long)n);
    }
    (void)c;
    return 0;
}

// nvnBootstrapLoader: where graphics start (M3 hooks it for real); for now, note the call and run the game's own
static GuestFn g_nvn_boot;
static void watch_nvn_boot(Cpu *c) {
    static volatile LONG once;
    if (!InterlockedExchange(&once, 1)) {
        char name[64] = {0};
        for (int i = 0; i < 63 && rt_mem[c->r[0] + i]; i++) name[i] = (char)rt_mem[c->r[0] + i];
        LOG("[m2] the game called nvnBootstrapLoader(\"%s\") from %08x\n", name, c->r[14]);
    }
    g_nvn_boot(c);
}

void hooks_init(void) {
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
}
