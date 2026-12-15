// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the approach (runtime/hle/input.c): the SDK's nn::hid::GetNpadState
// functions are replaced and write the state the game asks for, so hid's shared memory layout never matters.
// Copyright (c) 2026 Koppile contributors (MIT).
//
// Controller input. Players 1 and 2 are Pro Controllers (FullKey style; the console is docked, so Handheld stays
// empty). Player 1: the keyboard and mouse buttons, the first gamepad and the test script; player 2: the second
// gamepad. Keys and pad buttons are read only while the window has focus.
// Controls come from Koppile.ini (KOPPILE_INI, else the current folder), the file and key names the old build writes
// ([Keys], [Mouse aim], [Gamepad], [Gamepad buttons]), so a player's remapping carries over. Read only: the F1
// settings (M5) will write it. Mouse aim: [Mouse aim] mouse_aim = gyro (the six-axis sensor, see six_fill) or stick
// (the right stick) or off; the window holds the mouse while focused. Vibration: input_rumble, [Gamepad] vibration /
// vibration_strength.
// Test script: KOPPILE_INPUT="3:A;5.5-6:plus;8:left+A"   seconds since start (a range holds the buttons; a single time
//   holds them 0.15 s), buttons joined with '+': a b x y l r zl zr plus minus left up right down lsclick rsclick, and
//   lstick=<x>/<y> and rstick=<x>/<y> (-32767..32767, up is positive).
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
__attribute__((weak)) int ui_open(void) { return 0; }
__attribute__((weak)) void gfx_wheel(int *up, int *down) { *up = *down = 0; }
__attribute__((weak)) void gfx_mouse(long *dx, long *dy) { *dx = *dy = 0; }
__attribute__((weak)) void gfx_mouse_grab(int on) { (void)on; }
__attribute__((weak)) void gfx_rumble(int n, uint16_t lo, uint16_t hi, uint32_t ms) { (void)n; (void)lo; (void)hi; (void)ms; }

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
enum { AIM_OFF, AIM_GYRO, AIM_STICK };
static int g_aim = AIM_GYRO, g_aim_invert_y;
static double g_aim_sens = 1;
static int g_rumble = 1, g_rumble_pct = 70;          // the old build's defaults
static volatile LONG g_recenter;       // AimCenter pressed: the sensor goes back to straight ahead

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
    else if (!_stricmp(k, "mouse_aim")) g_aim = !_stricmp(v, "stick") ? AIM_STICK : !_stricmp(v, "off") ? AIM_OFF : AIM_GYRO;
    else if (!_stricmp(k, "mouse_aim_sensitivity")) g_aim_sens = clampd(atof(v), 0.1, 10);
    else if (!_stricmp(k, "vibration")) g_rumble = atoi(v) != 0;
    else if (!_stricmp(k, "vibration_strength")) g_rumble_pct = (int)clampd(atoi(v), 0, 100);
    else if (!_stricmp(k, "mouse_aim_invert_y")) g_aim_invert_y = atoi(v) != 0;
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

const char *ini_path(void);                    // ini.c
int ini_load(void);
const char *ini_text(void);

