// Copyright (c) 2026 Koppile contributors (MIT).
// The F1 menu's Cheats and Silly options and depth of field: what they change in the running game. Facts from
// docs/research.md ("What the settings menu changes"); written for the engine, not moved from the old build.
// - Named tuning values (GA PARAM_CTOR, noted by hooks.c): object +0x34 name (again at +0x3C), +0x48 itself, +0x4C its
//   owner, +0x54 value. Each one a rule changes is put back when the option goes off; a value the game writes itself
//   becomes the new base.
// - Day clock: GameTimerMgr +228 minutes, +232 step a frame; only in Story (game data mode 0).
// - Movers (class table main+0x16D7C44): scale +0x64/+0x68/+0x6C, speed +0x70, 0.3 at +0x7C and the frame step at
//   +0x80; body +0x98, owner body+0x160. Pikmin and captains share the owner class main+0x16E3160 (captains walk at
//   testPlayerSpeed); an enemy class's first function reads main+0x17473B4; fruit are 24 sibling classes (is_fruit). Captain health owner+0x3A8, most +0x3AC.
// - Throws: the four path step constants halved. Pikmin deaths: the removal (manager +0x370, its function +0x34)
//   wrapped; a removal asked by a deadly state is skipped and the Pikmin put back in its everyday state (main+0xC4E158).
// - Game data (main+0x1EA24BC): +0x2F0 mode; spray counts; the juice fridge in SingleGameParams (+0x2F8 +0x15E8).
// Nothing runs while every option is at its default. Its thread waits while the F1 menu is open.
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "kernel.h"

int ui_open(void);
const char *ini_path(void);   // ini.c

static uint32_t g_base;
static volatile float g_day = 1, g_walk = 1, g_pik = 1, g_cap = 1, g_enemy = 1, g_fruit = 1;
static volatile int g_safe, g_lowg, g_dof = 1, g_carry, g_immortal, g_sprays, g_juice;
static volatile int g_bloom = 1, g_squeaky, g_skipcut;
static volatile int g_plimit = 100, g_parea = 100;   // Pikmin limit: the setting; the one the pools were made with
static volatile long g_skips;   // (cutscenes skipped: the report)
static volatile int g_hud = 15;   // HUD parts shown: bit 0 timer, 1 radar, 2 squad count, 3 subtitles

static uint32_t rd(uint32_t a) { uint32_t v; memcpy(&v, rt_mem + a, 4); return v; }
static float rf(uint32_t a) { float f; memcpy(&f, rt_mem + a, 4); return f; }
static void wf(uint32_t a, float f) { memcpy(rt_mem + a, &f, 4); }
static void wr(uint32_t a, uint32_t v) { memcpy(rt_mem + a, &v, 4); }
static int ok(uint32_t a, uint32_t n) {   // a..a+n readable guest memory
    if (a < 0x08000000u || (a & 3)) return 0;
    MemRegion r;
    kmem_query(a, &r);
    return r.state != MS_FREE && r.state != MS_IO && r.state != MS_INACCESSIBLE && (uint64_t)a + n <= (uint64_t)r.addr + r.size;
}

static float size_of(const char *v) {
    return !_stricmp(v, "tiny") ? .5f : !_stricmp(v, "small") ? .75f : !_stricmp(v, "big") ? 1.5f : !_stricmp(v, "huge") ? 2 : 1;
}
static int on(const char *v) { return atoi(v) != 0; }
// a setting from the menu or the ini; other keys are ignored
static int g_text;   // Text speed: -1 slow, 0 normal, 1 fast (type_wrap)
void gameopts_setting(const char *k, const char *v) {
    if (!strcmp(k, "day_length")) { float f = (float)atof(v); g_day = !_stricmp(v, "endless") ? 2000 : f < 1 ? 1 : f > 10 ? 10 : f; }
    else if (!strcmp(k, "walk_speed")) { float f = (float)atof(v); g_walk = f < 1 ? 1 : f > 2 ? 2 : f; }
    else if (!strcmp(k, "pikmin_size")) g_pik = size_of(v);
    else if (!strcmp(k, "captain_size")) g_cap = size_of(v);
    else if (!strcmp(k, "enemy_size")) g_enemy = size_of(v);
    else if (!strcmp(k, "captains_safe")) g_safe = on(v);
    else if (!strcmp(k, "fast_carry")) g_carry = on(v);
    else if (!strcmp(k, "immortal_pikmin")) g_immortal = on(v);
    else if (!strcmp(k, "infinite_sprays")) g_sprays = on(v);
    else if (!strcmp(k, "infinite_juice")) g_juice = on(v);
    else if (!strcmp(k, "low_gravity")) g_lowg = on(v);
    else if (!strcmp(k, "depth_of_field")) g_dof = on(v);
    else if (!strcmp(k, "giant_fruit")) g_fruit = on(v) ? 2 : 1;
    else if (!strcmp(k, "show_timer")) g_hud = on(v) ? g_hud | 1 : g_hud & ~1;
    else if (!strcmp(k, "show_radar")) g_hud = on(v) ? g_hud | 2 : g_hud & ~2;
    else if (!strcmp(k, "show_squad")) g_hud = on(v) ? g_hud | 4 : g_hud & ~4;
    else if (!strcmp(k, "subtitles")) g_hud = on(v) ? g_hud | 8 : g_hud & ~8;
    else if (!strcmp(k, "bloom")) g_bloom = on(v);
    else if (!strcmp(k, "squeaky")) g_squeaky = on(v);
    else if (!strcmp(k, "skip_cutscenes")) g_skipcut = on(v);
    else if (!strcmp(k, "text_speed")) g_text = !strcmp(v, "fast") ? 1 : !strcmp(v, "slow") ? -1 : 0;
    else if (!strcmp(k, "pikmin_limit")) { int n = atoi(v); g_plimit = n < 100 ? 100 : n > 200 ? 200 : n; }   // (250 out crashed: the collision lists, see gameopts_pool)
}
// Skip seen cutscenes. The game lets any demo be skipped with + (its DemoSkipFlags set is all ones on every file,
// so it keeps no "seen" record), so Koppile keeps one: the names of the demos that have played (3 letters, such as
// z00 the day's landing), one a line in koppile_seen_cutscenes.txt next to Koppile.ini, noted when each one ends,
// whether the option is on or not. hooks.c calls this every frame of the demo player with the current name ("" when
// none plays); for a name on the list the skip button is reported pressed, and the game skips as for the player's
// press. Movies (the opening) don't go through the demo player and are left as they are.
static char g_seen[2048] = "\n", g_cur[8];
static int g_seen_read, g_pressed;
static void seen_path(char *out, size_t n) {
    const char *ini = ini_path(), *sl = strrchr(ini, '\\'), *fs = strrchr(ini, '/');
    if (fs > sl) sl = fs;
    snprintf(out, n, "%.*skoppile_seen_cutscenes.txt", sl ? (int)(sl - ini + 1) : 0, ini);
}
static int seen(const char *nm) {
    char k[12];
    snprintf(k, sizeof k, "\n%s\n", nm);
    return strstr(g_seen, k) != NULL;
}
static void seen_add(const char *nm) { if (!seen(nm) && strlen(g_seen) + 10 < sizeof g_seen) strcat(strcat(g_seen, nm), "\n"); }
int gameopts_demo(const char *nm) {
    for (const char *p = nm; *p; p++) if (!isalnum((unsigned char)*p)) return 0;   // (not a demo name)
    char path[MAX_PATH];
    if (!g_seen_read) {
        g_seen_read = 1, seen_path(path, sizeof path);
        FILE *f = fopen(path, "r");
        char line[16];
        while (f && fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (*line && strlen(line) < 8) seen_add(line);
        }
        if (f) fclose(f);
    }
    if (strcmp(nm, g_cur)) {
        if (*g_cur && !seen(g_cur)) {
            seen_add(g_cur), seen_path(path, sizeof path);
            FILE *f = fopen(path, "a");
            if (f) fprintf(f, "%s\n", g_cur), fclose(f);
            LOG("[gameopts] cutscene %s played: noted as seen\n", g_cur);
        }
        strcpy(g_cur, nm), g_pressed = 0;
    }
    if (!g_skipcut || !*nm || !seen(nm)) return 0;
    if (!g_pressed) g_pressed = 1, g_skips++, LOG("[gameopts] skip seen cutscenes: %s seen before, skipped\n", nm);
    return 1;
}

