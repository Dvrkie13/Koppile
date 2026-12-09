// Copyright (c) 2026 Koppile contributors (MIT).
// Koppile's game patch groups (patches/*.txt, the files the old build reads) on the engine. A group is a list of
//   <module> <offset> <old> <new>   a word in memory (main only here)
//   imm <offset> <old> <new>        a constant built into the code (gen.py makes these sites patchable: rt_imm)
//   frames <n>                      the game's named frame counts last n times as many frames (frames.c)
//   swap <n>                        present every n-th display refresh instead of the game's own interval
// Every old word is checked against what the game has before anything is written; one mismatch skips the whole group.
// Koppile.ini: frame_mode=legacy60 turns on [fps60] (60 FPS, the game itself steps 60 times a second); with
// fps_mode=120 (or more) the group is applied twice over (each of its changes is a factor of 2 or 1/2): 120.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "kernel.h"

#define GA_ADDR(name, off) static const uint32_t GA_##name = off;
#include "game_addresses/patches_v1_1_3.h"
#undef GA_ADDR

uint32_t rt_imm[256];
volatile int g_pace_hz = 60;   // nvn/exec.c: a present interval counts 1/g_pace_hz s
volatile int g_swap;           // nvn/exec.c: the present interval to use instead of the game's (0: the game's)

