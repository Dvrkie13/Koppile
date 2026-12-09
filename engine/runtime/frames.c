// Copyright (c) 2026 Koppile contributors (MIT).
// 60 / 120 FPS the old way (patch.c, "frames <n>"): the game counts much of its time in 30 FPS frames. What this does,
// with mul = 2 (60) or 4 (120), all found in docs/research.md ("Frame rate") and docs/progress.md:
// - Named tuning values (one constructor, GA PARAM_CTOR; hooks.c notes each object): the integer ones whose names say
//   they count frames are multiplied. Object: class table +0, name pointer +0x34 (again at +0x3C), itself +0x48,
//   value +0x54. Creature data files overwrite values after construction, so each value is looked at again for a
//   while; a value that isn't the one written last is new.
// - Camera smoothing: a "type" value followed by "coefficient" (+0x58 on) and "coefficient2" (+0xB8 on). Type 2 moves
//   a fraction of the way each frame: coefficient / mul, coefficient2 the same fraction per 1/30 s (1-(1-v)^(1/mul));
//   type 3 is an acceleration a frame: coefficient / mul^2.
// - Animations stepped through class tables (GA ANIM_CTRL, step in s0) get step / mul.
// - Creatures' stuck check (GA STUCK_K, 1/900 = (1/30)^2): 1/(900 mul^2).
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "kernel.h"

#define GA_ADDR(name, off) static const uint32_t GA_##name = off;
#include "game_addresses/patches_v1_1_3.h"
#undef GA_ADDR

#define NOTE_MAX 65536
static volatile uint32_t g_notes[NOTE_MAX];
static volatile LONG g_nnotes, g_on;
static int g_mul;
static uint32_t g_base;

void frames_note(uint32_t obj) {
    if (!g_on) return;
    LONG i = InterlockedIncrement(&g_nnotes) - 1;
    g_notes[i & (NOTE_MAX - 1)] = obj;
}

static uint32_t rd(uint32_t a) { uint32_t v; memcpy(&v, rt_mem + a, 4); return v; }
static int mapped(uint32_t a, uint32_t n) {
    MemRegion r;
    kmem_query(a, &r);
    return r.state != MS_FREE && r.state != MS_IO && r.state != MS_INACCESSIBLE && a + n <= r.addr + r.size;
}
static int name_of(uint32_t a, char *out, int cap) {
    if (a < g_base || !mapped(a, 1)) return 0;
    int n = 0;
    for (; n < cap - 1; n++) {
        char ch = (char)rt_mem[a + n];
        if (!ch) break;
        if (ch < 32 || ch > 126) return 0;
        out[n] = ch;
    }
    out[n] = 0;
    return n >= 2;
}
// names that count frames; not movie lengths, nor frame numbers inside an animation (those follow the animation)
static int counts_frames(const char *s) {
    static const char *const not_these[] = {"mOpenOpDeluxeFrame", "mCloseOpDeluxeFrame", "mTransToMovieTime",
        "mRvrFrm", "mEyeFrm", "mBlinkStartFrm", "mFrmStartSE", "Ratio", "TimeLimit", "debug", "Debug"};
    for (size_t i = 0; i < sizeof not_these / sizeof *not_these; i++)
        if (strstr(s, not_these[i])) return 0;
    return strstr(s, "Frm") || strstr(s, "Frame") || strstr(s, "frame") || strstr(s, "Time") || strstr(s, "WaitCount");
}
static int int_class(uint32_t vt) {
    uint32_t o = vt - g_base;
    return o == GA_VT_INT_A || o == GA_VT_INT_B || o == GA_VT_INT_C || o == GA_VT_INT_D;
}

typedef struct { uint32_t obj, name, wrote; int age, kind; } Val;   // kind: 0 frame count, 1/2 coefficient(2)
static Val *g_v;
static int g_nv, g_cap, g_counts, g_coefs;

// a camera coefficient, once its value is the data's: converted, 1 if it was
static int coef(Val *v) {
    uint32_t o = v->obj, t = o - (v->kind == 1 ? 0x58u : 0xB8u), w = rd(o + 0x54);
    char s[8];
    if (rd(o) - g_base != GA_VT_FLOAT || !mapped(t, 0x60) || rd(t + 0x48) != t || rd(t) - g_base != GA_VT_TYPE ||
        !name_of(rd(t + 0x34), s, sizeof s) || strcmp(s, "type"))
        return 0;
    uint32_t type = rd(t + 0x54);
    if (w == v->wrote || (type != 2 && type != 3)) return 0;
    float f;
    memcpy(&f, &w, 4);
    if (v->kind == 2) { if (f > 0 && f < 1) f = 1.0f - powf(1.0f - f, 1.0f / (float)g_mul); }
    else if (type == 3) f /= (float)(g_mul * g_mul);
    else if (f > 0 && f < 1) f /= (float)g_mul;
    memcpy(&v->wrote, &f, 4);
    memcpy(rt_mem + o + 0x54, &f, 4);
    g_coefs++;
    return 1;
}

