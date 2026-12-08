// Copyright (c) 2026 Koppile contributors (MIT).
// CPU-facing runtime entry points the generated code calls: traps, the counter, hooks, the function profiler.
// The kernel (SVCs) arrives in M2; until then an SVC is fatal.
#include <stdlib.h>
#include <windows.h>
#include "rt.h"

volatile int g_fnprof;
void (*volatile g_fnprof_cb)(Cpu *c, uint32_t addr);   // set with g_fnprof (hooks.c: KOPPILE_WATCH)
void fnprof_hit(uint32_t addr, Cpu *c) {
    if (g_fnprof_cb) g_fnprof_cb(c, addr);
}

__attribute__((weak)) void rt_svc(Cpu *c, uint32_t imm, uint32_t pc) {
    FATAL("[cpu] svc 0x%x at %08x: no kernel yet (M2)\n", imm, pc);
    (void)c;
}

// (weak: test hosts replace these to stop a sample instead of the process)
__attribute__((weak)) void rt_udf(Cpu *c, uint32_t pc, const char *why) {
    FATAL("[cpu] stopped at %08x: %s (lr %08x sp %08x)\n", pc, why, c->r[14], c->r[13]);
}

__attribute__((weak)) void rt_bkpt(Cpu *c, uint32_t imm, uint32_t pc) {
    FATAL("[cpu] bkpt 0x%x at %08x (lr %08x)\n", imm, pc, c->r[14]);
}

void rt_yield(void) { SwitchToThread(); }

// The Switch's system counter runs at 19.2 MHz.
uint32_t rt_cntfrq(void) { return 19200000u; }
uint64_t rt_cntvct(void) {
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)((__int128)now.QuadPart * 19200000 / freq.QuadPart);
}

// The renderer (runtime/nvn/vk.c, linked into the engine only): test hosts have none.
struct NvnTexture;
__attribute__((weak)) void render_execute(uint32_t handle) { (void)handle; }
__attribute__((weak)) void render_present(struct NvnTexture *tex) { (void)tex; }
__attribute__((weak)) void render_texture_written(struct NvnTexture *tex) { (void)tex; }
__attribute__((weak)) void render_range_written(uint32_t addr, uint32_t size) { (void)addr; (void)size; }

// Hook sites (engine/tools/patches.py HOOKS): 0 = run the original instruction.
__attribute__((weak)) int rt_hook(Cpu *c, uint32_t site) { (void)c; (void)site; return 0; }