static void load_controls(void) {
    for (int t = 0; t < 16; t++) g_padmap[t] = t;
    parse_controls(g_default_controls);
    const char *path = ini_path();
    if (!ini_load()) { LOG("[input] controls: the defaults (no %s)\n", path); return; }
    static char text[256 * 1024];
    snprintf(text, sizeof text, "%s", ini_text());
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

// player p's pad number for gfx_pad (-1: none)
static int pad_of(int p) { return g_p1_kb ? (p == 1 ? 0 : -1) : p; }   // player1_device=keyboard: the first pad is player 2

// player p's pad (0 or 1): buttons in hid order after the layout and [Gamepad buttons], sticks with y up
static int read_pad(int p, uint64_t *b, int32_t st[4]) {
    int n = pad_of(p);
    uint64_t raw = 0;
    int16_t ax[4];
    if (n < 0 || !gfx_pad(n, &raw, ax)) return 0;
    if (ui_open()) raw = 0, ax[0] = ax[1] = ax[2] = ax[3] = 0;   // the F1 menu has the pads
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

typedef struct { double t0, t1; uint64_t buttons; int32_t st[4]; } Press;   // st: left x/y, right x/y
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
            if ((word[0] == 'l' || word[0] == 'r') && !strncmp(word + 1, "stick=", 6)) {
                int32_t *xy = p.st + (word[0] == 'r') * 2;
                xy[0] = atoi(word + 7);
                const char *c = strchr(word + 7, '/');
                if (c) xy[1] = atoi(c + 1);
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
                for (int k = 0; k < 4; k++) st[k] += g_script[i].st[k];
            }
        // a wheel notch holds its keys 0.1 s, so the game sees it
        static double wheel_until[2];
        int wu, wd;
        gfx_wheel(&wu, &wd);
        if (wu) wheel_until[0] = t + 0.1;
        if (wd) wheel_until[1] = t + 0.1;
        int dir[8] = {0};
        if (focused && !g_scheme_pad)
            for (int k = 0; k < T_N; k++)
                for (int j = 0; j < MAXK && g_bind[k][j]; j++) {
                    int vk = g_bind[k][j];
                    int down = vk == VK_WHEEL_UP ? t < wheel_until[0] : vk == VK_WHEEL_DOWN ? t < wheel_until[1]
                                                                    : (GetAsyncKeyState(vk) & 0x8000) != 0;
                    if (!down) continue;
                    if (k < 16) b |= 1ull << k;
                    else if (k < T_AIM_CENTER) dir[k - 16] = 1;
                    else g_recenter = 1;
                    break;
                }
        if (dir[0] | dir[1] | dir[2] | dir[3]) { st[0] = (dir[3] - dir[2]) * 32767; st[1] = (dir[0] - dir[1]) * 32767; }
        if (dir[4] | dir[5] | dir[6] | dir[7]) { st[2] = (dir[7] - dir[6]) * 32767; st[3] = (dir[4] - dir[5]) * 32767; }
        read_pad(0, &pb, ps);
        // mouse_aim=stick: the mouse moves the right stick, about full tilt at 250 counts in 1/60 s
        static double last_t;
        if (g_aim == AIM_STICK && focused && !g_scheme_pad && t > last_t) {
            long dx, dy;
            gfx_mouse(&dx, &dy);
            double k = 32767 * 0.004 * 0.016 * g_aim_sens / (t - last_t);
            if (dx || dy) {
                st[2] = (int32_t)clampd(dx * k, -32767, 32767);
                st[3] = (int32_t)clampd((g_aim_invert_y ? dy : -dy) * k, -32767, 32767);
            }
        }
        last_t = t;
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

// SixAxisSensorState (0x60 bytes): s64 delta time, s64 sampling number, float3 acceleration (G), angular velocity
// (revolutions/s), angle (revolutions), float3x3 direction (+0x34, rows: the controller's x, y, z axes), u32
// attributes (+0x58, bit 0 connected). Without this the SDK reads hid's empty shared memory and leaves the caller's
// struct as it was: the game builds the captain's matrix from that stack garbage (NaN).
// mouse_aim=gyro turns player 1's controller with the mouse (docs/research.md "Measured axes"): a positive rate around
// z moves the game's pointer right, around x down, ~59 px a degree at 1280x720; sensitivity 1 = about a pixel a count.
// No limit of our own: the game keeps the pointer on screen and picks its own centre.
static SRWLOCK g_six_lock = SRWLOCK_INIT;
static float g_dir[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, g_ang[3], g_rate[3];
static double g_six_t;

// turn the direction by the body-frame rotation w*dt (w in revolutions/s), then re-orthonormalise its rows
static void six_turn(const float w[3], double dt) {
    double r[3] = {w[0] * dt * 6.283185307, w[1] * dt * 6.283185307, w[2] * dt * 6.283185307};
    double th = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (th <= 0) return;
    double x = r[0] / th, y = r[1] / th, z = r[2] / th, sn = sin(th), c = cos(th), t1 = 1 - c;
    double R[9] = {t1 * x * x + c,     t1 * x * y - sn * z, t1 * x * z + sn * y,
                   t1 * x * y + sn * z, t1 * y * y + c,     t1 * y * z - sn * x,
                   t1 * x * z - sn * y, t1 * y * z + sn * x, t1 * z * z + c};
    double n[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) n[i * 3 + j] = R[i * 3] * g_dir[j] + R[i * 3 + 1] * g_dir[3 + j] + R[i * 3 + 2] * g_dir[6 + j];
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < i; k++) {
            double d = n[i * 3] * n[k * 3] + n[i * 3 + 1] * n[k * 3 + 1] + n[i * 3 + 2] * n[k * 3 + 2];
            for (int j = 0; j < 3; j++) n[i * 3 + j] -= d * n[k * 3 + j];
        }
        double l = sqrt(n[i * 3] * n[i * 3] + n[i * 3 + 1] * n[i * 3 + 1] + n[i * 3 + 2] * n[i * 3 + 2]);
        for (int j = 0; j < 3; j++) g_dir[i * 3 + j] = (float)(l > 0 ? n[i * 3 + j] / l : n[i * 3 + j]);
    }
}

static void six_fill(uint8_t *s, int player1) {
    memset(s, 0, 0x60);
    AcquireSRWLockExclusive(&g_six_lock);
    double t = now_s(), dt = g_six_t > 0 ? t - g_six_t : 1 / 60.0;
    if (dt > 0.1) dt = 0.1;
    if (player1 && dt > 0.0005) {               // several calls in one go share the last sample
        g_six_t = t;
        long dx = 0, dy = 0;
        if (g_aim == AIM_GYRO && !g_scheme_pad && gfx_focused()) gfx_mouse(&dx, &dy);
        static int said;
        if ((dx || dy) && !said) { said = 1; LOG("[input] mouse aim: first movement %ld,%ld\n", dx, dy); }
        if (InterlockedExchange(&g_recenter, 0)) {
            static const float id[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
            memcpy(g_dir, id, sizeof id);
            memset(g_ang, 0, sizeof g_ang);
        }
        double rev = g_aim_sens / (360.0 * 59.0);   // revolutions a count
        g_rate[0] = (float)((g_aim_invert_y ? -dy : dy) * rev / dt);
        g_rate[1] = 0;
        g_rate[2] = (float)(dx * rev / dt);
        for (int i = 0; i < 3; i++) g_ang[i] += (float)(g_rate[i] * dt);
        six_turn(g_rate, dt);
    }
    int64_t dtns = (int64_t)(dt * 1e9), n = InterlockedIncrement64(&g_sampling);
    memcpy(s, &dtns, 8);
    memcpy(s + 8, &n, 8);
    if (player1) {
        float acc[3] = {-g_dir[2], -g_dir[5], -g_dir[8]};   // gravity: down in the world, seen from the controller
        memcpy(s + 0x10, acc, 12);
        memcpy(s + 0x1c, g_rate, 12);
        memcpy(s + 0x28, g_ang, 12);
        memcpy(s + 0x34, g_dir, 36);
    } else {
        static const float down[3] = {0, 0, -1}, id[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        memcpy(s + 0x10, down, 12);
        memcpy(s + 0x34, id, 36);
    }
    ReleaseSRWLockExclusive(&g_six_lock);
    uint32_t attr = 1;
    memcpy(s + 0x58, &attr, 4);
}
// SixAxisSensorHandle: u8 type, u8 npad id, ... (npad 0 = player 1, 0x20 handheld counts as player 1 too)
static int six_player1(uint32_t handle_addr) {
    uint32_t h;
    memcpy(&h, rt_mem + handle_addr, 4);
    static int said;
    if (!said) { said = 1; LOG("[input] first six-axis handle %#x\n", h); }
    uint32_t np = h >> 8 & 0xff;
    return np == 0 || np == 0x20;
}
// GetSixAxisSensorState(State *out, const SixAxisSensorHandle &h)
static void hid_six_state(Cpu *c) { six_fill(rt_mem + c->r[0], six_player1(c->r[1])); }
// GetSixAxisSensorStates(State *out, int count, const SixAxisSensorHandle &h) -> count written (newest first)
static void hid_six_states(Cpu *c) {
    int count = (int)c->r[1];
    if (count > 16) count = 16;
    if (count < 1) { c->r[0] = 0; return; }
    six_fill(rt_mem + c->r[0], six_player1(c->r[2]));
    for (int i = 1; i < count; i++) memcpy(rt_mem + c->r[0] + i * 0x60, rt_mem + c->r[0], 0x60);
    c->r[0] = (uint32_t)count;
}

// SendVibrationValue (hid.c): handle bytes are style, npad (0 No1, 1 No2, 0x20 handheld) and side; v is low
// amplitude, low frequency, high amplitude, high frequency. A pad has one strong (low) and one weak (high) motor, so
// the two sides join (the larger wins). Sent when the value changes, else every 100 ms to keep it going (200 ms each).
void input_rumble(uint32_t h, const float v[4]) {
    static SRWLOCK lock = SRWLOCK_INIT;
    static float st[2][2][2], sent[2][2] = {{-1, -1}, {-1, -1}};
    static double t_sent[2];
    int np = h >> 8 & 0xFF, side = h >> 16 & 1, p = np == 1;
    if (np != 0 && np != 1 && np != 0x20) return;
    AcquireSRWLockExclusive(&lock);
    st[p][side][0] = (float)clampd(v[0], 0, 1);
    st[p][side][1] = (float)clampd(v[2], 0, 1);
    float lo = fmaxf(st[p][0][0], st[p][1][0]), hi = fmaxf(st[p][0][1], st[p][1][1]);
    double t = now_s();
    int send = lo != sent[p][0] || hi != sent[p][1] || ((lo > 0 || hi > 0) && t - t_sent[p] >= 0.1);
    if (send) {
        static int said;
        if (!said && (lo > 0 || hi > 0)) { said = 1; LOG("[input] the game vibrates (player %d, %.2f %.2f)\n", p + 1, lo, hi); }
        sent[p][0] = lo;
        sent[p][1] = hi;
        t_sent[p] = t;
    }
    ReleaseSRWLockExclusive(&lock);
    double s = g_rumble ? g_rumble_pct / 100.0 : 0;
    if (send) gfx_rumble(pad_of(p), (uint16_t)(lo * s * 65535), (uint16_t)(hi * s * 65535), 200);
}

// ---- the F1 menu's Remap buttons pages (menu.cpp): pad = 0 the keyboard ([Keys], every target), 1 the gamepad
// ([Gamepad buttons] pad_<button>, the 16 buttons). Written to Koppile.ini and applied at once.
int ini_set(const char *section, const char *key, const char *value);
int input_remap_count(int pad) { return pad ? 16 : T_N; }
const char *input_remap_name(int t) { return t >= 0 && t < T_N ? t_names[t] : ""; }
static const char *vk_name(int vk, char one[2]) {
    for (size_t i = 0; i < sizeof k_names / sizeof k_names[0]; i++)
        if (k_names[i].vk == vk) return k_names[i].n;
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) { one[0] = (char)vk, one[1] = 0; return one; }
    return NULL;
}
void input_remap_text(int pad, int t, char *out, size_t n) {
    char one[2];
    out[0] = 0;
    if (pad) { snprintf(out, n, "%s", t < 16 && g_padmap[t] >= 0 ? pad_names[g_padmap[t]] : "-"); return; }
    for (int j = 0; j < MAXK && g_bind[t][j]; j++) {
        const char *s = vk_name(g_bind[t][j], one);
        size_t l = strlen(out);
        if (s) snprintf(out + l, n - l, "%s%s", j ? ", " : "", s);
    }
    if (!out[0]) snprintf(out, n, "-");
}
// Button prompts (ui/prompts.cpp): pad = 1 the pad button (pad_names) Switch button t answers to, as printed on the
// pad (gamepad_layout applied); pad = 0 the first key of target t. "" when none.
void input_prompt_name(int pad, int t, char *out, size_t n) {
    char one[2];
    out[0] = 0;
    if (pad) {
        int p = t >= 0 && t < 16 ? g_padmap[t] : -1;
        if (p >= 0 && p < 4 && g_label) p ^= 1;   // (read_pad's swap: East <-> South, North <-> West)
        if (p >= 0) snprintf(out, n, "%s", pad_names[p]);
        return;
    }
    const char *s = t >= 0 && t < T_N && g_bind[t][0] ? vk_name(g_bind[t][0], one) : NULL;
    if (s) snprintf(out, n, "%s", s);
}
// a known key or mouse button down now (its Koppile.ini name), NULL if none. Generic Shift / Ctrl / Alt win over the
// sided ones (the list's order), as the old build writes them.
const char *input_remap_key_down(void) {
    static char one[2];
    for (size_t i = 0; i < sizeof k_names / sizeof k_names[0]; i++)
        if (k_names[i].vk < 0x100 && (GetAsyncKeyState(k_names[i].vk) & 0x8000)) return k_names[i].n;
    for (int vk = '0'; vk <= 'Z'; vk++)
        if ((vk <= '9' || vk >= 'A') && (GetAsyncKeyState(vk) & 0x8000)) return vk_name(vk, one);
    return NULL;
}
// a pad button by its physical name (pad_names) written for Switch button t; with gamepad_layout=label the face
// buttons are swapped back, since read_pad swaps them before the map
void input_remap_pad(int t, const char *phys) {
    static const char *const swap[][2] = {{"East", "South"}, {"South", "East"}, {"North", "West"}, {"West", "North"}};
    if (g_label)
        for (int i = 0; i < 4; i++) if (!strcmp(phys, swap[i][0])) { phys = swap[i][1]; break; }
    char key[32], v[16];
    snprintf(key, sizeof key, "pad_%s", t_names[t]);
    snprintf(v, sizeof v, "%s", phys);
    ini_set("Gamepad buttons", key, v);
    set_control(key, v);
    LOG("[input] remap: %s = %s\n", key, v);
}
// a key for target t: first in its list, the others kept (the same key isn't listed twice)
void input_remap_key(int t, const char *name) {
    char v[128], one[2];
    int n = snprintf(v, sizeof v, "%s", name);
    for (int j = 0; j < MAXK && g_bind[t][j]; j++) {
        const char *s = vk_name(g_bind[t][j], one);
        if (s && _stricmp(s, name) && j < MAXK - 1) n += snprintf(v + n, sizeof v - (size_t)n, ", %s", s);
    }
    LOG("[input] remap: %s = %s\n", t_names[t], v);
    ini_set("Keys", t_names[t], v);
    set_control(t_names[t], v);                                // (cuts v up)
}
// Reset to defaults: the old build's keys, or each Switch button on its own pad button
void input_remap_reset(int pad) {
    if (pad) {
        for (int t = 0; t < 16; t++) {
            char key[32], v[16];
            snprintf(key, sizeof key, "pad_%s", t_names[t]);
            snprintf(v, sizeof v, "%s", pad_names[t]);
            ini_set("Gamepad buttons", key, v);
            set_control(key, v);
        }
    } else
        for (const char *p = g_default_controls; *p; p += strcspn(p, "\n") + 1) {
            char line[128];
            snprintf(line, sizeof line, "%.*s", (int)strcspn(p, "\n"), p);
            char *eq = strchr(line, '=');
            *eq = 0;
            ini_set("Keys", line, eq + 1);
            set_control(line, eq + 1);
        }
    LOG("[input] remap: %s reset to defaults\n", pad ? "gamepad" : "keyboard");
}

// a setting changed in the F1 menu: applied now
void input_setting(const char *key, const char *value) {
    char v[256];
    snprintf(v, sizeof v, "%s", value);
    set_control(key, v);
    gfx_mouse_grab(g_aim != AIM_OFF && !g_scheme_pad);
}

static void hook(const char *name, GuestFn fn) {
    uint32_t a = loader_find_symbol("sdk", name);
    if (!a || !dispatch_override(a, fn)) LOG("[input] %s: not found, left as it is\n", name);
}

void input_init(void) {
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_start);
    load_controls();
    gfx_mouse_grab(g_aim != AIM_OFF && !g_scheme_pad);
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