static void scan(void) {
    static LONG done;
    static int waited;
    LONG n = g_nnotes;
    if (n - done > NOTE_MAX) done = n - NOTE_MAX;
    for (; done < n; done++) {                                // new objects
        uint32_t o = g_notes[done & (NOTE_MAX - 1)];
        if (!o || (o & 3) || !mapped(o, 0x60)) continue;
        if (rd(o + 0x48) != o) {                              // the constructor isn't through yet: a few rounds at most
            if (waited++ < 3) break;
            waited = 0;
            continue;
        }
        waited = 0;
        char s[80];
        uint32_t nm = rd(o + 0x34);
        if (rd(o + 0x3C) != nm || !name_of(nm, s, sizeof s)) continue;
        int kind = !strcmp(s, "coefficient") ? 1 : !strcmp(s, "coefficient2") ? 2 : 0;
        if (!kind && !counts_frames(s)) continue;
        int k = 0;
        while (k < g_nv && g_v[k].obj != o) k++;
        if (k == g_nv) {
            if (g_nv == g_cap) {
                Val *p = realloc(g_v, (g_cap ? g_cap * 2 : 1024) * sizeof *p);
                if (!p) return;
                g_v = p, g_cap = g_cap ? g_cap * 2 : 1024;
            }
            g_nv++;
        }
        g_v[k] = (Val){o, nm, 0, 0, kind};
    }
    for (int k = 0; k < g_nv; k++) {
        Val *v = &g_v[k];
        uint32_t o = v->obj;
        if (!mapped(o, 0x60) || rd(o + 0x48) != o || rd(o + 0x34) != v->name) { g_v[k--] = g_v[--g_nv]; continue; }
        if (v->age < 20) { v->age++; continue; }              // a second for a data file to write its value
        if (v->kind) { coef(v); continue; }
        if (!int_class(rd(o))) continue;
        int32_t x = (int32_t)rd(o + 0x54);
        if (x <= 0 || x > 20000 || (uint32_t)x == v->wrote) continue;
        uint32_t w = (uint32_t)(x * g_mul);
        memcpy(rt_mem + o + 0x54, &w, 4);
        v->wrote = w;
        g_counts++;
    }
}

static GuestFn g_anim;
static uint32_t g_step;                                       // the float 1/mul
static void anim_step(Cpu *c) {
    c->s[0] = rt_fmul_bits(c->s[0], g_step);
    g_anim(c);
}

static DWORD WINAPI scan_thread(void *p) {
    (void)p;
    int said = -1;
    for (int i = 0;; i++) {
        Sleep(50);
        scan();
        if (i % 200 == 0 && g_counts + g_coefs != said) {
            said = g_counts + g_coefs;
            LOG("[frames] %ld named values seen, %d followed, %d frame counts x%d, %d camera values converted\n",
                (long)g_nnotes, g_nv, g_counts, g_mul, g_coefs);
        }
    }
    return 0;
}

void frames_start(int mul, uint32_t main_base) {
    if (g_on || (mul != 2 && mul != 4)) return;
    g_mul = mul, g_base = main_base;
    float inv = 1.0f / (float)mul;
    memcpy(&g_step, &inv, 4);
    uint32_t a = main_base + GA_STUCK_K;
    if (rd(a) == 0x3A91A2AAu) {                              // 1/900
        float k = 1.0f / (900.0f * mul * mul);
        memcpy(rt_mem + a, &k, 4);
    } else LOG("[frames] the creatures' stuck check is %08x, not 1/900: left as it is\n", rd(a));
    if (rd(main_base + GA_ANIM_CTRL) == 0xE92D4010u) g_anim = dispatch_override(main_base + GA_ANIM_CTRL, anim_step);
    if (!g_anim) LOG("[frames] the animation controller was not found: class-table animations run %dx\n", mul);
    g_on = 1;
    CloseHandle(CreateThread(NULL, 0, scan_thread, NULL, 0, NULL));
    LOG("[frames] named frame counts x%d, stuck check 1/%d s, animation steps 1/%d\n", mul, 30 * mul, mul);
}
