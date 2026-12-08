// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the approach (runtime/hle/input.c): the SDK's nn::hid::GetNpadState
// functions are replaced and write the state the game asks for, so hid's shared memory layout never matters.
// Copyright (c) 2026 Koppile contributors (MIT).
//
// Controller input. Players 1 and 2 are Pro Controllers (FullKey style; the console is docked, so Handheld stays
// empty). Player 1: the keyboard and mouse buttons, the first gamepad and the test script; player 2: the second
// gamepad. Keys and pad buttons are read only while the window has focus.
// Controls come from Koppile.ini (KOPPILE_INI, else the current folder), the file and key names the old build writes
// ([Keys], [Mouse aim], [Gamepad], [Gamepad buttons]), so a player's remapping carries over. Read only: the F1
// settings (M5) will write it. Not yet: mouse aim (the mouse as gyro or right stick), AimCenter and vibration.
// Test script: KOPPILE_INPUT="3:A;5.5-6:plus;8:left+A"   seconds since start (a range holds the buttons; a single time
//   holds them 0.15 s), buttons joined with '+': a b x y l r zl zr plus minus left up right down lsclick rsclick, and
//   lstick=<x>/<y> (-32767..32767, up is positive).
// NpadFullKeyState (0x28 bytes): s64 sampling number, u64 buttons, left stick x/y, right stick x/y (s32), u32
// attributes (bit 0 connected).
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "kernel.h"

// runtime/gfx/gfx.c (SDL); test hosts and headless runs have no window
__attribute__((weak)) int gfx_pad(int n, uint64_t *buttons, int16_t axes[4]) { (void)n; (void)buttons; (void)axes; return 0; }
__attribute__((weak)) int gfx_focused(void) { return 0; }
__attribute__((weak)) void gfx_wheel(int *up, int *down) { *up = *down = 0; }

// ---- controls (Koppile.ini). Targets: the 16 hid buttons, then the sticks' directions and AimCenter.
enum { T_MOVE_UP = 16, T_CAM_UP = 20, T_AIM_CENTER = 24, T_N };
static const char *const t_names[T_N] = {"A", "B", "X", "Y", "LStick", "RStick", "L", "R", "ZL", "ZR", "Plus", "Minus",
    "Left", "Up", "Right", "Down", "MoveUp", "MoveDown", "MoveLeft", "MoveRight", "CamUp", "CamDown", "CamLeft",
    "CamRight", "AimCenter"};
static const char *const pad_names[16] = {"East", "South", "North", "West", "LStick", "RStick", "LB", "RB", "LT", "RT",
    "Start", "Back", "Left", "Up", "Right", "Down"};
#define VK_WHEEL_UP 0x1000
#define VK_WHEEL_DOWN 0x1001
#define MAXK 4
static int g_bind[T_N][MAXK];          // Windows virtual keys
static int g_padmap[16];               // the pad button (pad_names index) each Switch button listens to, -1 none
static int g_label, g_scheme_pad, g_p1_kb, g_cam_ix, g_cam_iy;
static double g_dz = 0.15, g_dz_r = 0.15, g_cam_x = 1, g_cam_y = 1;