// ---- named values
enum { W_WALK, W_CMIN, W_CMAX, W_DOF_FAR, W_DOF_NEAR };
static const struct { const char *name; int kind; } WANT[] = {
    {"testPlayerSpeed", W_WALK}, {"mCarryMin", W_CMIN}, {"mCarryMax", W_CMAX},
    {"dof_start_far", W_DOF_FAR}, {"dof_end_far", W_DOF_FAR}, {"dof_start_near", W_DOF_NEAR}, {"dof_end_near", W_DOF_NEAR}};
#define NWANT (int)(sizeof WANT / sizeof *WANT)
#define RING 65536
static volatile uint32_t g_ring[RING];
static volatile LONG g_rn;
void gameopts_note(uint32_t obj) { g_ring[(InterlockedIncrement(&g_rn) - 1) & (RING - 1)] = obj; }

typedef struct { uint32_t obj, name; int kind, age, held; uint32_t base, wrote; } Val;
static Val *g_v;
static int g_nv, g_vcap;
static int named(uint32_t a, const char *w) {
    size_t n = strlen(w) + 1;
    return a >= g_base && ok(a, (uint32_t)n) && !memcmp(rt_mem + a, w, n);
}
static int valid(uint32_t o, uint32_t name) { return ok(o, 0x60) && rd(o + 0x48) == o && (!name || rd(o + 0x34) == name); }
// the value a rule wants from the game's own (float or, for mCarryMax, integer bits); 0 when the option is off
static int rule(const Val *v, uint32_t base, uint32_t *out) {
    float b, f;
    memcpy(&b, &base, 4);
    switch (v->kind) {
    case W_WALK: if (g_walk == 1) return 0; f = b * g_walk; break;
    case W_DOF_FAR: if (g_dof) return 0; f = b * 1000; break;
    case W_DOF_NEAR: if (g_dof || b == 0) return 0; f = 0; break;
    case W_CMAX:   // carried at full speed by its fewest carriers: max = min of the same item
        if (!g_carry) return 0;
        for (int q = 0; q < g_nv; q++)
            if (g_v[q].kind == W_CMIN && rd(g_v[q].obj + 0x4C) == rd(v->obj + 0x4C)) {
                uint32_t m = rd(g_v[q].obj + 0x54);
                if ((int)m > 0 && (int)m < (int)base) { *out = m; return 1; }
                return 0;
            }
        return 0;
    default: return 0;
    }
    memcpy(out, &f, 4);
    return 1;
}
static void params_scan(void) {
    static LONG done;
    static int wait;
    LONG n = g_rn;
    if (n - done > RING) done = n - RING;
    for (; done < n; done++) {   // new objects: kept if their name is wanted
        uint32_t o = g_ring[done & (RING - 1)];
        // (noted as its constructor starts: not built yet, tried again next time, three times at most)
        if (!valid(o, 0)) { if (wait++ < 3) break; wait = 0; continue; }
        wait = 0;
        uint32_t nm = rd(o + 0x34);
        if (rd(o + 0x3C) != nm) continue;
        static int names = -1;   // KOPPILE_GAMEOPTS_NAMES=1: every value's name and value as made (research)
        if (names < 0) names = getenv("KOPPILE_GAMEOPTS_NAMES") != NULL;
        if (names && nm >= g_base && ok(nm, 64) && memchr(rt_mem + nm, 0, 64))
            LOG("[names] %s = %08x (%g)\n", (const char *)(rt_mem + nm), rd(o + 0x54), rf(o + 0x54));
        int k = 0;
        while (k < NWANT && !named(nm, WANT[k].name)) k++;
        if (k == NWANT) continue;
        int i = 0;
        while (i < g_nv && g_v[i].obj != o) i++;
        if (i == g_nv) {
            if (g_nv == g_vcap) {
                Val *p = realloc(g_v, (g_vcap ? g_vcap * 2 : 256) * sizeof *p);
                if (!p) return;
                g_v = p, g_vcap = g_vcap ? g_vcap * 2 : 256;
            }
            g_nv++;
        }
        g_v[i] = (Val){o, nm, WANT[k].kind, 0, 0, 0, 0};
    }
    for (int i = 0; i < g_nv; i++) {
        Val *v = &g_v[i];
        if (!valid(v->obj, v->name)) { g_v[i--] = g_v[--g_nv]; continue; }
        if (v->age < 20) { v->age++; continue; }   // (a second: a data file may still set it)
        uint32_t cur = rd(v->obj + 0x54), want;
        if (v->held && cur != v->wrote) v->held = 0;   // the game wrote it again: its new value is the base
        uint32_t base = v->held ? v->base : cur;
        if (rule(v, base, &want)) {
            if (cur != want) wr(v->obj + 0x54, want);
            v->base = base, v->wrote = want, v->held = 1;
        } else if (v->held) wr(v->obj + 0x54, v->base), v->held = 0;
    }
}

// ---- the day clock running now: its step a frame divided by the day length
static int g_day_seen;   // (the report: 0 no timer, 1 not a day length, 2 a day)
static uint32_t timer_mgr(void) {   // main+0xE0BFF0 + the word at main+0xE0C058: the GOT slot of the instance pointer
    uint32_t got = g_base + 0xE0BFF0u + rd(g_base + 0xE0C058u);
    if (!ok(got, 4) || !ok(rd(got), 4)) return 0;
    uint32_t p = rd(rd(got));
    return ok(p, 252) ? p : 0;
}
static void day_scan(void) {
    static uint32_t obj, wrote;
    static float base;
    static int held;
    uint32_t p = timer_mgr();
    if (p != obj) obj = p, held = 0;
    if (!p) return;
    float len = rf(p + 228), st = rf(p + 232);
    // (a mission's timer uses the same pair: only in Story, game data mode 0; the mMinutesPerDay values are freed
    // once the area is loaded, so they can't tell)
    uint32_t gd = rd(g_base + 0x1EA24BCu);
    int day = ok(gd, 0x300) && rd(gd + 0x2F0) == 0 && len > 1 && len < 100;
    g_day_seen = day + 1;
    if (!day || !(st > 0 && st < 1)) { held = 0; return; }
    uint32_t stb = rd(p + 232);
    if (held && stb != wrote) held = 0;
    if (!held) base = st;
    if (g_day != 1) {
        wf(p + 232, base / g_day);
        wrote = rd(p + 232), held = 1;
    } else if (held) wf(p + 232, base), held = 0;
}

