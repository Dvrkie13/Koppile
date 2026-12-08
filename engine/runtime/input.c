// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the approach (runtime/hle/input.c): the SDK's nn::hid::GetNpadState
// functions are replaced and write the state the game asks for, so hid's shared memory layout never matters.
// Copyright (c) 2026 Koppile contributors (MIT).
//
// Controller input. Player 1 is a Pro Controller (FullKey style; the console is docked, so Handheld stays empty).
// Until the engine has a window (M3), buttons come from a test script:
//   KOPPILE_INPUT="3:A;5.5-6:plus;8:left+A"   seconds since start (a range holds the buttons; a single time holds them
//   0.15 s), buttons joined with '+': a b x y l r zl zr plus minus left up right down lsclick rsclick, and
//   lstick=<x>/<y> (-32767..32767, up is positive).
// NpadFullKeyState (0x28 bytes): s64 sampling number, u64 buttons, left stick x/y, right stick x/y (s32), u32
// attributes (bit 0 connected).
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "kernel.h"

enum { BTN_A, BTN_B, BTN_X, BTN_Y, BTN_LS, BTN_RS, BTN_L, BTN_R, BTN_ZL, BTN_ZR, BTN_PLUS, BTN_MINUS, BTN_LEFT, BTN_UP,
       BTN_RIGHT, BTN_DOWN };

typedef struct { double t0, t1; uint64_t buttons; int32_t lx, ly; } Press;
static Press g_script[256];
static int g_nscript;
static LARGE_INTEGER g_freq, g_start;
static volatile LONG64 g_sampling;

static double now_s(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - g_start.QuadPart) / (double)g_freq.QuadPart;
}

static void parse_script(const char *s) {
    static const char *const names[] = {"a", "b", "x", "y", "lsclick", "rsclick", "l", "r", "zl", "zr", "plus", "minus",
                                        "left", "up", "right", "down"};
    while (s && *s && g_nscript < 256) {
        Press p = {0};
        char *end;
        p.t0 = strtod(s, &end);
        if (end == s) break;
        p.t1 = p.t0 + 0.15;
        s = end;
        if (*s == '-') { p.t1 = strtod(s + 1, &end); s = end; }
        if (*s != ':') break;
        s++;
        while (*s && *s != ';' && *s != ',') {
            char word[32];
            int n = 0;
            while (*s && *s != '+' && *s != ';' && *s != ',' && n < 31) word[n++] = (char)tolower((unsigned char)*s++);
            word[n] = 0;
            if (!strncmp(word, "lstick=", 7)) {
                p.lx = atoi(word + 7);
                const char *c = strchr(word + 7, '/');
                if (c) p.ly = atoi(c + 1);
            }
            for (int k = 0; k < 16; k++)
                if (!strcmp(word, names[k])) p.buttons |= 1ull << k;
            if (*s == '+') s++;
        }
        g_script[g_nscript++] = p;
        if (*s) s++;
    }
}

static void fill(uint8_t *s, uint32_t id) {
    memset(s, 0, 0x28);
    int64_t n = InterlockedIncrement64(&g_sampling);
    memcpy(s, &n, 8);
    if (id != 0) return;                                    // only player 1 is connected
    double t = now_s();
    uint64_t b = 0;
    int32_t lx = 0, ly = 0;
    for (int i = 0; i < g_nscript; i++)
        if (t >= g_script[i].t0 && t < g_script[i].t1) { b |= g_script[i].buttons; lx += g_script[i].lx; ly += g_script[i].ly; }
    // the stick's directions as buttons too (bits 16-19: left, up, right, down)
    if (lx < -16000) b |= 1ull << 16;
    if (ly > 16000) b |= 1ull << 17;
    if (lx > 16000) b |= 1ull << 18;
    if (ly < -16000) b |= 1ull << 19;
    static uint64_t last;
    if (b != last) { LOG("[input] player 1 buttons %#llx at %.2f s\n", (unsigned long long)b, t); last = b; }
    memcpy(s + 8, &b, 8);
    memcpy(s + 16, &lx, 4);
    memcpy(s + 20, &ly, 4);
    uint32_t attr = 1;                                       // connected
    memcpy(s + 32, &attr, 4);
}