static const struct { const char *n; int vk; } k_names[] = {
    {"MouseLeft", VK_LBUTTON}, {"MouseRight", VK_RBUTTON}, {"MouseMiddle", VK_MBUTTON}, {"Mouse4", VK_XBUTTON1},
    {"Mouse5", VK_XBUTTON2}, {"WheelUp", VK_WHEEL_UP}, {"WheelDown", VK_WHEEL_DOWN}, {"Space", VK_SPACE},
    {"Enter", VK_RETURN}, {"Tab", VK_TAB}, {"Escape", VK_ESCAPE}, {"Backspace", VK_BACK}, {"Shift", VK_SHIFT},
    {"LShift", VK_LSHIFT}, {"RShift", VK_RSHIFT}, {"Ctrl", VK_CONTROL}, {"LCtrl", VK_LCONTROL}, {"RCtrl", VK_RCONTROL},
    {"Alt", VK_MENU}, {"LAlt", VK_LMENU}, {"RAlt", VK_RMENU}, {"CapsLock", VK_CAPITAL}, {"Up", VK_UP},
    {"Down", VK_DOWN}, {"Left", VK_LEFT}, {"Right", VK_RIGHT}, {"Insert", VK_INSERT}, {"Delete", VK_DELETE},
    {"Home", VK_HOME}, {"End", VK_END}, {"PageUp", VK_PRIOR}, {"PageDown", VK_NEXT}, {"F2", VK_F2}, {"F6", VK_F6},
    {"F9", VK_F9}, {"F10", VK_F10}, {"F12", VK_F12}, {"Comma", VK_OEM_COMMA}, {"Period", VK_OEM_PERIOD},
    {"Minus", VK_OEM_MINUS}, {"Equals", VK_OEM_PLUS}, {"Semicolon", VK_OEM_1}, {"Slash", VK_OEM_2},
    {"Backquote", VK_OEM_3}, {"LBracket", VK_OEM_4}, {"Backslash", VK_OEM_5}, {"RBracket", VK_OEM_6},
    {"Quote", VK_OEM_7}, {"Num0", VK_NUMPAD0}, {"Num1", VK_NUMPAD1}, {"Num2", VK_NUMPAD2}, {"Num3", VK_NUMPAD3},
    {"Num4", VK_NUMPAD4}, {"Num5", VK_NUMPAD5}, {"Num6", VK_NUMPAD6}, {"Num7", VK_NUMPAD7}, {"Num8", VK_NUMPAD8},
    {"Num9", VK_NUMPAD9}};

static int key_from_name(const char *s) {
    if (s[0] && !s[1] && isalnum((unsigned char)s[0])) return toupper((unsigned char)s[0]);
    for (size_t i = 0; i < sizeof k_names / sizeof k_names[0]; i++)
        if (!_stricmp(s, k_names[i].n)) return k_names[i].vk;
    return 0;
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

// one Koppile.ini setting; 0 = not a controls key
static int set_control(const char *k, char *v) {
    for (int t = 0; t < T_N; t++)
        if (!_stricmp(k, t_names[t])) {
            memset(g_bind[t], 0, sizeof g_bind[t]);
            int n = 0;
            for (char *tok = strtok(v, ", "); tok && n < MAXK; tok = strtok(NULL, ", ")) {
                int vk = key_from_name(tok);
                if (vk) g_bind[t][n++] = vk;
                else LOG("[input] Koppile.ini: unknown key '%s' for %s\n", tok, k);
            }
            return 1;
        }
    if (!_strnicmp(k, "pad_", 4))
        for (int t = 0; t < 16; t++)
            if (!_stricmp(k + 4, t_names[t])) {
                g_padmap[t] = -1;
                for (int p = 0; p < 16; p++)
                    if (!_stricmp(v, pad_names[p])) g_padmap[t] = p;
                return 1;
            }
    if (!_stricmp(k, "gamepad_layout")) g_label = !_stricmp(v, "label");
    else if (!_stricmp(k, "gamepad_deadzone")) g_dz = clampd(atof(v), 0, 0.9);
    else if (!_stricmp(k, "deadzone_right")) g_dz_r = clampd(atof(v), 0, 0.9);
    else if (!_stricmp(k, "control_scheme")) g_scheme_pad = !_stricmp(v, "controller");
    else if (!_stricmp(k, "player1_device")) g_p1_kb = !_stricmp(v, "keyboard");
    else if (!_stricmp(k, "camera_sensitivity_x")) g_cam_x = clampd(atoi(v), 1, 20) / 10.0;
    else if (!_stricmp(k, "camera_sensitivity_y")) g_cam_y = clampd(atoi(v), 1, 20) / 10.0;
    else if (!_stricmp(k, "camera_invert_x")) g_cam_ix = atoi(v) != 0;
    else if (!_stricmp(k, "camera_invert_y")) g_cam_iy = atoi(v) != 0;
    else return 0;
    return 1;
}

static void trim(char *s) {
    char *e = s + strlen(s), *b = s;
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    while (isspace((unsigned char)*b)) b++;
    memmove(s, b, strlen(b) + 1);
}

// key = value lines in any section; '#' and ';' start comments
static int parse_controls(const char *text) {
    int n = 0;
    for (const char *p = text; *p;) {
        char line[512];
        size_t len = strcspn(p, "\r\n");
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = 0;
        p += strcspn(p, "\r\n");
        while (*p == '\r' || *p == '\n') p++;
        line[strcspn(line, "#;")] = 0;
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '[') continue;
        *eq = 0;
        trim(line);
        trim(eq + 1);
        n += set_control(line, eq + 1);
    }
    return n;
}