// ---- movers: sizes, captains' health, and the Pikmin for the removal wrapper
enum { C_NONE, C_PIK, C_CAP, C_ENEMY, C_FRUIT };
typedef struct { uint32_t m, owner; int cls; float base, wrote; } Mov;
#define MOVN 4096
static Mov g_m[MOVN];
static int g_nm;
static uint32_t g_lo, g_hi;
static int is_cap(uint32_t m) {   // captains walk at testPlayerSpeed: 160 times the walk speed
    float v = rf(m + 0x70);
    return fabsf(v - 160) < .5f || fabsf(v - 200) < .5f || fabsf(v - 240) < .5f || fabsf(v - 320) < .5f;
}
// an enemy class's first function loads main+0x17473B4: ldr rd, [pc, #imm] (the offset), then ldr rx, [pc, rd]
static int is_enemy(uint32_t vt) {
    static struct { uint32_t vt; int e; } c[256];
    static int n;
    for (int i = 0; i < n; i++) if (c[i].vt == vt) return c[i].e;
    int e = 0;
    uint32_t f = rd(vt);
    if (f >= g_base && f < g_base + 0x1000000u && ok(f, 160 * 4))
        for (int i = 0; i < 120 && !e; i++) {
            uint32_t pc = f + i * 4, w = rd(pc);
            if ((w & 0x0F7F0000u) != 0x051F0000u) continue;
            uint32_t off = w & 0xFFF, lit = rd((w & 0x00800000u) ? pc + 8 + off : pc + 8 - off), rdn = (w >> 12) & 15;
            for (int k = 1; k < 24; k++) {
                uint32_t x = rd(pc + k * 4);
                if ((x & 0x0FFF0FFFu) == (0x079F0000u | rdn) && pc + k * 4 + 8 + lit == g_base + 0x17473B4u) { e = 1; break; }
            }
        }
    if (n < 256) c[n].vt = vt, c[n].e = e, n++;
    return e;
}
// fruit: 24 sibling owner classes main+0x163DE58 .. 0x1648718, 0x6C0 apart (117 of their first 120 virtual functions
// the same; found by scaling mover classes in Mission 1: the cherries' class, then its siblings in the binary)
static int is_fruit(uint32_t vt) {
    uint32_t o = vt - g_base - 0x163DE58u;
    return o <= 23 * 0x6C0u && o % 0x6C0u == 0;
}
static int classify(uint32_t m, uint32_t *owner) {
    uint32_t b = rd(m + 0x98);
    if (!ok(b, 0x170)) return C_NONE;
    uint32_t ow = rd(b + 0x160);
    if (!ok(ow, 4) || m < ow || m - ow > 0x800) return C_NONE;
    uint32_t vt = rd(ow);
    if (!ok(vt, 16)) return C_NONE;
    *owner = ow;
    if (vt == g_base + 0x16E3160u) return is_cap(m) ? C_CAP : C_PIK;
    if (is_fruit(vt)) return C_FRUIT;
    return is_enemy(vt) ? C_ENEMY : C_NONE;
}
static int mover_at(uint32_t m) {
    if (rd(m) != g_base + 0x16D7C44u || rd(m + 0x7C) != 0x3E99999Au) return 0;   // (0.3)
    uint32_t dt = rd(m + 0x80);
    return dt == 0x3D088889u || dt == 0x3C888889u || dt == 0x3C088889u;          // (1/30, 1/60, 1/120)
}
// KOPPILE_GAMEOPTS_CLASSES=1 (research): the owner classes of movers that are none of the above, with a count and a
// scale, in the report
static struct { uint32_t vt; int n; float scale; } g_other[64];
static int g_nother, g_classes = -1;
static void other_note(uint32_t m) {
    uint32_t b = rd(m + 0x98), ow = ok(b, 0x170) ? rd(b + 0x160) : 0, vt = ok(ow, 4) ? rd(ow) : 0;
    int i = 0;
    while (i < g_nother && g_other[i].vt != vt) i++;
    if (i == g_nother) { if (g_nother == 64) return; g_other[g_nother++] = (typeof(g_other[0])){vt, 0, rf(m + 0x64)}; }
    g_other[i].n++;
}
// every mover, in the writable memory where they were last time (the whole space when none)
static double g_scan_ms;
static void movers_find(void) {
    static Mov nw[MOVN];
    static int pass;
    int n = 0;
    g_nother = 0;
    if (++pass % 10 == 0) g_lo = g_hi = 0;   // (now and then everywhere: creatures made away from the others)
    ULONGLONG t0 = GetTickCount64();
    uint32_t lo = g_lo ? g_lo : 0x10000000u, hi = g_hi ? g_hi : 0xF0000000u, l2 = ~0u, h2 = 0;
    for (uint64_t a = lo; a < hi && n < MOVN;) {
        MemRegion r;
        kmem_query((uint32_t)a, &r);
        if (!r.size) break;
        uint64_t s = r.addr < lo ? lo : r.addr, e = (uint64_t)r.addr + r.size > hi ? hi : (uint64_t)r.addr + r.size;
        if (r.state != MS_FREE && r.state != MS_IO && r.state != MS_INACCESSIBLE && (r.perm & PERM_W))
            for (uint64_t p = (s + 3) & ~3ull; p + 0x84 <= e && n < MOVN; p += 4) {
                if (rd((uint32_t)p) != g_base + 0x16D7C44u || !mover_at((uint32_t)p)) continue;
                uint32_t m = (uint32_t)p, ow = 0;
                int k = 0;
                while (k < g_nm && g_m[k].m != m) k++;
                int c = k < g_nm ? g_m[k].cls : classify(m, &ow);
                if (c == C_NONE) { if (g_classes > 0) other_note(m); continue; }
                nw[n++] = k < g_nm ? g_m[k] : (Mov){m, ow, c, 0, 0};
                if (m < l2) l2 = m;
                if (m > h2) h2 = m;
            }
        a = (uint64_t)r.addr + r.size;
    }
    memcpy(g_m, nw, n * sizeof *nw);
    g_nm = n;
    if (n) g_lo = (l2 > 0x12000000u ? l2 - 0x2000000u : 0x10000000u) & ~0xFFFu, g_hi = h2 < 0xEE000000u ? h2 + 0x2000000u : 0xF0000000u;
    else g_lo = g_hi = 0;
    if (!lo || lo == 0x10000000u) g_scan_ms = (double)(GetTickCount64() - t0);
}
static void sizes_apply(void) {
    for (int i = 0; i < g_nm; i++) {
        Mov *v = &g_m[i];
        if (!ok(v->m, 0xA0) || !mover_at(v->m)) continue;
        float cur = rf(v->m + 0x64);
        if (!(cur > .01f && cur < 20)) continue;
        if (v->wrote == 0 || cur != v->wrote) {   // the game's own scale (new, or it set it again)
            v->base = cur, v->wrote = 0;
            if (v->cls == C_PIK && is_cap(v->m)) v->cls = C_CAP;
            else if (v->cls == C_CAP && !is_cap(v->m)) v->cls = C_PIK;
        }
        float k = v->cls == C_PIK ? g_pik : v->cls == C_CAP ? g_cap : v->cls == C_FRUIT ? g_fruit : g_enemy, want = v->base * k;
        if (k == 1 && v->wrote == 0) continue;
        if (cur != want) wf(v->m + 0x64, want), wf(v->m + 0x68, want), wf(v->m + 0x6C, want);
        v->wrote = k == 1 ? 0 : want;
    }
}
static void captains_hold(void) {
    for (int i = 0; i < g_nm; i++) {
        uint32_t o = g_m[i].owner;
        if (g_m[i].cls != C_CAP || !ok(o, 0x400) || rd(o) != g_base + 0x16E3160u) continue;
        float h = rf(o + 0x3A8), mx = rf(o + 0x3AC);
        if (mx >= 1 && mx <= 2000 && h > 0 && h < mx) wf(o + 0x3A8, mx);
    }
}