// GetNpadStyleSet(const NpadIdType &id) -> style set: player 1 FullKey (bit 0), the rest nothing
static void hid_style_set(Cpu *c) {
    uint32_t id;
    memcpy(&id, rt_mem + c->r[0], 4);
    c->r[0] = id == 0 ? 1u : 0u;
}
// GetNpadState(State *out, const NpadIdType &id): FullKey for player 1; the other styles read as nothing held
static void hid_state_fullkey(Cpu *c) {
    uint32_t id;
    memcpy(&id, rt_mem + c->r[1], 4);
    fill(rt_mem + c->r[0], id);
}
static void hid_state_other(Cpu *c) {
    int64_t n = InterlockedIncrement64(&g_sampling);
    memset(rt_mem + c->r[0], 0, 0x28);
    memcpy(rt_mem + c->r[0], &n, 8);
}
// GetNpadStates(State *out, int count, const NpadIdType &id) -> count written (newest first)
static void hid_states_fullkey(Cpu *c) {
    uint32_t id;
    int count = (int)c->r[1];
    memcpy(&id, rt_mem + c->r[2], 4);
    if (count > 16) count = 16;
    if (count < 1) { c->r[0] = 0; return; }
    fill(rt_mem + c->r[0], id);
    for (int i = 1; i < count; i++) memcpy(rt_mem + c->r[0] + i * 0x28, rt_mem + c->r[0], 0x28);
    c->r[0] = (uint32_t)count;
}

// SixAxisSensorState (0x60 bytes): s64 delta time, s64 sampling number, float3 acceleration, angular velocity, angle,
// float3x3 direction (+0x34), u32 attributes (+0x58, bit 0 connected). Without this the SDK reads hid's empty shared
// memory and leaves the caller's struct as it was: the game builds the captain's matrix from that stack garbage (NaN).
// shortcut: a controller lying still (identity direction, no gravity), until there is real motion input.
static void six_fill(uint8_t *s) {
    memset(s, 0, 0x60);
    int64_t dt = 5000000, n = InterlockedIncrement64(&g_sampling);   // 5 ms in ns
    memcpy(s, &dt, 8);
    memcpy(s + 8, &n, 8);
    static const float dir[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    memcpy(s + 0x34, dir, sizeof dir);
    uint32_t attr = 1;
    memcpy(s + 0x58, &attr, 4);
}
// GetSixAxisSensorState(State *out, const SixAxisSensorHandle &h)
static void hid_six_state(Cpu *c) { six_fill(rt_mem + c->r[0]); }
// GetSixAxisSensorStates(State *out, int count, const SixAxisSensorHandle &h) -> count written
static void hid_six_states(Cpu *c) {
    int count = (int)c->r[1];
    if (count > 16) count = 16;
    if (count < 1) { c->r[0] = 0; return; }
    for (int i = 0; i < count; i++) six_fill(rt_mem + c->r[0] + i * 0x60);
    c->r[0] = (uint32_t)count;
}

static void hook(const char *name, GuestFn fn) {
    uint32_t a = loader_find_symbol("sdk", name);
    if (!a || !dispatch_override(a, fn)) LOG("[input] %s: not found, left as it is\n", name);
}

void input_init(void) {
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_start);
    parse_script(getenv("KOPPILE_INPUT"));
    if (g_nscript) LOG("[input] test script: %d presses\n", g_nscript);
    hook("_ZN2nn3hid15GetNpadStyleSetERKj", hid_style_set);
    hook("_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj", hid_state_fullkey);
    hook("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj", hid_states_fullkey);
    hook("_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj", hid_state_other);
    hook("_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj", hid_state_other);
    hook("_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyLeftStateERKj", hid_state_other);
    hook("_ZN2nn3hid12GetNpadStateEPNS0_17NpadJoyRightStateERKj", hid_state_other);
    hook("_ZN2nn3hid21GetSixAxisSensorStateEPNS0_18SixAxisSensorStateERKNS0_19SixAxisSensorHandleE", hid_six_state);
    hook("_ZN2nn3hid22GetSixAxisSensorStatesEPNS0_18SixAxisSensorStateEiRKNS0_19SixAxisSensorHandleE", hid_six_states);
}