// the old build's defaults
static const char g_default_controls[] =
    "MoveUp=W\nMoveDown=S\nMoveLeft=A\nMoveRight=D\nA=MouseLeft, Enter\nB=MouseRight, Backspace\nX=Q\nY=F\nL=Z\nR=C\n"
    "ZL=Shift\nZR=Space\nPlus=Escape\nMinus=Tab\nUp=Up, 1\nDown=Down, 2\nLeft=Left, 3\nRight=Right, 4\nLStick=Ctrl\n"
    "RStick=MouseMiddle\nCamUp=I\nCamDown=K\nCamLeft=J\nCamRight=L\nAimCenter=R\n";

static void load_controls(void) {
    for (int t = 0; t < 16; t++) g_padmap[t] = t;
    parse_controls(g_default_controls);
    const char *path = getenv("KOPPILE_INI") ? getenv("KOPPILE_INI") : "Koppile.ini";
    FILE *f = fopen(path, "rb");
    if (!f) { LOG("[input] controls: the defaults (no %s)\n", path); return; }
    static char text[256 * 1024];
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    LOG("[input] controls from %s: %d settings; MoveUp=%#x A=%#x,%#x pad_A=%s, layout %s, deadzone %.2f\n", path,
        parse_controls(text), g_bind[T_MOVE_UP][0], g_bind[0][0], g_bind[0][1],
        g_padmap[0] < 0 ? "none" : pad_names[g_padmap[0]], g_label ? "label" : "position", g_dz);
}

// a stick axis from SDL (-32768..32767) with a dead zone, scaled back to full range
static int32_t stick(int16_t v, int flip, double dz) {
    double d = clampd(v / 32767.0, -1, 1) * (flip ? -1 : 1), a = fabs(d);
    if (a < dz) return 0;
    return (int32_t)((d > 0 ? 1 : -1) * (a - dz) / (1 - dz) * 32767);
}