// ---- low gravity throws: the four path step constants (literal words the code loads), halved
static void throws_scan(void) {
    static const uint32_t A[4] = {0xC62304, 0xC62308, 0xC6290C, 0xC62EB4};
    static uint32_t base[4];
    static int held;
    if (g_lowg == held) return;
    for (int i = 0; i < 4; i++) {
        if (!held) base[i] = rd(g_base + A[i]);
        float f;
        memcpy(&f, &base[i], 4);
        if (!(f > .005f && f < .2f)) return;
    }
    for (int i = 0; i < 4; i++) {
        float f;
        memcpy(&f, &base[i], 4);
        if (g_lowg) wf(g_base + A[i], f * .5f);
        else wr(g_base + A[i], base[i]);
    }
    held = g_lowg;
}

// ---- immortal Pikmin: the removal of a Pikmin asked by a deadly state (or by code before the Pikmin's own: an enemy
// swallowing it) is skipped; going into an Onion, or everything cleared at once, goes through
static GuestFn g_kill;
static volatile LONG g_saved;
static int deadly(uint32_t lr) {
    static const uint32_t in_states[] = {0xBF114C, 0xBF11E0, 0xC584AC, 0xC59070, 0xC5ADF0, 0xC5BDAC, 0xC5FC64,
                                        0xC66B8C, 0xC6B310, 0xC6BAA4};
    uint32_t o = lr - g_base;
    for (size_t i = 0; i < sizeof in_states / sizeof *in_states; i++) if (o == in_states[i]) return 1;
    return o < 0xBE0000;
}
static int is_state(uint32_t st, uint32_t pik) {   // a PikminFSM state of this Pikmin (not the FSM itself)
    if (!ok(st, 0x60) || rd(st + 0x5C) != pik) return 0;
    uint32_t v = rd(st) - g_base;
    return v > 0x16EC500u && v < 0x16F3600u;
}
static uint32_t pik_state(Cpu *c, uint32_t pik) {
    for (int i = 4; i < 12; i++) if (is_state(c->r[i], pik)) return c->r[i];
    uint32_t m = rd(pik + 0x6C0);
    if (!ok(m, 0x60) || rd(m) != g_base + 0x16EC500u) return 0;
    uint32_t q = rd(m + 0x40);
    return is_state(q, pik) ? q : 0;
}
static void kill_wrap(Cpu *c) {
    uint32_t a = c->r[1], why = c->r[2], lr = c->r[14];
    if (g_immortal && why && ok(a, 0x600) && rd(a) == g_base + 0x16E3160u && !is_cap(a + 0x5B8) && deadly(lr)) {
        InterlockedIncrement(&g_saved);
        uint32_t st = pik_state(c, a);
        GuestFn back = dispatch_lookup(g_base + 0xC4E158u);   // the everyday state again (else it stays hidden)
        if (back && st) {
            uint32_t sv[16];
            memcpy(sv, c->r, sizeof sv);
            c->r[0] = st;
            back(c);
            memcpy(c->r, sv, sizeof sv);
        }
        c->r[0] = 0;
        return;
    }
    g_kill(c);
}
static void kills_hook(void) {
    if (!g_immortal || g_kill) return;
    if (!g_nm) movers_find();
    for (int i = 0; i < g_nm && !g_kill; i++) {
        uint32_t o = g_m[i].owner;
        if (g_m[i].cls != C_PIK || !ok(o, 0x380) || rd(o) != g_base + 0x16E3160u) continue;
        uint32_t mg = rd(o + 0x370);
        if (!ok(mg, 4) || !ok(rd(mg), 0x40)) continue;
        uint32_t f = rd(rd(mg) + 0x34);
        if (!dispatch_lookup(f)) continue;
        g_kill = dispatch_override(f, kill_wrap);
        LOG("[gameopts] Pikmin removal wrapped (%08x)\n", f);
    }
}

// ---- HUD parts (Gameplay > Show timer / radar / squad count, Subtitles): the layouts' Pane::Draw (main+0xFDC708,
// virtual: slot +0x50) wrapped; a pane named below, under the parent named, isn't drawn (its children neither). Pane:
// parent +0x0C, flags +0x40 (bit 0 visible), name +0x88. Panes from romfs lyt/common.szs HUDCommon / HUD /
// MessageDemo_01 / GameMovie.bflyt, parts.szs PaPikChange.
static const struct { const char *pane, *parent; int bit; } HUD[] = {
    {"Pa_SunMeter_00", "N_T_00", 1},      // Story: the sun's path across the day
    {"Pa_Timer_00", "N_RT_00", 1},        // Mission / Bingo: the time left (DRCmenu has one too: a parent of its own)
    {"Pa_MiniMap_00", "N_RDSplit_01", 2},
    {"N_pikAll_00", "N_Born_01", 4},      // squad / field counts (the Pikmin type to throw stays)
    // Subtitles: the parts, not their holders (N_Text_00 / Null_00 under RootPane are also fruit, captain-down,
    // Bingo and staff roll text); these pairs are only in MessageDemo_01 (cutscene lines) and GameMovie (movie
    // captions) of every layout in romfs lyt/ (and the unused MessageTest). The epilogue's CaptionWindow_00 isn't
    // covered: its TextBox_00 under RootPane is the staff roll's too.
    {"Pa_Text_00", "N_Text_00", 8}, {"Pa_Text_01", "N_Text_00", 8}, {"Pa_Text_02", "N_Text_00", 8},
    {"TextBox_00", "Null_00", 8}, {"TextBox_01", "Null_00", 8}};