static float fbits(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
// the new word when the group is applied `times` over: old * (new/old)^times (exact: the factors are powers of 2)
static uint32_t again(uint32_t old, uint32_t neu, int times) {
    float o = fbits(old), n = fbits(neu), v = n;
    for (int i = 1; i < times; i++) v = v * n / o;
    memcpy(&neu, &v, 4);
    return neu;
}

// the constant the instruction at main+off has now; 0 if it isn't one gen.py makes patchable
static int imm_now(uint32_t base, uint32_t off, uint32_t *out) {
    uint32_t w;
    memcpy(&w, rt_mem + base + off, 4);
    if ((w & 0x0FB00FF0u) == 0x0EB00A00u) {                  // vmov.f32 sd, #imm (VFPExpandImm, single)
        uint32_t i8 = ((w >> 12) & 0xF0) | (w & 0xF), b6 = (i8 >> 6) & 1;
        *out = (i8 >> 7) << 31 | (b6 ^ 1) << 30 | (b6 ? 0x1Fu : 0) << 25 | (i8 & 0x3F) << 19;
        return 1;
    }
    if ((w & 0x0FF00000u) == 0x03400000u) {                  // movt: the top half
        *out = ((w >> 4) & 0xF000u) << 16 | (w & 0xFFFu) << 16;
        return 1;
    }
    if ((w & 0x0F300F00u) == 0x0D100A00u) {                  // vldr sd: a factor on what it loads, 1.0 as it is
        *out = 0x3F800000u;
        return 1;
    }
    return 0;
}

typedef struct { int imm; uint32_t off, old, neu; } Line;

// one group from one file: checked whole, then applied; 1 if applied
static int apply_group(const char *file, const char *group, uint32_t base, int times) {
    FILE *f = fopen(file, "r");
    if (!f) return 0;
    static Line l[1024];
    int n = 0, in = 0, frames = 0, swap = 0, bad = 0;
    char s[512], g[64];
    snprintf(g, sizeof g, "[%s]", group);
    while (fgets(s, sizeof s, f)) {
        char *c = strpbrk(s, ";#\r\n");
        if (c) *c = 0;
        char m[16];
        uint32_t off, old, neu;
        int k;
        if (s[0] == '[') { in = !strncmp(s, g, strlen(g)); continue; }
        if (!in) continue;
        if (sscanf(s, " frames %d", &k) == 1) frames = k;
        else if (sscanf(s, " swap %d", &k) == 1) swap = k;
        else if (sscanf(s, " %15s %x %x %x", m, &off, &old, &neu) == 4 && n < 1024) {
            if (strcmp(m, "imm") && strcmp(m, "main")) { LOG("[patch] %s: module %s is not patched here\n", file, m); bad = 1; continue; }
            l[n++] = (Line){!strcmp(m, "imm"), off, old, again(old, neu, times)};
        }
    }
    fclose(f);
    if (!n && !frames && !swap) return 0;
    for (int i = 0; i < n && !bad; i++) {
        uint32_t now = 0;
        if (l[i].imm) {
            int k = 0;
            while (k < koppile_imm_count && koppile_imm_sites[k] != l[i].off) k++;
            if (k == koppile_imm_count) {
                LOG("[patch] [%s]: main+%X is not a patchable constant in this game code (run engine/tools/gen.py "
                    "again): the group is skipped\n", group, l[i].off);
                bad = 1;
            } else if (!imm_now(base, l[i].off, &now) || now != l[i].old) bad = 1;
        } else {
            memcpy(&now, rt_mem + base + l[i].off, 4);
            bad = now != l[i].old;
        }
        if (bad) LOG("[patch] [%s]: main+%X is %08X, not %08X: not update 1.1.3, the group is skipped\n", group,
                     l[i].off, now, l[i].old);
    }
    if (bad) return 0;
    int nimm = 0;
    for (int i = 0; i < n; i++) {
        if (!l[i].imm) { memcpy(rt_mem + base + l[i].off, &l[i].neu, 4); continue; }
        for (int k = 0; k < koppile_imm_count; k++)
            if (koppile_imm_sites[k] == l[i].off) rt_imm[k] = l[i].neu;
        nimm++;
    }
    if (swap) g_swap = swap, g_pace_hz = 60 * times;
    int mul = 1;
    for (int i = 0; i < times; i++) mul *= frames > 1 ? frames : 1;
    if (mul > 1) frames_start(mul, base);
    LOG("[patch] [%s] from %s, %d time(s): %d words, %d constants in the code, present every %d of 1/%d s, frame "
        "counts x%d\n", group, file, times, n - nimm, nimm, swap ? swap : 0, g_pace_hz, mul);
    return 1;
}

void gameclock_start(uint32_t main_base);
void patch_init(uint32_t main_base) {
    gameclock_start(main_base);
    char mode[32] = "", fps[16] = "";
    ini_get("frame_mode", mode, sizeof mode);
    ini_get("fps_mode", fps, sizeof fps);
    if (koppile_imm_count > (int)(sizeof rt_imm / sizeof rt_imm[0])) {
        LOG("[patch] %d constant sites, more than rt_imm holds: no patches\n", koppile_imm_count);
        return;
    }
    if (_stricmp(mode, "legacy60")) {
        if (!_stricmp(mode, "interp"))
            LOG("[patch] frame_mode=interp: the game steps at 30, nvn/interp.c draws the images between\n");
        else if (mode[0] && _stricmp(mode, "off"))
            LOG("[patch] frame_mode=%s is not on the engine: 30 FPS, as on the console\n", mode);
        return;
    }
    int times = atoi(fps) >= 120 ? 2 : 1;
    if (!apply_group("patches/fps60.txt", "fps60", main_base, times))
        LOG("[patch] frame_mode=legacy60 but patches/fps60.txt [fps60] was not applied: 30 FPS\n");
}

// KOPPILE_GAMECLOCK=1: every 5 s, the game's mission timer / day clock (GameTimerMgr: elapsed fraction x minutes)
// against wall time, to check that game time keeps to real time at any frame rate. A debugging aid.
static DWORD WINAPI clock_main(void *p) {
    uint32_t base = (uint32_t)(uintptr_t)p, slot, inst;
    ULONGLONG t0 = GetTickCount64();
    float last = -1;
    ULONGLONG tl = 0;
    for (;;) {
        Sleep(5000);
        memcpy(&slot, rt_mem + base + GA_GAMETIMER_GOT, 4);
        if (!slot) continue;
        memcpy(&inst, rt_mem + slot, 4);
        if (!inst) continue;
        float frac, mins;
        memcpy(&frac, rt_mem + inst + 68, 4);
        memcpy(&mins, rt_mem + inst + 228, 4);
        float s = frac * mins * 60;
        ULONGLONG t = GetTickCount64();
        if (last >= 0 && t > tl)
            LOG("[clock] %.1f s: game clock %.2f of %.2f min, %.3f game s a real s\n", (t - t0) / 1000.0, frac * mins, mins,
                (s - last) * 1000.0 / (double)(t - tl));
        last = s, tl = t;
    }
    return 0;
}
void gameclock_start(uint32_t main_base) {
    if (getenv("KOPPILE_GAMECLOCK")) CloseHandle(CreateThread(NULL, 0, clock_main, (void *)(uintptr_t)main_base, 0, NULL));
}