// player p's pad (0 or 1): buttons in hid order after the layout and [Gamepad buttons], sticks with y up
static int read_pad(int p, uint64_t *b, int32_t st[4]) {
    int n = g_p1_kb ? (p == 1 ? 0 : -1) : p;   // player1_device=keyboard: the first pad is player 2
    uint64_t raw = 0;
    int16_t ax[4];
    if (n < 0 || !gfx_pad(n, &raw, ax)) return 0;
    if (g_label)                                // label: Xbox A (south) is Switch A, Xbox X (west) is Switch X
        raw = (raw & ~0xFull) | (raw >> 1 & 5) | (raw << 1 & 10);
    *b = 0;
    for (int t = 0; t < 16; t++)
        if (g_padmap[t] >= 0 && (raw >> g_padmap[t] & 1)) *b |= 1ull << t;
    st[0] = stick(ax[0], 0, g_dz);
    st[1] = stick(ax[1], 1, g_dz);
    st[2] = stick(ax[2], 0, g_dz_r);
    st[3] = stick(ax[3], 1, g_dz_r);
    return 1;
}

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
    uint64_t b = 0, pb = 0;
    int32_t st[4] = {0}, ps[4] = {0};
    if (id > 1 || (id == 1 && !read_pad(1, &pb, ps))) return;   // player 2 is there only with its pad
    double t = now_s();
    int focused = gfx_focused();
    if (id == 0) {
        for (int i = 0; i < g_nscript; i++)
            if (t >= g_script[i].t0 && t < g_script[i].t1) {
                b |= g_script[i].buttons;
                st[0] += g_script[i].lx;
                st[1] += g_script[i].ly;
            }
        // a wheel notch holds its keys 0.1 s, so the game sees it
        static double wheel_until[2];
        int wu, wd;
        gfx_wheel(&wu, &wd);
        if (wu) wheel_until[0] = t + 0.1;
        if (wd) wheel_until[1] = t + 0.1;
        int dir[8] = {0};
        if (focused && !g_scheme_pad)
            for (int k = 0; k < T_AIM_CENTER; k++)
                for (int j = 0; j < MAXK && g_bind[k][j]; j++) {
                    int vk = g_bind[k][j];
                    int down = vk == VK_WHEEL_UP ? t < wheel_until[0] : vk == VK_WHEEL_DOWN ? t < wheel_until[1]
                                                                    : (GetAsyncKeyState(vk) & 0x8000) != 0;
                    if (!down) continue;
                    if (k < 16) b |= 1ull << k;
                    else dir[k - 16] = 1;
                    break;
                }
        if (dir[0] | dir[1] | dir[2] | dir[3]) { st[0] = (dir[3] - dir[2]) * 32767; st[1] = (dir[0] - dir[1]) * 32767; }
        if (dir[4] | dir[5] | dir[6] | dir[7]) { st[2] = (dir[7] - dir[6]) * 32767; st[3] = (dir[4] - dir[5]) * 32767; }
        read_pad(0, &pb, ps);
    }
    if (focused) {
        b |= pb;
        if (ps[0] || ps[1]) { st[0] = ps[0]; st[1] = ps[1]; }
        if (ps[2] || ps[3]) { st[2] = ps[2]; st[3] = ps[3]; }
    }
    st[2] = (int32_t)clampd(st[2] * g_cam_x * (g_cam_ix ? -1 : 1), -32767, 32767);
    st[3] = (int32_t)clampd(st[3] * g_cam_y * (g_cam_iy ? -1 : 1), -32767, 32767);
    // the sticks' directions as buttons too (bits 16-19 left stick, 20-23 right stick: left, up, right, down)
    for (int k = 0; k < 2; k++) {
        if (st[2 * k] < -16000) b |= 1ull << (16 + 4 * k);
        if (st[2 * k + 1] > 16000) b |= 1ull << (17 + 4 * k);
        if (st[2 * k] > 16000) b |= 1ull << (18 + 4 * k);
        if (st[2 * k + 1] < -16000) b |= 1ull << (19 + 4 * k);
    }
    static uint64_t last[2];
    if (b != last[id]) { LOG("[input] player %u buttons %#llx at %.2f s\n", id + 1, (unsigned long long)b, t); last[id] = b; }
    memcpy(s + 8, &b, 8);
    memcpy(s + 16, st, 16);
    uint32_t attr = 1;                                       // connected
    memcpy(s + 32, &attr, 4);
}

// GetNpadStyleSet(const NpadIdType &id) -> style set: FullKey (bit 0) for player 1, and player 2 while its pad is in
static void hid_style_set(Cpu *c) {
    uint32_t id;
    uint64_t b;
    int32_t st[4];
    memcpy(&id, rt_mem + c->r[0], 4);
    c->r[0] = id == 0 || (id == 1 && read_pad(1, &b, st)) ? 1u : 0u;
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
    load_controls();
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