static GuestFn g_draw;
static volatile long g_hidden;   // (panes not drawn: the report)
static int pane_is(uint32_t p, const char *n) { size_t l = strlen(n) + 1; return ok(p, 0xA0) && !memcmp(rt_mem + p + 0x88, n, l); }
static void draw_wrap(Cpu *c) {
    uint32_t p = c->r[0];
    if (g_hud != 15 && ok(p, 0xA0) && (rt_mem[p + 0x88] == 'P' || rt_mem[p + 0x88] == 'N' || rt_mem[p + 0x88] == 'T'))
        for (size_t i = 0; i < sizeof HUD / sizeof *HUD; i++)
            if (!(g_hud & HUD[i].bit) && pane_is(p, HUD[i].pane) && pane_is(rd(p + 0x0C), HUD[i].parent)) { g_hidden++; return; }
    g_draw(c);
}
// Text speed (Gameplay): the message window's typewriter (main+0x9AD434, reached only through its part's vtable slot
// main+0x9AD42C): a tick (+0xBC) steps once a call and letter i starts when it equals ceil(start[i]) (+0xD0), its
// pauses (+0xF4) count calls too, and it ends when the tick passes +0xC0. Fast runs it twice an update, Slow every other
// update; each letter's pop-in animation plays as before (the layout's).
static GuestFn g_type;
static void type_wrap(Cpu *c) {
    static unsigned n;
    if (g_text < 0 && (n++ & 1)) return;
    uint32_t r0 = c->r[0];
    g_type(c);
    if (g_text > 0) c->r[0] = r0, g_type(c);
}
static void type_hook(void) {
    if (!g_text || g_type) return;
    uint32_t f = g_base + 0x9AD42Cu;
    if (!(g_type = dispatch_lookup(f))) return;
    dispatch_override(f, type_wrap);
    LOG("[gameopts] text speed: the message typewriter wrapped (main+0x9AD42C)\n");
}
// Ultrawide (Display > Aspect ratio): sead's PerspectiveProjection rebuilds its cached matrix (vtable +0x30,
// main+0x10E6E3C, reached only through it) from near +0x94, far +0x98, tan(fovy/2) +0xA8 and aspect +0xAC, when its
// dirty byte +4 is set (getDeviceProjectionMatrix main+0x10E6770). Every 16:9 one, 3D and layout, is rebuilt at the
// window's aspect and the field put back (other readers keep 16:9); vk.c stretches the image over the window, so the
// HUD keeps its size in the middle 16:9 and the 3D shows more at the sides. On a change, each one seen is made dirty.
float render_wide_aspect(void);   // vk.c: the window's width / height with Ultrawide on and a window wider than 16:9, else 0
static GuestFn g_proj;
static uint32_t g_projs[512];
static volatile long g_nproj, g_widened;
static void proj_wrap(Cpu *c) {
    uint32_t p = c->r[0];
    float a = ok(p, 0xB0) ? rf(p + 0xAC) : 0, want = render_wide_aspect();
    if (fabsf(a - 16.f / 9) > 1e-3f) { g_proj(c); return; }
    long i = 0;
    for (; i < g_nproj && g_projs[i] != p; i++) {}
    if (i == g_nproj && i < 512) g_projs[i] = p, g_nproj = i + 1;
    if (!want) { g_proj(c); return; }
    wf(p + 0xAC, want), g_proj(c), wf(p + 0xAC, a), g_widened++;
}
static void uw_apply(void) {
    static float was;
    if (!g_proj && (g_proj = dispatch_lookup(g_base + 0x10E6E3Cu))) {
        dispatch_override(g_base + 0x10E6E3Cu, proj_wrap);
        LOG("[gameopts] perspective rebuild wrapped (main+0x10E6E3C)\n");
    }
    float w = render_wide_aspect();
    if (w == was) return;
    was = w;
    for (long i = 0; i < g_nproj; i++) if (ok(g_projs[i], 0xB0)) rt_mem[g_projs[i] + 4] = 1;
    LOG("[gameopts] aspect %g: %ld perspective projections rebuilt\n", w ? w : 16.f / 9, g_nproj);
}
static void hud_hook(void) {
    if (g_hud == 15 || g_draw) return;
    uint32_t f = g_base + 0xFDC708u;
    if (!(g_draw = dispatch_lookup(f))) return;   // (set before the wrapper can run)
    dispatch_override(f, draw_wrap);
    LOG("[gameopts] HUD pane drawing wrapped (main+0xFDC708)\n");
}

// ---- sprays and juice, in the game-data manager
static void hold_count(uint32_t a, uint32_t *at, int *held) {
    if (!ok(a, 4)) return;
    int v = (int)rd(a);
    if (v < 0 || v > 99) return;
    if (*at != a) *at = a, *held = v > 0 ? v : 1;   // (always at least one)
    if (v > *held) *held = v;
    if (v < *held) wr(a, (uint32_t)*held);
}
static void data_scan(void) {
    static uint32_t at[2], jat;
    static int held[2], jn, lm = -1;
    uint32_t m = rd(g_base + 0x1EA24BCu);
    if (!ok(m, 0x7C00)) { at[0] = at[1] = jat = 0; return; }
    int mode = (int)rd(m + 0x2F0);
    if (mode != lm) lm = mode, at[0] = at[1] = jat = 0;
    if (!g_sprays) at[0] = at[1] = 0;
    else if (mode == 0) hold_count(m + 0x880, &at[0], &held[0]);
    else if (mode == 1 || mode == 2) hold_count(m + 0x32A8, &at[0], &held[0]);
    else if (mode == 3) hold_count(m + 0x7BC0, &at[0], &held[0]), hold_count(m + 0x7BC4, &at[1], &held[1]);
    // the fridge: count, room, list of bottle pointers, free list; a bottle is four floats. One drunk is put back.
    uint32_t f = m + 0x2F8 + 0x15E8;
    if (!g_juice || mode != 0) { jat = 0; return; }
    int n = (int)rd(f), cap = (int)rd(f + 4);
    uint32_t list = rd(f + 8);
    if (n < 0 || cap < 1 || cap > 200 || n > cap || !ok(list, (uint32_t)cap * 4)) { jat = 0; return; }
    if (jat != f) jat = f, jn = n;
    if (n > jn) jn = n;
    while (n < jn) {
        uint32_t b = rd(f + 12);
        if (!ok(b, 16)) break;
        float col[4] = {1, .8f, .3f, 1};
        if (n > 0 && ok(rd(list + (n - 1) * 4), 16)) memcpy(col, rt_mem + rd(list + (n - 1) * 4), 16);
        wr(f + 12, rd(b));
        memcpy(rt_mem + b, col, 16);
        wr(list + n * 4, b);
        wr(f, (uint32_t)++n);
    }
}

// ---- Bloom (Graphics): agl's bloom objects keep their AAMP parameters (romfs aglparam.szs blm_default.baglblm) live
// as Parameter objects: vtable, name hash (crc32), next, value. A bloom object is found by its ex_iteration (hash
// cf0276b7, followed by enable_depth_clamp fcbbdd44: the bool vtable); its enable (f3a0c832) is within 0x400 of it
// and is held at 0 while the row is off. Two live on the title (found with KOPPILE_GAMEOPTS_HASH).
static struct { uint32_t at, base; } g_blm[8];
static int g_nblm;
static int blm_valid(uint32_t e) { return ok(e - 4, 16) && rd(e) == 0xF3A0C832u && rd(e + 8) <= 1; }
static void bloom_find(void) {
    int n = 0;
    for (uint64_t a = 0x10000000u; a < 0xF0000000u && n < 8;) {
        MemRegion r;
        kmem_query((uint32_t)a, &r);
        if (!r.size) break;
        if (r.state != MS_FREE && r.state != MS_IO && r.state != MS_INACCESSIBLE && (r.perm & PERM_W))
            for (uint64_t p = r.addr + 0x400; p + 0x400 <= (uint64_t)r.addr + r.size && n < 8; p += 4) {
                if (rd((uint32_t)p) != 0xCF0276B7u || rd((uint32_t)p + 0x10) != 0xFCBBDD44u) continue;
                uint32_t vt = rd((uint32_t)p + 0x0C);
                for (uint32_t e = (uint32_t)p - 0x400; e < (uint32_t)p + 0x400; e += 4)
                    if (rd(e) == 0xF3A0C832u && rd(e - 4) == vt && blm_valid(e)) {
                        int k = 0;
                        while (k < g_nblm && g_blm[k].at != e) k++;
                        uint32_t base = k < g_nblm ? g_blm[k].base : rd(e + 8);
                        g_blm[n].at = e, g_blm[n].base = base, n++;
                        break;
                    }
            }
        a = (uint64_t)r.addr + r.size;
    }
    if (n != g_nblm) LOG("[gameopts] bloom: %d objects\n", n);
    g_nblm = n;
}
static void bloom_apply(void) {
    static ULONGLONG t;
    static int held;
    if (g_bloom && !held) return;
    if (!g_bloom && GetTickCount64() - t > 3000) t = GetTickCount64(), bloom_find();   // (areas make new ones)
    for (int i = 0; i < g_nblm; i++) {
        uint32_t e = g_blm[i].at;
        if (!blm_valid(e)) continue;
        if (!g_bloom) { if (rd(e + 8)) g_blm[i].base = 1; wr(e + 8, 0); }
        else wr(e + 8, g_blm[i].base);
    }
    held = !g_bloom;
}

// ---- Squeaky voices (Silly): the voices are waves in the sound archive's wave archive 0 (romfs
// CMCmn/audio/audiores: CarrotAudio.bfsar's file 349, in GROUP_STATIC.bfgrp, loaded whole into memory). Its waves
// below are the ones only voices play: sounds on PLAYER_PKVOICE* / PLAYER_PLVOICE* / PLAYER_MESSAGE_VOICE, or named
// as a captain's or Pikmin's voice (Player[A-E]Vo, Pikmin*Vo, *MessageVoice: cutscene lines play on PLAYER_DEMO_SE),
// through their bfwsd note tables, and the voice banks (BANK_PikminVoice, BANK_*MessageVoice*); a wave any other
// sound plays is left out, and so are enemies' voices. Found with build/tmp/research/bfsar.py (local). The
// archive is found in memory by its header and wave count; audio.c pitches a voice up while one of its buffers is in
// these waves.
static const uint16_t VOICE_WAVES[][2] = {{18, 21}, {33, 44}, {46, 128}, {130, 132}, {135, 353}, {355, 613}, {621, 653}, {714, 1134}, {1684, 1684}, {1686, 1686}, {1689, 1689}, {1691, 1691}, {1694, 1697}, {1706, 1707}, {1709, 1713}, {1715, 1718}, {1722, 1722}, {1724, 1731}, {1734, 1762}, {1796, 1913}, {3113, 3359}};
#define NVW (int)(sizeof VOICE_WAVES / sizeof *VOICE_WAVES)
static uint32_t g_warc;
static int warc_at(uint32_t p) {   // FWAR, BOM fffe, header 0x40, two sections (INFO, FILE); INFO's wave count 3897
    if (!ok(p, 0x40) || rd(p) != 0x52415746u || rd(p + 4) != 0x0040FEFFu || (rd(p + 0x10) & 0xFFFF) != 2) return 0;
    uint32_t info = p + rd(p + 0x18), file = p + rd(p + 0x24), size = rd(p + 0x0C);
    return (rd(p + 0x14) & 0xFFFF) == 0x6800 && (rd(p + 0x20) & 0xFFFF) == 0x6801 && ok(p, size) &&
           ok(info, 12 + 3897 * 12) && rd(info + 8) == 3897 && file > info && file < p + size;
}
void audio_squeaky(const uint32_t *ranges, int n, float k);
static void squeaky_apply(void) {
    static ULONGLONG t;
    static int held;
    if (!g_squeaky) { if (held) audio_squeaky(NULL, 0, 1), held = 0; return; }
    if (held && warc_at(g_warc)) return;
    if (t && GetTickCount64() - t < 5000) return;   // (the sound data loads once, early in the boot)
    t = GetTickCount64();
    g_warc = 0;
    for (uint64_t a = 0x10000000u; a < 0xF0000000u && !g_warc;) {
        MemRegion r;
        kmem_query((uint32_t)a, &r);
        if (!r.size) break;
        if (r.state != MS_FREE && r.state != MS_IO && r.state != MS_INACCESSIBLE && (r.perm & PERM_W))
            for (uint64_t p = r.addr; p + 0x40 <= (uint64_t)r.addr + r.size; p += 4)
                if (rd((uint32_t)p) == 0x52415746u && warc_at((uint32_t)p)) { g_warc = (uint32_t)p; break; }
        a = (uint64_t)r.addr + r.size;
    }
    if (!g_warc) { if (held) audio_squeaky(NULL, 0, 1), held = 0; return; }
    uint32_t info = g_warc + rd(g_warc + 0x18) + 8, file = g_warc + rd(g_warc + 0x24) + 8, rg[2 * NVW];
    for (int i = 0; i < NVW; i++) {   // (entry k at info + 4 + 12k: type, offset from the FILE body, size; in order)
        uint32_t lo = info + 4 + VOICE_WAVES[i][0] * 12, hi = info + 4 + VOICE_WAVES[i][1] * 12;
        rg[2 * i] = file + rd(lo + 4), rg[2 * i + 1] = file + rd(hi + 4) + rd(hi + 8);
    }
    audio_squeaky(rg, NVW, 1.5f);
    held = 1;
    LOG("[gameopts] squeaky voices: wave archive at %08x, %d voice ranges (%08x..%08x)\n", g_warc, NVW, rg[0], rg[2 * NVW - 1]);
}

// ---- Unlock all (Cheats > Progress): ORs in what a finished save has. The owner's day-35 save: OpenAreaFlag 1f; in
// MissionParams (game data +0x31D4; main+0xDF703C names its fields) rule flags +0x6CC 58, Poko / Teki / Boss stage bits
// +0x6D0 / +0x6D4 / +0x6D8 7fff / 7fff / 3f. A new save has 01 and 18 / 1f / 1f / 0. Missions are shared (mission.sav),
// so they open at any time; the areas only with a Story file loaded (memory holds defaults before). The game writes
// both at its next save. Returns bit 0 missions, bit 1 Story areas. (Called from the F1 menu: the game is paused.)
int ach_story_ready(void);
int gameopts_unlock(void) {
    uint32_t m = g_base ? rd(g_base + 0x1EA24BCu) : 0;
    if (!ok(m, 0x38B0)) return 0;
    rt_mem[m + 0x38A0] |= 0x58;
    wr(m + 0x38A4, rd(m + 0x38A4) | 0x7FFF), wr(m + 0x38A8, rd(m + 0x38A8) | 0x7FFF), wr(m + 0x38AC, rd(m + 0x38AC) | 0x3F);
    int r = 1;
    if (rd(m + 0x2F0) == 0 && ach_story_ready()) rt_mem[m + 0x2F8 + 0x8F9] |= 0x1F, r |= 2;
    LOG("[gameopts] unlock all: missions%s; areas %02x, stages %08x %08x %08x\n", r & 2 ? " and Story areas" : " (no Story file loaded)",
        rt_mem[m + 0x2F8 + 0x8F9], rd(m + 0x38A4), rd(m + 0x38A8), rd(m + 0x38AC));
    return r;
}

// ---- Pikmin limit (Gameplay). The game sizes everything a Pikmin needs for 100 Pikmin + 5 (the captains), so each
// part gets (limit - 100) more:
//   - pools an area makes through the shared virtual main+0x99DC88(manager, heap, ?, count): three ask 105 (the Pikmin
//     and captains, and two per-Pikmin parts);
//   - a singleton's free list of 105 items made with no out-of-items check (gameopts_pool, a hook site);
//   - the game's own caps mMaxPikminNumEasy / Normal / Hard (100 / 100 / 60: named values made at boot that the
//     constructor hook misses, found once by name pointer; Hard keeps its 60 %);
//   - the Onion menu's room left, 100 (60) minus every count, built into its code (patches/pikmin_limit.txt).
// Not raised: each physics worker's contact list (main+0xE9FB00: 0x2800 records, no full check). Pikmin leaving the
// Onion pile up, about n^2/2 contacts shared by 3 workers: 200 out ran, 250 wrote through null. Hence 200 at most.
static GuestFn g_pools;
static uint32_t g_pmax[3];
static void pools_wrap(Cpu *c) {
    if (c->r[3] == 105 && g_plimit > 100) {
        c->r[3] += g_plimit - 100;
        LOG("[gameopts] Pikmin limit: a pool of 105 made with %u (vtable main+%x)\n", c->r[3], rd(c->r[0]) - g_base);
    }
    g_pools(c);
}
// the hook site: r1 = 105 about to be stored as the capacity, r9 the owner; +0x1ee8 its items (0x78 bytes, linked in
// order, the last one's next 0). Ours are linked after the last; the game's teardown frees only its own block and empties
// the list, so the same memory serves every area.
void gameopts_pool(Cpu *c) {
    int extra = g_plimit - 100;
    static uint32_t mem;
    if (c->r[1] != 105) return;
    g_parea = 100;   // (the caps follow the pools: a limit changed in an area waits for the next one)
    if (extra <= 0) return;
    if (!mem) {
        uint32_t a = kmem_find_free(KERNEL_BASE, KERNEL_BASE + KERNEL_SIZE, 0x5000);   // (170 items: room for 100 more)
        if (!a || kmem_map(a, 0x5000, MS_NORMAL, PERM_RW)) { LOG("[gameopts] Pikmin limit: no memory for the pool\n"); return; }
        mem = a;
    }
    uint32_t items = rd(c->r[9] + 0x1ee8);
    if (!items || rd(items + 104 * 0x78)) { LOG("[gameopts] Pikmin limit: the pool isn't as expected, left at 105\n"); return; }
    for (int i = 0; i < extra; i++) wr(mem + i * 0x78, i + 1 < extra ? mem + (i + 1) * 0x78 : 0);
    wr(items + 104 * 0x78, mem);
    c->r[1] = 105 + extra, g_parea = g_plimit;
    LOG("[gameopts] Pikmin limit: the free-list pool made with %u\n", c->r[1]);
}
static void plimit_apply(void) {
    if (!g_pools && (g_pools = dispatch_lookup(g_base + 0x99DC88u))) dispatch_override(g_base + 0x99DC88u, pools_wrap);
    int lim = g_parea;
    static const uint32_t NM[3] = {0x142674Bu, 0x146DCCAu, 0x143AD81u};   // the three names' strings in main
    static int looks, wait;
    // a scan of writable memory (obj+0x34 and +0x3C hold the name, +0x48 obj), every 10 s until found, 6 times at most
    if (!g_pmax[1] && lim != 100 && g_rn > 100 && looks < 6 && wait-- <= 0) {
        looks++, wait = 200;
        ULONGLONG t0 = GetTickCount64();
        for (uint64_t a = 0x08000000u; a < 0xF0000000u;) {
            MemRegion r;
            kmem_query((uint32_t)a, &r);
            if (!r.size) break;
            if (r.state != MS_FREE && r.state != MS_IO && r.state != MS_INACCESSIBLE && (r.perm & PERM_W))
                for (uint64_t p = r.addr; p + 0x60 <= (uint64_t)r.addr + r.size; p += 4)
                    for (int k = 0; k < 3; k++)
                        if (rd((uint32_t)p + 0x34) == g_base + NM[k] && rd((uint32_t)p + 0x3C) == g_base + NM[k] && rd((uint32_t)p + 0x48) == (uint32_t)p)
                            g_pmax[k] = (uint32_t)p;
            a = (uint64_t)r.addr + r.size;
        }
        LOG("[gameopts] Pikmin caps at %08x %08x %08x (%llu ms): %d %d %d\n", g_pmax[0], g_pmax[1], g_pmax[2], GetTickCount64() - t0,
            g_pmax[0] ? (int)rd(g_pmax[0] + 0x54) : -1, g_pmax[1] ? (int)rd(g_pmax[1] + 0x54) : -1, g_pmax[2] ? (int)rd(g_pmax[2] + 0x54) : -1);
    }
    for (int k = 0; k < 3; k++) {
        uint32_t o = g_pmax[k], want = k == 2 ? lim * 60 / 100 : lim;
        if (o && valid(o, g_base + NM[k]) && rd(o + 0x54) != want) wr(o + 0x54, want), LOG("[gameopts] Pikmin cap %d = %u\n", k, want);
    }
    // the Onion menu's own 100 / 60 (patches/pikmin_limit.txt names the sites; gen.py makes them rt_imm values)
    static int menu = 100;
    if (menu != lim) {
        int n = 0;
        for (int k = 0; k < koppile_imm_count; k++) {
            uint32_t w, off = koppile_imm_sites[k];
            if (off < 0xBC3E00u || off > 0xBC4800u) continue;
            memcpy(&w, rt_mem + g_base + off, 4);
            int v = w & 0xFFF;   // (100 and 60 encode with no rotation, as mov and as movw)
            if (v == 100 || v == 60) rt_imm[k] = lim == 100 ? 0 : (uint32_t)(v == 100 ? lim : lim * 60 / 100), n++;
        }
        menu = lim;
        LOG("[gameopts] Pikmin limit %d: %d Onion menu constants%s\n", lim, n, n == 10 ? "" : " (10 expected: run gen.py again)");
    }
}

static DWORD WINAPI opts_thread(void *p) {
    (void)p;
    ULONGLONG t = 0;
    int was = 0;
    for (;;) {
        Sleep(50);
        if (ui_open()) continue;
        params_scan();
        day_scan();
        throws_scan();
        kills_hook();
        hud_hook();
        type_hook();
        uw_apply();
        data_scan();
        bloom_apply();
        squeaky_apply();
        plimit_apply();
        int sized = g_pik != 1 || g_cap != 1 || g_enemy != 1 || g_fruit != 1 || g_safe || g_classes > 0;
        if (sized || was) {
            if (GetTickCount64() - t > 1500) t = GetTickCount64(), movers_find();
            sizes_apply();
            if (g_safe) captains_hold();
        }
        was = sized;
        for (int i = 0; !sized && i < g_nm; i++) if (g_m[i].wrote) was = 1;   // (until every size is back)
    }
    return 0;
}

static const char *const KEYS[] = {"day_length", "walk_speed", "pikmin_size", "captain_size", "enemy_size",
    "captains_safe", "fast_carry", "immortal_pikmin", "infinite_sprays", "infinite_juice", "low_gravity", "depth_of_field",
    "giant_fruit", "show_timer", "show_radar", "show_squad", "bloom", "squeaky", "subtitles", "skip_cutscenes", "pikmin_limit", "text_speed"};
void gameopts_start(uint32_t main_base) {
    g_base = main_base;
    void watch_start(void);   // watch.c (research, KOPPILE_WATCH)
    watch_start();
    g_classes = getenv("KOPPILE_GAMEOPTS_CLASSES") != NULL;
    char v[32];
    for (size_t i = 0; i < sizeof KEYS / sizeof *KEYS; i++)
        if (ini_get(KEYS[i], v, sizeof v)) gameopts_setting(KEYS[i], v);
    if (g_day != 1 || g_walk != 1 || g_safe || g_carry || g_immortal || g_sprays || g_juice)
        ach_casual("cheats");   // (on from the start: unlocks don't count as Ranked, as when the menu turns one on)
    CloseHandle(CreateThread(NULL, 0, opts_thread, NULL, 0, NULL));
}
// (KOPPILE_GAMEOPTS_LOG=1, every 10 s from the frame loop's thread: for tests)
void gameopts_report(void) {
    int c[5] = {0}, held = 0;
    for (int i = 0; i < g_nm; i++) c[g_m[i].cls]++;
    for (int i = 0; i < g_nv; i++) held += g_v[i].held;
    uint32_t t = timer_mgr(), m = rd(g_base + 0x1EA24BCu);
    LOG("[gameopts] %d named values, %d changed; movers %d Pikmin, %d captains, %d enemies, %d fruit; day %g min, step %g; "
        "sprays %d, Pikmin saved %ld; day check %d, a whole scan %.0f ms\n", g_nv, held, c[C_PIK], c[C_CAP], c[C_ENEMY], c[C_FRUIT], t ? rf(t + 228) : 0,
        t ? rf(t + 232) : 0, ok(m, 0x900) ? (int)rd(m + 0x880) : -1, g_saved, g_day_seen, g_scan_ms);
    if (ok(m, 0x38B0))
        LOG("[gameopts] progress: mode %d, areas open %02x seen %02x; missions rule %02x, treasure %08x, enemies %08x, bosses %08x\n",
            (int)rd(m + 0x2F0), rt_mem[m + 0x2F8 + 0x8F9], rt_mem[m + 0x2F8 + 0x8FA], rt_mem[m + 0x38A0], rd(m + 0x38A4),
            rd(m + 0x38A8), rd(m + 0x38AC));
    extern volatile long g_sq_frames;
    if (g_hud != 15) LOG("[gameopts] HUD parts shown %x, %ld pane draws skipped\n", g_hud, g_hidden);
    if (g_skipcut) LOG("[gameopts] skip seen cutscenes: %ld skipped\n", g_skips);
    if (g_widened) LOG("[gameopts] ultrawide: %ld of %ld perspective projections' rebuilds widened\n", g_widened, g_nproj);
    if (g_squeaky) LOG("[gameopts] squeaky voices: archive %08x, %ld voice frames pitched up\n", g_warc, g_sq_frames);
    for (int i = 0; i < g_nother; i++)
        LOG("[gameopts] other movers: class main+%#x x%d, scale %g\n", g_other[i].vt - g_base, g_other[i].n, g_other[i].scale);
    const char *hs = getenv("KOPPILE_GAMEOPTS_HASH");   // research: every word equal to this hex value, with 8 words each side
    if (getenv("KOPPILE_GAMEOPTS_PROJ")) {   // research: cached perspective matrices ([1][1] / [0][0] = 16/9, a -1 at [3][2] or [2][3])
        int found = 0;
        for (uint64_t a = 0x08000000u; a < 0xF0000000u && found < 24;) {
            MemRegion r;
            kmem_query((uint32_t)a, &r);
            if (!r.size) break;
            if (r.state != MS_FREE && r.state != MS_IO && r.state != MS_INACCESSIBLE && (r.perm & PERM_W))
                for (uint64_t p = r.addr + 64; p + 128 <= (uint64_t)r.addr + r.size && found < 24; p += 4) {
                    float m00 = rf((uint32_t)p), m11 = rf((uint32_t)p + 20);
                    if (!(m00 > 0.2f && m00 < 8 && fabsf(m11 / m00 - 16.f / 9) < 1e-3f)) continue;
                    if (rf((uint32_t)p + 56) != -1.f && rf((uint32_t)p + 44) != -1.f) continue;
                    char line[1200];
                    int o = 0;
                    for (int k = -16; k < 32; k++) o += snprintf(line + o, sizeof line - o, " %08x", rd((uint32_t)p + k * 4));
                    LOG("[proj] %08x m00 %g m11 %g:%s\n", (uint32_t)p, m00, m11, line);
                    const char *uw = getenv("KOPPILE_UW_TEST");   // research: widen it to this aspect (m00 = m11 / aspect)
                    if (uw && atof(uw) > 1) wf((uint32_t)p, m11 / (float)atof(uw)), LOG("[proj]   widened to %s\n", uw);
                    found++;
                }
            a = (uint64_t)r.addr + r.size;
        }
    }
    if (hs) {
        uint32_t h = (uint32_t)strtoul(hs, NULL, 16);
        int found = 0;
        for (uint64_t a = 0x08000000u; a < 0xF0000000u && found < 40;) {
            MemRegion r;
            kmem_query((uint32_t)a, &r);
            if (!r.size) break;
            if (r.state != MS_FREE && r.state != MS_IO && r.state != MS_INACCESSIBLE && (r.perm & PERM_W))
                for (uint64_t p = r.addr + 32; p + 36 <= (uint64_t)r.addr + r.size && found < 40; p += 4)
                    if (rd((uint32_t)p) == h && rd((uint32_t)p + 4) >> 24 > 0x0B) {   // (not an AAMP file's entry: type byte <= 11)
                        char line[400];
                        int o = 0;
                        for (int k = -8; k <= 8; k++) o += snprintf(line + o, sizeof line - o, " %08x", rd((uint32_t)p + k * 4));
                        LOG("[hash] %08x:%s\n", (uint32_t)p, line);
                        found++;
                    }
            a = (uint64_t)r.addr + r.size;
        }
    }
}
