// Copyright (c) 2026 Koppile contributors (MIT).
// The F1 settings menu, drawn with Dear ImGui (Omar Cornut, MIT; engine/third_party/imgui, from LAS Recomp) over the
// game's frame. F1 (or Escape while open) opens and closes it. Settings are Koppile.ini keys, the names the old
// build writes; a change is applied at once (input_setting) and written to the file (ini_set).
// Threads: SDL events arrive on the window thread (ui_event), frames are built and recorded on the renderer's thread
// (ui_draw); one lock keeps ImGui's state to one thread at a time.
// Only settings the engine already uses are listed (the rest of the old menu comes as the features do).
// Gamepads: Start+Back opens and closes it (as in the old build); the d-pad or left stick moves (up to the tabs, then left /
// right to change tab), A changes, B closes.
// They reach ImGui as its keyboard-navigation keys (ImGui's own pad support would open the pads on the renderer's
// thread). The game is paused while it is open (render_wait_menu).
#include <windows.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <SDL3/SDL_vulkan.h>
#include "menu.h"
#include "overlay.h"
#include "imgui.h"
#include "imgui_internal.h"   // RenderNavCursor: the focus ring on the custom controls
#include "backends/imgui_impl_sdl3.h"
#include "backends/imgui_impl_vulkan.h"
// shortcut: the old build's font header (Fredoka 600 + Nunito 800, SIL OFL 1.1, made by tools/make_menu_fonts.py),
// used where it is; move it into engine/ when the old tree goes
#include "../../../recompiler/switchrecomp/runtime/menu_fonts_koppile.h"

extern "C" {
int las_imgui_dyn_vertex = 0;   // LAS Recomp's backend patches stay off: upstream ImGui behaviour
void rt_log(const char *fmt, ...);
int ini_get(const char *key, char *out, size_t n);
int ini_set(const char *section, const char *key, const char *value);
void input_setting(const char *key, const char *value);
int gfx_pad(int n, uint64_t *buttons, int16_t axes[4]);
int gfx_fullscreen(void);
const char *gfx_monitors(void);
void gfx_display_changed(int fullscreen);
}

static CRITICAL_SECTION g_cs;
static volatile LONG g_open;
static int g_ctx, g_vk_ok, g_vk_failed;
static ImFont *g_head, *g_big;
ImFont *ui_font_head(void) { return g_head; }
ImFont *ui_font_big(void) { return g_big; }

// ---- rows: a toggle (0/1), a choice between values, or a slider of whole steps stored as step / scale
enum { TOG, SEG, SLD, SEL };   // SEL: a drop-down list
struct Row {
    int type;
    const char *label, *section, *key, *def;
    const char *opts, *vals;   // SEG/SEL: labels and stored values, '|' separated (SEL with no vals: 0, 1, 2...)
    int lo, hi;                // SLD: steps
    double scale;              // SLD: stored = step / scale ("%.2f" unless scale is 1)
    const char *unit;          // SLD: after the number, in ImGui format text ("%%" shows %)
};
static const char DISPLAY[] = "Display";
static const Row DISPLAY_ROWS[] = {
    {SEG, "Window mode", DISPLAY, "fullscreen", "0", "Windowed|Borderless", "0|1"},
    {SEL, "Window size", DISPLAY, "window_size", "1280x720",
     "Native (match monitor)|1280 x 720|1600 x 900|1920 x 1080|2560 x 1440|3840 x 2160",
     "native|1280x720|1600x900|1920x1080|2560x1440|3840x2160"},
    {SEL, "Monitor", DISPLAY, "monitor", "0", NULL, NULL},   // (options from gfx_monitors)
    // read once at start (interp.c, patch.c): the tab's note says so
    {SEG, "Motion smoothing", "Motion smoothing", "frame_mode", "off", "Off|On|Legacy", "off|interp|legacy60"},
    {SEL, "Legacy frame rate", "Performance", "fps_mode", "60", "60|120", "60|120"},
    {SEG, "Performance overlay", "Performance overlay", "show_fps", "0", "Off|Compact|Detailed", "0|1|2"},
    {SEL, "Overlay corner", "Performance overlay", "overlay_corner", "1", "Top left|Top right|Bottom left|Bottom right", NULL},
    {SLD, "Overlay size", "Performance overlay", "overlay_size", "100", 0, 0, 75, 150, 1, "%%"},
    {SLD, "Overlay opacity", "Performance overlay", "overlay_opacity", "90", 0, 0, 40, 100, 1, "%%"},
};
static const Row CONTROL_ROWS[] = {
    {SEG, "Control scheme", "Gamepad", "control_scheme", "keyboard", "Controller|Keyboard + mouse", "controller|keyboard"},
    {SEG, "Player 1 device", "Gamepad", "player1_device", "gamepad", "Keyboard + mouse|Gamepad 1", "keyboard|gamepad"},
    {SEG, "Mouse aim", "Mouse aim", "mouse_aim", "gyro", "Gyro|Right stick|Off", "gyro|stick|off"},
    {SLD, "Mouse aim sensitivity", "Mouse aim", "mouse_aim_sensitivity", "1.00", 0, 0, 1, 20, 10},
    {TOG, "Invert mouse aim Y", "Mouse aim", "mouse_aim_invert_y", "0"},
    {SLD, "Camera sensitivity X", "Gamepad", "camera_sensitivity_x", "10", 0, 0, 1, 20, 1},
    {SLD, "Camera sensitivity Y", "Gamepad", "camera_sensitivity_y", "10", 0, 0, 1, 20, 1},
    {TOG, "Invert camera X", "Gamepad", "camera_invert_x", "0"},
    {TOG, "Invert camera Y", "Gamepad", "camera_invert_y", "0"},
    {SLD, "Left stick dead zone", "Gamepad", "gamepad_deadzone", "0.15", 0, 0, 0, 40, 100, "%%"},
    {SLD, "Right stick dead zone", "Gamepad", "deadzone_right", "0.15", 0, 0, 0, 40, 100, "%%"},
    {TOG, "Vibration", "Gamepad", "vibration", "1"},
    {SLD, "Vibration strength", "Gamepad", "vibration_strength", "70", 0, 0, 0, 100, 1, "%%"},
};

// Display rows: "fullscreen" shows the window's real mode (F11 changes it without saving), "window_size" stands for
// window_native + window_width + window_height ("native" or "WxH")
static void get(const Row &r, char *v, size_t n) {
    if (!strcmp(r.key, "fullscreen")) { snprintf(v, n, "%d", gfx_fullscreen()); return; }
    if (!strcmp(r.key, "window_size")) {
        char w[16] = "1280", h[16] = "720", nat[16] = "0";
        ini_get("window_width", w, sizeof w), ini_get("window_height", h, sizeof h), ini_get("window_native", nat, sizeof nat);
        if (atoi(nat)) snprintf(v, n, "native");
        else snprintf(v, n, "%dx%d", atoi(w), atoi(h));
        return;
    }
    if (!ini_get(r.key, v, n)) snprintf(v, n, "%s", r.def);
}
static void put(const Row &r, const char *v) {
    int w, h;
    if (!strcmp(r.key, "window_size")) {
        int sized = sscanf(v, "%dx%d", &w, &h) == 2;
        ini_set("Picture", "window_native", sized ? "0" : "1");
        char b[16];
        if (sized) {
            snprintf(b, sizeof b, "%d", w), ini_set(r.section, "window_width", b);
            snprintf(b, sizeof b, "%d", h), ini_set(r.section, "window_height", b);
        }
    } else ini_set(r.section, r.key, v);
    if (r.section == DISPLAY) gfx_display_changed(-1);
    else input_setting(r.key, v);
    rt_log("[menu] %s=%s\n", r.key, v);
}

// the '|'-separated field i of s, into out
static void field(const char *s, int i, char *out, size_t n) {
    for (; i > 0 && s; i--) s = strchr(s, '|') ? strchr(s, '|') + 1 : NULL;
    size_t len = s ? strcspn(s, "|") : 0;
    if (len >= n) len = n - 1;
    memcpy(out, s ? s : "", len);
    out[len] = 0;
}

// ---- the look: docs/settings/settings.html, its pixels at 1280x720 times k (the largest 16:9 box in the window)
static unsigned g_ac = 0x3ad8ff;                               // accent ([Settings menu] accent=#rrggbb)
static float g_k;
static ImVec2 g_o;                                             // the 1280x720 box's top left
static ImDrawList *g_dl;
static int g_tab;                                              // index into TABS
static volatile uint64_t g_anim_at;                            // SDL_GetTicksNS() at the last open / close (the CRT animation)
static int g_picking;                                          // the accent picker is open (g_ac not from the ini)
static volatile LONG g_tab_step;                               // Q / E and the shoulder buttons (window thread)
static float SX(float x) { return g_o.x + x * g_k; }
static float SY(float y) { return g_o.y + y * g_k; }
static ImVec2 S(float x, float y) { return ImVec2(SX(x), SY(y)); }
static ImU32 C(unsigned c, float a = 1) {
    return ImGui::GetColorU32(ImVec4(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, a));
}
static unsigned mix(unsigned a, unsigned b, float t) {         // t of a, the rest b
    unsigned o = 0;
    for (int sh = 0; sh < 24; sh += 8) o |= (unsigned)(((a >> sh) & 255) * t + ((b >> sh) & 255) * (1 - t) + 0.5f) << sh;
    return o;
}
static ImFont *body(void) { return ImGui::GetIO().Fonts->Fonts[0]; }
static void text(ImFont *f, float px, ImVec2 p, ImU32 c, const char *t) { g_dl->AddText(f, px * g_k, p, c, t); }
static float tw(ImFont *f, float px, const char *t) { return f->CalcTextSizeA(px * g_k, FLT_MAX, 0, t).x; }

// a rounded box with a vertical gradient (strips of the same rounded fill, each clipped to its band)
static void grad(float x0, float y0, float x1, float y1, float r, unsigned top, unsigned bot, float a = 1) {
    const int n = 24;
    for (int i = 0; i < n; i++) {
        float b0 = y0 + (y1 - y0) * i / n, b1 = y0 + (y1 - y0) * (i + 1) / n;
        g_dl->PushClipRect(ImVec2(SX(x0), SY(b0)), ImVec2(SX(x1), SY(b1) + 1), true);
        g_dl->AddRectFilled(S(x0, y0), S(x1, y1), C(mix(bot, top, (i + 0.5f) / n), a), r * g_k);
        g_dl->PopClipRect();
    }
}
// horizontal lines every `step` inside a rounded box (each shortened to stay inside the corners)
static void hlines(float x0, float y0, float x1, float y1, float r, float step, ImU32 c) {
    for (float y = y0 + step; y < y1 - 1; y += step) {
        float d = y - y0 < r ? r - (y - y0) : y1 - y < r ? r - (y1 - y) : 0, dx = r - sqrtf(r * r - d * d);
        g_dl->AddLine(S(x0 + dx, y), S(x1 - dx, y), c, g_k);
    }
}
static void vlines(float x0, float y0, float x1, float y1, float r, float step, ImU32 c) {
    for (float x = x0 + step; x < x1 - 1; x += step) {
        float d = x - x0 < r ? r - (x - x0) : x1 - x < r ? r - (x1 - x) : 0, dy = r - sqrtf(r * r - d * d);
        g_dl->AddLine(S(x, y0 + dy), S(x, y1 - dy), c, g_k);
    }
}
static void glow(ImVec2 a, ImVec2 b, float r, unsigned c, float alpha, float spread) {
    for (int i = 1; i <= 4; i++) {
        float e = spread * i / 4 * g_k;
        g_dl->AddRect(ImVec2(a.x - e, a.y - e), ImVec2(b.x + e, b.y + e), C(c, alpha / (i + 1)), r * g_k + e, 0, spread / 4 * g_k);
    }
}

// the handheld: cream body, accent trim, dark bezel, the screen (grid and scanlines), LED, grille, notch
static void device(void) {
    for (int i = 6; i >= 1; i--)                               // its shadow
        g_dl->AddRectFilled(S(80 - i * 4, 40 + 24 - i * 2), S(1200 + i * 4, 680 + 24 + i * 4), C(0, 0.06f), (110 + i * 4) * g_k);
    grad(80, 40, 1200, 680, 120, 0xfbf3dc, 0xd9c79c);
    g_dl->AddRect(S(82, 42), S(1198, 678), C(0xfffaea), 118 * g_k, 0, 3 * g_k);
    unsigned trim = mix(g_ac, 0x1a2a4a, 0.8f);
    grad(110, 66, 1170, 650, 96, trim, mix(trim, 0, 0.7f));
    g_dl->AddRect(S(111, 67), S(1169, 649), C(mix(g_ac, 0xffffff, 0.5f), 0.7f), 95 * g_k, 0, 2 * g_k);
    g_dl->AddRectFilled(S(130, 84), S(1150, 630), C(0x0b1424), 78 * g_k);
    g_dl->AddRect(S(131.5f, 85.5f), S(1148.5f, 628.5f), C(0xffffff, 0.06f), 77 * g_k, 0, 3 * g_k);
    g_dl->AddCircleFilled(S(182, 56), 9 * g_k, C(g_ac, 0.25f));
    g_dl->AddCircleFilled(S(182, 56), 6 * g_k, C(g_ac));
    for (int i = 0; i < 5; i++) g_dl->AddCircleFilled(S(1029 + i * 12, 53), 3 * g_k, C(0xbba878));
    g_dl->AddRectFilled(S(595, 668), S(685, 678), C(0xcdb98a), 5 * g_k);
    // the screen
    grad(144, 98, 1136, 616, 66, 0x16305a, 0x08122a);
    vlines(144, 98, 1136, 616, 66, 26, C(g_ac, 0.3f * 0.22f));
    hlines(144, 98, 1136, 616, 66, 26, C(g_ac, 0.3f * 0.22f));
    hlines(144, 98, 1136, 616, 66, 3, C(0, 0.12f));
}

// the "Settings" banner between two pairs of chevrons
static void banner(void) {
    ImFont *h = ui_font_head();
    float w = tw(h, 24, "Settings") / g_k + 60, x0 = 640 - w / 2, y0 = 120, y1 = 159;
    glow(S(x0, y0), S(x0 + w, y1), 12, g_ac, 0.6f, 12);
    g_dl->AddRectFilled(S(x0, y0), S(x0 + w, y1), C(0x081428, 0.7f), 12 * g_k);
    g_dl->AddRect(S(x0, y0), S(x0 + w, y1), C(g_ac), 12 * g_k, 0, 2.5f * g_k);
    text(h, 24, S(x0 + 30, y0 + 5), C(0xffffff), "Settings");
    for (int side = -1; side <= 1; side += 2)
        for (int j = 0; j < 2; j++) {
            float cx = side < 0 ? x0 - 22 + j * 6 : x0 + w + 22 - j * 6, cy = (y0 + y1) / 2, d = 6 * (float)side;
            ImVec2 pts[3] = {S(cx - d, cy - 7), S(cx, cy), S(cx - d, cy + 7)};
            g_dl->AddPolyline(pts, 3, C(g_ac, j ? 0.5f : 1), 0, 3 * g_k);
        }
}

// a focus ring (keyboard / pad) and the press, for a custom-drawn control
static bool hit(const char *id, ImVec2 a, ImVec2 b, bool *hover = NULL) {
    ImGui::SetCursorScreenPos(a);
    bool pressed = ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y), ImGuiButtonFlags_EnableNav);
    if (hover) *hover = ImGui::IsItemHovered();
    ImGui::RenderNavCursor(ImRect(a, b), ImGui::GetItemID());
    return pressed;
}

// one row: the label left, the control right (x1 = the right edge), 48 px high. The row is one stop for the keyboard
// and pads (Up / Down move row by row): Left / Right change a choice or a slider, Space / A flips a switch, steps a
// choice or opens a list. The mouse works on the controls themselves.
static void row(const Row &r, float x0, float x1, float y) {
    char v[64], o[64], lab[96];
    get(r, v, sizeof v);
    float k = g_k, h = 48 * k, cy = y + h / 2, xr = x1 - 14 * k;
    ImU32 acDim = C(g_ac, 0.3f);
    ImGui::PushID(r.key);
    ImGui::SetCursorScreenPos(ImVec2(x0, y));
    ImGui::SetNextItemAllowOverlap();                          // (the slider under the mouse wins)
    bool pressed = ImGui::InvisibleButton("row", ImVec2(x1 - x0, h), ImGuiButtonFlags_EnableNav);
    bool focus = ImGui::IsItemFocused(), hover = ImGui::IsItemHovered(), mouse = pressed && ImGui::IsMouseReleased(0);
    ImGuiID rid = ImGui::GetItemID();
    if (focus && r.type != SEL)                                // Left / Right are this row's, not navigation's
        ImGui::SetKeyOwner(ImGuiKey_LeftArrow, rid), ImGui::SetKeyOwner(ImGuiKey_RightArrow, rid);
    int dir = focus ? ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, rid) -
                      ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, rid) : 0;
    if (focus || hover) g_dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + h), C(0xffffff, focus ? 0.07f : 0.04f), 14 * k);
    ImGui::RenderNavCursor(ImRect(ImVec2(x0, y), ImVec2(x1, y + h)), ImGui::GetItemID());
    text(body(), 17, ImVec2(x0 + 14 * k, cy - 11 * k), C(0xeaf6ff), r.label);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);          // (the row is the stop, not its parts)
    if (r.type == SEG) {
        float ws[8], total = 0;
        int n = 0, cur = 0;
        for (; n < 8; n++) {
            field(r.opts, n, lab, sizeof lab);
            if (!lab[0]) break;
            field(r.vals, n, o, sizeof o);
            if (!_stricmp(v, o)) cur = n;
            ws[n] = tw(body(), 15, lab) + 28 * k, total += ws[n];
        }
        float x = xr - total, y0 = cy - 19 * k, y1 = cy + 19 * k;
        int want = cur;
        if (mouse) {                                           // the segment clicked
            float mx = ImGui::GetIO().MousePos.x, a = x;
            for (int i = 0; i < n; a += ws[i++]) if (mx >= a && mx < a + ws[i]) want = i;
        } else if (pressed) want = (cur + 1) % n;
        else if (dir) want = cur + dir < 0 ? 0 : cur + dir >= n ? n - 1 : cur + dir;
        if (want != cur) field(r.vals, want, o, sizeof o), put(r, o), cur = want;
        for (int i = 0; i < n; i++) {
            field(r.opts, i, lab, sizeof lab);
            bool on = i == cur, hov = ImGui::IsMouseHoveringRect(ImVec2(x, y0), ImVec2(x + ws[i], y1));
            ImDrawFlags fl = n == 1 ? 0 : i == 0 ? ImDrawFlags_RoundCornersLeft : i == n - 1 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone;
            if (on) g_dl->AddRectFilled(ImVec2(x, y0), ImVec2(x + ws[i], y1), C(g_ac), 12 * k, fl);
            if (i) g_dl->AddLine(ImVec2(x, y0), ImVec2(x, y1), acDim, 1.5f * k);
            text(body(), 15, ImVec2(x + 14 * k, cy - 10 * k), on ? C(0x06162c) : C(hov ? 0xffffff : 0xbcd6ea), lab);
            x += ws[i];
        }
        g_dl->AddRect(ImVec2(xr - total, y0), ImVec2(xr, y1), acDim, 12 * k, 0, 2 * k);
    } else if (r.type == TOG) {
        bool on = atoi(v) != 0;
        if (pressed || (dir && (dir > 0) != on)) put(r, on ? "0" : "1"), on = !on;
        ImVec2 a(xr - 58 * k, cy - 16 * k), b(xr, cy + 16 * k);
        g_dl->AddRectFilled(a, b, on ? C(mix(g_ac, 0x0a1e3c, 0.35f)) : C(0x0a1e3c, 0.9f), 16 * k);
        g_dl->AddRect(a, b, on ? C(g_ac) : acDim, 16 * k, 0, 2 * k);
        ImVec2 knob(a.x + (3 + 11 + (on ? 26 : 0)) * k, cy);
        if (on) g_dl->AddCircleFilled(knob, 15 * k, C(g_ac, 0.25f));
        g_dl->AddCircleFilled(knob, 11 * k, on ? C(g_ac) : C(0x9fb6c8));
    } else if (r.type == SLD) {
        int step = (int)lround(atof(v) * r.scale), was = step;
        float sx0 = xr - 56 * k - 12 * k - 240 * k, sx1 = sx0 + 240 * k;
        // the mouse drags ImGui's slider (drawn invisible; the track and thumb are drawn over it); keys step it
        ImGui::PushStyleColor(ImGuiCol_FrameBg, 0), ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, 0);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, 0), ImGui::PushStyleColor(ImGuiCol_SliderGrab, 0);
        ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, 0);
        ImGui::SetCursorScreenPos(ImVec2(sx0, cy - ImGui::GetFrameHeight() / 2));
        ImGui::SetNextItemWidth(sx1 - sx0);
        ImGui::SliderInt("##v", &step, r.lo, r.hi, "", ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopStyleColor(5);
        step += dir;
        step = step < r.lo ? r.lo : step > r.hi ? r.hi : step;
        if (step != was) {
            if (r.scale == 1) snprintf(o, sizeof o, "%d", step);
            else snprintf(o, sizeof o, "%.2f", step / r.scale);
            put(r, o);
        }
        float f = r.hi > r.lo ? (float)(step - r.lo) / (r.hi - r.lo) : 0, tx = sx0 + 8 * k + f * (sx1 - sx0 - 16 * k);
        g_dl->AddRectFilled(ImVec2(sx0, cy - 3 * k), ImVec2(sx1, cy + 3 * k), C(0xffffff, 0.18f), 3 * k);
        g_dl->AddRectFilled(ImVec2(sx0, cy - 3 * k), ImVec2(tx, cy + 3 * k), C(g_ac), 3 * k);
        g_dl->AddCircleFilled(ImVec2(tx, cy), 12 * k, C(g_ac, 0.25f));
        g_dl->AddCircleFilled(ImVec2(tx, cy), 9 * k, C(g_ac));
        snprintf(lab, sizeof lab, "%d", step);
        if (r.unit) strcat(lab, "%");
        text(body(), 16, ImVec2(xr - tw(body(), 16, lab), cy - 11 * k), C(mix(g_ac, 0xffffff, 0.55f)), lab);
    } else {                                                   // SEL: the design's .ctl box; its list is a popup
        const char *opts = r.opts ? r.opts : gfx_monitors();
        char shown[64];
        snprintf(shown, sizeof shown, "%s", v);              // (a value not in the list shows as it is)
        float wmax = 0;
        for (int i = 0; field(opts, i, lab, sizeof lab), lab[0]; i++) {
            if (r.vals) field(r.vals, i, o, sizeof o); else snprintf(o, sizeof o, "%d", i);
            if (!_stricmp(v, o)) snprintf(shown, sizeof shown, "%s", lab);
            if (tw(body(), 15, lab) > wmax) wmax = tw(body(), 15, lab);
        }
        float w = wmax + 64 * k > 240 * k ? wmax + 64 * k : 240 * k;
        ImVec2 a(xr - w, cy - 20 * k), b(xr, cy + 20 * k);
        g_dl->AddRectFilled(a, b, C(0x0a1e3c, 0.9f), 12 * k);
        g_dl->AddRect(a, b, focus || hover ? C(g_ac, 0.6f) : acDim, 12 * k, 0, 2 * k);
        text(body(), 15, ImVec2(a.x + 12 * k, cy - 10 * k), C(0xeaf6ff), shown);
        float ax = b.x - 22 * k;                               // the arrow
        g_dl->AddTriangleFilled(ImVec2(ax - 6 * k, cy - 3 * k), ImVec2(ax + 6 * k, cy - 3 * k), ImVec2(ax, cy + 4 * k), C(0xeaf6ff));
        ImGui::PopItemFlag();
        if (pressed) ImGui::OpenPopup("list");
        ImGui::SetNextWindowPos(ImVec2(a.x, b.y + 4 * k));
        ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(w, FLT_MAX));
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 12 * k), ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 2 * k);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6 * k, 6 * k));
        if (ImGui::BeginPopup("list")) {
            ImGui::SetWindowFontScale(15.f / 13);
            for (int i = 0; field(opts, i, lab, sizeof lab), lab[0]; i++) {
                if (r.vals) field(r.vals, i, o, sizeof o); else snprintf(o, sizeof o, "%d", i);
                bool sel = !_stricmp(v, o);
                if (ImGui::Selectable(lab, sel, 0, ImVec2(0, 30 * k))) put(r, o);
                if (sel && ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(3);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);      // (balances the pop below)
    }
    ImGui::PopItemFlag();
    ImGui::PopID();
}

// settings.html's SVG icons as ImGui paths: o = the top left, px = the drawn size of the viewBox (24, or 96 for the
// Extras cards), w = the stroke width in viewBox units
enum { IC_DISPLAY, IC_GRAPHICS, IC_GAMEPLAY, IC_CONTROLS, IC_CHEATS, IC_SILLY, IC_EXTRAS, IC_MULTI, IC_GALLERY, IC_VR };
static void icon(int id, ImVec2 o, float px, ImU32 col, float w) {
    float u = px / (id >= IC_MULTI ? 96 : 24);
    ImDrawList *d = g_dl;
    auto P = [&](float x, float y) { return ImVec2(o.x + x * u, o.y + y * u); };
    auto L = [&](float x, float y) { d->PathLineTo(P(x, y)); };
    auto B = [&](float ax, float ay, float bx, float by, float x, float y) { d->PathBezierCubicCurveTo(P(ax, ay), P(bx, by), P(x, y)); };
    auto A = [&](float cx, float cy, float r, float a0, float a1) { d->PathArcTo(P(cx, cy), r * u, a0 * IM_PI / 180, a1 * IM_PI / 180); };
    auto open = [&]() { d->PathStroke(col, 0, w * u); };
    auto shut = [&]() { d->PathStroke(col, ImDrawFlags_Closed, w * u); };
    auto line = [&](float x0, float y0, float x1, float y1) { L(x0, y0), L(x1, y1), open(); };
    auto box = [&](float x, float y, float s) { d->AddRect(P(x, y), P(x + s, y + s), col, 2 * u, 0, w * u); };
    auto ring = [&](float x, float y, float r) { d->AddCircle(P(x, y), r * u, col, 0, w * u); };
    auto dot = [&](float x, float y) { d->AddCircleFilled(P(x, y), (0.6f + w / 2) * u, col); };
    switch (id) {
    case IC_DISPLAY: d->AddRect(P(3, 4), P(21, 16), col, 2 * u, 0, w * u), line(8, 20, 16, 20), line(12, 16, 12, 20); break;
    case IC_GRAPHICS: {
        static const float s[] = {12, 3, 14.5f, 8, 20, 8.8f, 16, 12.7f, 16.9f, 18.2f, 12, 15.6f, 7.1f, 18.2f, 8, 12.7f, 4, 8.8f, 9.5f, 8};
        for (int i = 0; i < 20; i += 2) L(s[i], s[i + 1]);
        shut();
        break;
    }
    case IC_GAMEPLAY:
        line(12, 21, 12, 8);
        L(12, 13), B(9, 13, 6, 11, 5, 8), B(8, 8, 11, 10, 12, 13), shut();
        L(12, 9), B(15, 9, 18, 7, 19, 4), B(16, 4, 13, 6, 12, 9), shut();
        break;
    case IC_CONTROLS:
        L(6, 8), A(18, 12, 4, -90, 0), L(22, 13), A(19, 13, 3, 0, 143.13f), L(15, 13), L(9, 13), L(7.4f, 14.8f);
        A(5, 13, 3, 36.87f, 180), L(2, 12), A(6, 12, 4, 180, 270), shut();
        line(7, 10.5f, 7, 13.5f), line(5.5f, 12, 8.5f, 12), dot(16, 11), dot(18, 13);
        break;
    case IC_CHEATS:
        L(12, 3), L(19, 6), L(19, 11), B(19, 16, 16, 19, 12, 21), B(8, 19, 5, 16, 5, 11), L(5, 6), shut();
        L(9, 12), L(11, 14), L(15, 10), open();
        break;
    case IC_SILLY: ring(12, 12, 9), L(8, 14), B(9.2f, 15.6f, 10.5f, 16.4f, 12, 16.4f), B(13.5f, 16.4f, 14.8f, 15.6f, 16, 14), open(), dot(9, 10), dot(15, 10); break;
    case IC_EXTRAS: box(3, 3, 8), box(13, 3, 8), box(3, 13, 8), line(17, 13, 17, 21), line(13, 17, 21, 17); break;
    case IC_MULTI:
        ring(34, 34, 12), ring(64, 38, 10);
        L(12, 76), B(14, 62, 23, 54, 34, 54), B(45, 54, 54, 62, 56, 76), open();
        L(50, 76), B(51, 65, 57, 58, 64, 58), B(71, 58, 77, 65, 78, 76), open();
        break;
    case IC_GALLERY:
        L(48, 14), L(78, 30), L(78, 66), L(48, 82), L(18, 66), L(18, 30), shut();
        L(18, 30), L(48, 46), L(78, 30), open(), line(48, 46, 48, 82);
        L(30, 86), B(36, 90, 42, 91, 48, 91), B(54, 91, 60, 90, 66, 86), open();   // (0.6 opacity in the design)
        break;
    case IC_VR:
        L(14, 34), A(82, 40, 6, -90, 0), A(82, 58, 6, 0, 90), L(62, 64), L(54, 54), L(42, 54), L(34, 64);
        A(14, 58, 6, 90, 180), A(14, 40, 6, 180, 270), shut();
        ring(30, 49, 7), ring(66, 49, 7);
        break;
    }
}

// the Extras tab: three "Coming soon" cards (nothing behind them yet, so they take no input)
static void extras(ImVec2 p0, ImVec2 p1) {
    static const struct { const char *name; int ic; } cards[] = {{"Multiplayer", IC_MULTI}, {"3D Gallery", IC_GALLERY}, {"VR Mode", IC_VR}};
    float k = g_k, gap = 22 * k, x = p0.x + 34 * k, y0 = p0.y + 30 * k, y1 = p1.y - 30 * k;
    float w = (p1.x - p0.x - 68 * k - 2 * gap) / 3, cy = (y0 + y1) / 2;
    for (auto &c : cards) {
        g_dl->AddRectFilled(ImVec2(x, y0), ImVec2(x + w, y1), C(0x0a1c38, 0.7f), 24 * k);
        g_dl->AddRect(ImVec2(x, y0), ImVec2(x + w, y1), C(g_ac, 0.3f), 24 * k, 0, 2.5f * k);
        float cx = x + w / 2, top = cy - 88 * k;
        icon(c.ic, ImVec2(cx - 48 * k, top), 96 * k, C(mix(g_ac, 0x5a6a80, 0.55f), 0.7f), 2.2f);
        text(ui_font_head(), 22, ImVec2(cx - tw(ui_font_head(), 22, c.name) / 2, top + 110 * k), C(0x9fb6c8), c.name);
        const char *pill = "COMING SOON";
        float pw = tw(body(), 13, pill) + 24 * k, py = top + 151 * k;
        g_dl->AddRectFilled(ImVec2(cx - pw / 2, py), ImVec2(cx + pw / 2, py + 25 * k), C(mix(g_ac, 0x88aaaa, 0.7f)), 12.5f * k);
        text(body(), 13, ImVec2(cx - pw / 2 + 12 * k, py + 4 * k), C(0x06162c), pill);
        x += w + gap;
    }
}

struct Tab { const char *name; int ic; const Row *rows; int n; const char *note; };
#define ROWS(a) a, (int)(sizeof a / sizeof *a)
// Graphics, Gameplay, Cheats and Silly (settings.html) are left out until the engine has those features
static const Tab TABS[] = {
    {"Display", IC_DISPLAY, ROWS(DISPLAY_ROWS),
     "F11 or Alt+Enter switches the window mode for this run. F7 cycles the overlay.\n"
     "Motion smoothing and the legacy frame rate apply when the game is started again."},
    {"Controls", IC_CONTROLS, ROWS(CONTROL_ROWS), "Keys and buttons: [Keys] and [Gamepad buttons] in Koppile.ini."},
    {"Extras", IC_EXTRAS, NULL, 0, NULL},
};
static const int NT = (int)(sizeof TABS / sizeof *TABS);

static void tabs(void) {
    ImFont *h = ui_font_head();
    float k = g_k, ws[8], total = 0;
    const int n = NT;
    for (int i = 0; i < n; i++) ws[i] = tw(h, 17, TABS[i].name) + 60 * k, total += ws[i] + (i ? 8 * k : 0);
    float x = SX(640) - total / 2;
    for (int i = 0; i < n; i++) {
        bool on = i == g_tab, hov;
        float y0 = SY(171) + (on ? 2 * k : 0), y1 = SY(217);
        ImGui::PushID(i);
        if (hit("tab", ImVec2(x, y0), ImVec2(x + ws[i], y1), &hov)) g_tab = i;
        ImGui::PopID();
        if (on) glow(ImVec2(x, y0), ImVec2(x + ws[i], y1), 14, g_ac, 0.3f, 8);
        g_dl->AddRectFilled(ImVec2(x, y0), ImVec2(x + ws[i], y1), on ? C(0x0e2244) : C(0x0a1830, 0.85f), 14 * k, ImDrawFlags_RoundCornersTop);
        g_dl->PushClipRect(ImVec2(x - 2 * k, y0 - 2 * k), ImVec2(x + ws[i] + 2 * k, y1 - k), true);   // (no bottom edge: it opens into the panel)
        g_dl->AddRect(ImVec2(x, y0), ImVec2(x + ws[i], y1 + 14 * k), on ? C(g_ac) : C(g_ac, hov ? 0.6f : 0.3f), 14 * k, ImDrawFlags_RoundCornersTop, 2 * k);
        g_dl->PopClipRect();
        ImU32 tc = C(on || hov ? 0xffffff : 0xcfe8f8);
        icon(TABS[i].ic, ImVec2(x + 16 * k, (y0 + y1) / 2 - 10 * k), 20 * k, tc, 2);
        text(h, 17, ImVec2(x + 44 * k, y0 + 10 * k), tc, TABS[i].name);
        x += ws[i] + 8 * k;
    }
}

// the footer: accent swatches left, key hints right
static const unsigned ACCENTS[] = {0x3ad8ff, 0x4cf08a, 0xffb347, 0xff5c8a, 0xb98cff, 0xffe14a};
static void save_accent(unsigned c) {
    char b[16];
    snprintf(b, sizeof b, "#%06x", c);
    ini_set("Settings menu", "accent", b);
    rt_log("[menu] accent=%s\n", b);
}
static void footer(void) {
    float k = g_k, y = SY(576);
    text(body(), 14, ImVec2(SX(190), y - 10 * k), C(0xbcd6ea), "Accent");
    float x = SX(190) + tw(body(), 14, "Accent") + 10 * k;
    for (unsigned c : ACCENTS) {
        ImVec2 m(x + 14 * k, y);
        ImGui::PushID((int)c);
        if (hit("acc", ImVec2(x, y - 14 * k), ImVec2(x + 28 * k, y + 14 * k))) save_accent(c);
        ImGui::PopID();
        if (c == g_ac) g_dl->AddCircle(m, 17 * k, C(g_ac), 0, 2 * k), g_dl->AddCircle(m, 21 * k, C(g_ac, 0.3f), 0, 3 * k);
        g_dl->AddCircleFilled(m, 14 * k, C(c));
        g_dl->AddCircle(m, 13 * k, C(0xffffff, c == g_ac ? 1 : 0.5f), 0, 2 * k);
        x += 36 * k;
    }
    // any colour: the design's colour box; its picker is a popup above it, saved when the popup closes (not every drag)
    ImVec2 a(x + 2 * k, y - 15 * k), b(x + 42 * k, y + 15 * k);
    if (hit("custom", a, b)) ImGui::OpenPopup("picker");
    g_dl->AddRectFilled(a, b, C(g_ac), 8 * k);
    g_dl->AddRect(a, b, C(0xffffff, 0.5f), 8 * k, 0, 2 * k);
    ImGui::SetNextWindowPos(ImVec2(a.x, a.y - 8 * k), 0, ImVec2(0, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 12 * k), ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 2 * k);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * k, 10 * k));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, C(0x0c1c38, 0.97f)), ImGui::PushStyleColor(ImGuiCol_Border, C(g_ac));   // (as the lists)
    if (ImGui::BeginPopup("picker")) {
        float c[3] = {((g_ac >> 16) & 255) / 255.f, ((g_ac >> 8) & 255) / 255.f, (g_ac & 255) / 255.f};
        ImGui::SetNextItemWidth(220 * k);
        if (ImGui::ColorPicker3("##accent", c, ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_PickerHueBar |
                                ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_Uint8))
            g_ac = (unsigned)lroundf(c[0] * 255) << 16 | (unsigned)lroundf(c[1] * 255) << 8 | (unsigned)lroundf(c[2] * 255);
        g_picking = 1;
        ImGui::EndPopup();
    } else if (g_picking) {
        g_picking = 0;
        save_accent(g_ac);
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
    // key hints, right to left
    struct { const char *keys[2]; const char *what; } hints[] = {{{"Esc", 0}, "Back"}, {{"Q", "E"}, "Change tab"}, {{"F1", 0}, "Close"}};
    float xr = SX(1090);
    for (auto &hn : hints) {
        xr -= tw(body(), 13, hn.what);
        text(body(), 13, ImVec2(xr, y - 9 * k), C(0xbcd6ea), hn.what);
        xr -= 5 * k;
        for (int j = 1; j >= 0; j--) {
            if (!hn.keys[j]) continue;
            float w = tw(body(), 12, hn.keys[j]) + 10 * k;
            if (w < 22 * k) w = 22 * k;
            xr -= w;
            g_dl->AddRectFilled(ImVec2(xr, y - 11 * k), ImVec2(xr + w, y + 11 * k), C(0xe8f2fa), 11 * k);
            text(body(), 12, ImVec2(xr + (w - tw(body(), 12, hn.keys[j])) / 2, y - 8 * k), C(0x0b1a30), hn.keys[j]);
            xr -= 5 * k;
        }
        xr -= 14 * k;
    }
}

// ---- the CRT open / close (settings.html's crtOpen / crtShut keyframes and the device's transition)
static float bezier(float x1, float y1, float x2, float y2, float x) {   // CSS cubic-bezier() at x
    float lo = 0, hi = 1, t = x;
    for (int i = 0; i < 24; i++) {
        t = (lo + hi) / 2;
        float bx = 3 * (1 - t) * (1 - t) * t * x1 + 3 * (1 - t) * t * t * x2 + t * t * t;
        (bx < x ? lo : hi) = t;
    }
    return 3 * (1 - t) * (1 - t) * t * y1 + 3 * (1 - t) * t * t * y2 + t * t * t;
}
enum { E_OPEN, E_OUT, E_IN, E_DEV, E_DEF };
static float eased(int e, float x) {
    x = x < 0 ? 0 : x > 1 ? 1 : x;
    static const float E[][4] = {{.2f, .8f, .3f, 1}, {0, 0, .58f, 1}, {.42f, 0, 1, 1}, {.2f, .8f, .3f, 1.15f}, {.25f, .1f, .25f, 1}};
    return bezier(E[e][0], E[e][1], E[e][2], E[e][3], x);
}
// a keyframed value at p (0..1): n stops, each segment eased (as CSS animations do)
static float keys(float p, int n, const float *at, const float *v, int e) {
    if (p <= at[0]) return v[0];
    for (int i = 1; i < n; i++)
        if (p <= at[i]) return v[i - 1] + (v[i] - v[i - 1]) * eased(e, (p - at[i - 1]) / (at[i] - at[i - 1]));
    return v[n - 1];
}
static const float OPEN_S = 0.55f, SHUT_S = 0.4f, SHUT_DEV_AT = 0.38f, SHUT_ALL_S = SHUT_DEV_AT + 0.35f;
struct Anim { float dev, devop, dim, sx, sy, bright, line, line_sx, dot; };
static Anim anim(bool open, float t) {
    Anim a;
    if (open) {
        float p = t / OPEN_S;
        static const float k4[] = {0, .35f, .75f, 1}, sy[] = {.004f, .004f, 1.04f, 1}, br[] = {4, 4, 1.6f, 1};
        static const float k5[] = {0, .18f, .45f, .7f, 1}, ln[] = {0, 1, 1, 0, 0}, k2[] = {0, .18f}, lsx[] = {.05f, 1};
        static const float kd[] = {0, .12f, .5f, .8f, 1}, dt[] = {0, 1, .9f, 0, 0};
        a.sx = 1, a.sy = keys(p, 4, k4, sy, E_OPEN), a.bright = keys(p, 4, k4, br, E_OPEN);
        a.line = keys(p, 5, k5, ln, E_OUT), a.line_sx = keys(p, 2, k2, lsx, E_OUT), a.dot = keys(p, 5, kd, dt, E_OUT);
        a.dev = eased(E_DEV, t / .35f), a.devop = eased(E_DEF, t / .25f), a.dim = eased(E_DEF, t / .3f);
    } else {
        float p = t / SHUT_S, q = t - SHUT_DEV_AT;
        static const float k3[] = {0, .55f, 1}, sx[] = {1, 1, 0}, sy[] = {1, .004f, .004f}, br[] = {1, 3, 3};
        static const float kl[] = {0, .5f, 1}, ln[] = {0, 1, 0}, lsx[] = {1, 1, 0};
        a.sx = keys(p, 3, k3, sx, E_IN), a.sy = keys(p, 3, k3, sy, E_IN), a.bright = keys(p, 3, k3, br, E_IN);
        a.line = keys(p, 3, kl, ln, E_IN), a.line_sx = keys(p, 3, kl, lsx, E_IN), a.dot = 0;
        a.dev = 1 - eased(E_DEV, q / .35f), a.devop = 1 - eased(E_DEF, q / .25f), a.dim = 1 - eased(E_DEF, q / .3f);
    }
    return a;
}
static ImU32 col_scale(ImU32 c, float bright, float alpha) {   // CSS brightness() and opacity on a vertex colour
    ImU32 o = 0;
    for (int sh = 0; sh < 24; sh += 8) {
        float v = ((c >> sh) & 255) * bright;
        o |= (ImU32)(v > 255 ? 255 : v) << sh;
    }
    return o | (ImU32)(((c >> 24) & 255) * (alpha < 0 ? 0 : alpha > 1 ? 1 : alpha)) << 24;
}
// After ImGui::Render: the background list from (v0, c0) is the device (moved and faded); the window lists are the
// screen's content (squashed toward the screen's middle, brightened, then moved with the device); the foreground list
// is the CRT line (moved with the device). The dim before v0 only fades.
static struct { bool on; Anim a; int vdim, v0, c0; } g_fx;
static void apply_anim(void) {
    if (!g_fx.on) return;
    const Anim &a = g_fx.a;
    ImVec2 dc = S(640, 360), sc = S(640, 357);
    float s = .94f + .06f * a.dev, ty = 40 * (1 - a.dev) * g_k;
    auto dev = [&](ImVec2 p) { return ImVec2(dc.x + (p.x - dc.x) * s, dc.y + (p.y - dc.y) * s + ty); };
    ImDrawList *bg = ImGui::GetBackgroundDrawList(), *fg = ImGui::GetForegroundDrawList();
    for (ImDrawList *l : ImGui::GetDrawData()->CmdLists) {
        int v = l == bg ? g_fx.vdim : 0, c = l == bg ? g_fx.c0 : 0;
        for (; v < l->VtxBuffer.Size; v++) {
            ImDrawVert &x = l->VtxBuffer[v];
            if (l == bg && v < g_fx.v0) { x.col = col_scale(x.col, 1, a.dim); continue; }
            if (l != bg && l != fg)
                x.pos = ImVec2(sc.x + (x.pos.x - sc.x) * a.sx, sc.y + (x.pos.y - sc.y) * a.sy), x.col = col_scale(x.col, a.bright, 1);
            x.pos = dev(x.pos), x.col = col_scale(x.col, 1, a.devop);
        }
        for (; c < l->CmdBuffer.Size; c++) {
            ImVec4 &r = l->CmdBuffer[c].ClipRect;
            ImVec2 p0 = dev(ImVec2(r.x, r.y)), p1 = dev(ImVec2(r.z, r.w));
            r = ImVec4(p0.x, p0.y, p1.x, p1.y);
        }
    }
}
// the bright line across the screen's middle and its glowing centre (foreground list)
static void crt_line(const Anim &a) {
    ImDrawList *d = ImGui::GetForegroundDrawList();
    float k = g_k, hw = 496 * a.line_sx, y = 357;
    unsigned ac2 = mix(g_ac, 0xffffff, 0.55f);
    d->PushClipRect(S(144, 98), S(1136, 616), true);
    if (a.line > 0.003f) {
        for (int i = 4; i >= 1; i--)                           // (box-shadow 14 px and 40 px)
            d->AddRectFilled(S(640 - hw - i * 6, y - 2 - i * 6), S(640 + hw + i * 6, y + 2 + i * 6), C(g_ac, a.line * 0.12f), 6 * i * k);
        d->AddRectFilled(S(640 - hw, y - 2), S(640 + hw, y + 2), C(ac2, a.line));
    }
    if (a.dot > 0.003f) {                                      // (radial gradient: white, accent at 40%, clear at 72%)
        d->AddEllipseFilled(S(640, y), ImVec2(50 * k, 9.4f * k), C(ac2, a.dot * 0.35f));
        d->AddEllipseFilled(S(640, y), ImVec2(28 * k, 5.2f * k), C(ac2, a.dot * 0.8f));
        d->AddEllipseFilled(S(640, y), ImVec2(12 * k, 2.4f * k), C(0xffffff, a.dot));
    }
    d->PopClipRect();
}

static void draw_menu(bool open, float t) {
    ImGuiIO &io = ImGui::GetIO();
    ImVec2 ds = io.DisplaySize;
    g_k = ds.x / 1280 < ds.y / 720 ? ds.x / 1280 : ds.y / 720;
    g_o = ImVec2((ds.x - 1280 * g_k) / 2, (ds.y - 720 * g_k) / 2);
    if (!open && GImGui->OpenPopupStack.Size) ImGui::ClosePopupToLevel(0, false);   // (it reads the stack: never when empty)            // (closing: a list or the picker goes; the picker saves)
    char acc[16];
    if (!g_picking && ini_get("accent", acc, sizeof acc) && acc[0] == '#') g_ac = (unsigned)strtoul(acc + 1, NULL, 16) & 0xFFFFFF;
    g_tab = (g_tab + (int)InterlockedExchange(&g_tab_step, 0) + NT * 8) % NT;
    g_fx.a = anim(open, t);
    g_fx.on = open ? t < OPEN_S : true;
    // the dimmed game and the device on the background list (over the F7 overlay), so they don't squash with the content
    ImDrawList *bg = ImGui::GetBackgroundDrawList();
    g_fx.vdim = bg->VtxBuffer.Size;
    bg->AddRectFilled(ImVec2(0, 0), ds, C(0x040a14, 0.55f));
    g_fx.v0 = bg->VtxBuffer.Size;
    bg->AddDrawCmd();                                          // (the device's own commands: their clip rects move)
    g_fx.c0 = bg->CmdBuffer.Size - 1;
    g_dl = bg;
    device();
    if (g_fx.on) crt_line(g_fx.a);
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ds);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_NavCursor, C(0xffffff));
    ImGui::Begin("##settings", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
    g_dl = ImGui::GetWindowDrawList();
    banner();
    tabs();
    // the panel and its rows (scrolling inside it)
    float k = g_k;
    ImVec2 p0 = S(190, 215), p1 = S(1090, 552);
    glow(p0, p1, 28, g_ac, 0.3f, 18);
    g_dl->AddRectFilled(p0, p1, C(0x08142a, 0.78f), 28 * k);
    g_dl->AddRect(p0, p1, C(g_ac), 28 * k, 0, 2.5f * k);
    footer();
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 12 * k, p0.y + 16 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 14 * k);   // (the focus ring's corners)
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 6 * k);
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, 0), ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, C(g_ac, 0.7f));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, C(0x0c1c38, 0.97f)), ImGui::PushStyleColor(ImGuiCol_Header, C(g_ac, 0.3f));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, C(g_ac, 0.5f)), ImGui::PushStyleColor(ImGuiCol_Border, C(g_ac));
    ImGui::BeginChild("rows", ImVec2(p1.x - p0.x - 24 * k, p1.y - p0.y - 34 * k), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    ImGui::SetWindowFontScale(15.f / 13);
    g_dl = ImGui::GetWindowDrawList();
    ImVec2 c0 = ImGui::GetCursorScreenPos();
    float x0 = c0.x, x1 = c0.x + ImGui::GetContentRegionAvail().x, y = c0.y;
    const Tab &tb = TABS[g_tab];
    static uint64_t opened_at;                                 // just opened, or another tab: focus its first row
    static int last_tab = -1;
    if (tb.n && open && (g_anim_at != opened_at || g_tab != last_tab)) ImGui::SetKeyboardFocusHere();
    if (open) opened_at = g_anim_at, last_tab = g_tab;
    for (int i = 0; i < tb.n; i++, y += 54 * k) row(tb.rows[i], x0, x1, y);
    if (tb.note) {
        text(body(), 13, ImVec2(x0 + 14 * k, y + 6 * k), C(0x9fb6c8), tb.note);
        ImGui::SetCursorScreenPos(ImVec2(x0, y + 50 * k));
        ImGui::Dummy(ImVec2(1, 1));                            // (the scroll height)
    }
    if (!tb.rows) extras(p0, p1);
    ImGui::EndChild();
    ImGui::PopStyleColor(6);
    ImGui::PopStyleVar(2);
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// ---- threads and Vulkan
static volatile LONG g_closing;     // closed, but the key or click that closed it is still held
static void set_open(int on) {
    if (InterlockedExchange(&g_open, on) != on) g_anim_at = SDL_GetTicksNS(), rt_log("[menu] %s\n", on ? "opened" : "closed");
    if (!on) g_closing = 1;
}
// open, or just closed with a key, mouse or pad button still down (the game reads them itself, so it would see it)
extern "C" int ui_open(void) {
    if (g_open) return 1;
    if (!g_closing) return 0;
    for (int vk = 1; vk < 0xFF; vk++)
        if (GetAsyncKeyState(vk) & 0x8000) return 1;
    uint64_t b;
    int16_t ax[4];
    for (int n = 0; n < 8; n++)
        if (gfx_pad(n, &b, ax) && b) return 1;
    g_closing = 0;
    return 0;
}

extern "C" void ui_init(SDL_Window *win) {
    InitializeCriticalSection(&g_cs);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = NULL;                                     // no imgui.ini
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();
    // the fonts at twice their size at 1280x720 (13 px), drawn at FontGlobalScale = display scale / 2 (ui_draw)
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;                           // (static arrays)
    io.Fonts->AddFontFromMemoryTTF((void *)menu_font_body, sizeof menu_font_body, 26.0f, &fc);
    g_head = io.Fonts->AddFontFromMemoryTTF((void *)menu_font_head, sizeof menu_font_head, 26.0f, &fc);
    g_big = io.Fonts->AddFontFromMemoryTTF((void *)menu_font_head, sizeof menu_font_head, 88.0f, &fc);
    ImGui_ImplSDL3_InitForVulkan(win);
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, NULL, 0);
    g_ctx = 1;
}

// a pad button or left-stick direction as ImGui's navigation key (0 = none)
static ImGuiKey pad_key(const SDL_Event *e, int *down) {
    static int stick[4];                                       // left, right, up, down held
    static const ImGuiKey dirs[4] = {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow};
    if (e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        if (e->gaxis.axis > SDL_GAMEPAD_AXIS_LEFTY) return ImGuiKey_None;
        int d = e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX ? 0 : 2, v = e->gaxis.value;
        for (int i = 0; i < 2; i++) {                          // (a direction is held past half way, let go under a quarter)
            int on = i ? v > 0 : v < 0, mag = v < 0 ? -v : v;
            int now = on && (mag > 16000 || (stick[d + i] && mag > 8000));
            if (now != stick[d + i]) { stick[d + i] = now; *down = now; return dirs[d + i]; }
        }
        return ImGuiKey_None;
    }
    *down = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    switch (e->gbutton.button) {
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return ImGuiKey_LeftArrow;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return ImGuiKey_RightArrow;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return ImGuiKey_UpArrow;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return ImGuiKey_DownArrow;
    case SDL_GAMEPAD_BUTTON_SOUTH: return ImGuiKey_Space;
    case SDL_GAMEPAD_BUTTON_EAST: return ImGuiKey_Escape;
    default: return ImGuiKey_None;
    }
}

extern "C" int ui_event(const SDL_Event *e) {
    if (!g_ctx) return 0;
    if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e->type == SDL_EVENT_GAMEPAD_BUTTON_UP ||
        e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        SDL_Gamepad *p = SDL_GetGamepadFromID(e->gbutton.which);
        static int combo;                                      // (both downs of one press see both held: once)
        int both = p && SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_START) && SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_BACK);
        if (both != combo && e->type != SDL_EVENT_GAMEPAD_AXIS_MOTION) {
            combo = both;
            if (both) { set_open(!g_open); return 1; }
        }
        if (g_open && e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN &&
            (e->gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER || e->gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) {
            InterlockedAdd(&g_tab_step, e->gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER ? 1 : -1);
            return 1;
        }
        int down = 0;
        ImGuiKey k = g_open ? pad_key(e, &down) : ImGuiKey_None;
        if (k == ImGuiKey_None) return 0;
        EnterCriticalSection(&g_cs);
        if (k == ImGuiKey_Escape && down && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) set_open(0);
        else ImGui::GetIO().AddKeyEvent(k, down);
        LeaveCriticalSection(&g_cs);
        return 1;
    }
    if (g_open && e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat && (e->key.key == SDLK_Q || e->key.key == SDLK_E)) {
        InterlockedAdd(&g_tab_step, e->key.key == SDLK_E ? 1 : -1);
        return 1;
    }
    if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat && e->key.key == SDLK_F7) {
        overlay_cycle();
        return 1;
    }
    if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat &&
        (e->key.key == SDLK_F1 || (e->key.key == SDLK_ESCAPE && g_open))) {
        set_open(!g_open);
        return 1;
    }
    int input = (e->type >= SDL_EVENT_KEY_DOWN && e->type < SDL_EVENT_JOYSTICK_AXIS_MOTION) ||  // keys, text, mouse
                e->type == SDL_EVENT_WINDOW_FOCUS_GAINED || e->type == SDL_EVENT_WINDOW_FOCUS_LOST ||
                e->type == SDL_EVENT_WINDOW_MOUSE_ENTER || e->type == SDL_EVENT_WINDOW_MOUSE_LEAVE;
    int keys_mouse = e->type >= SDL_EVENT_KEY_DOWN && e->type < SDL_EVENT_JOYSTICK_AXIS_MOTION;
    if (!input || (keys_mouse && !g_open)) return 0;           // (closed: no frames take them, so don't queue them)
    EnterCriticalSection(&g_cs);
    ImGui_ImplSDL3_ProcessEvent(e);                            // (focus and mouse-enter too, so its state stays right)
    LeaveCriticalSection(&g_cs);
    return keys_mouse;
}

static PFN_vkVoidFunction load(const char *name, void *inst) {
    return ((PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr())((VkInstance)inst, name);
}

static int vk_setup(const GfxTarget *t) {
    const GfxVk *v = gfx_vk();
    if (!v || !ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_3, load, v->inst)) return 0;
    static VkFormat fmt;
    fmt = t->format;
    ImGui_ImplVulkan_InitInfo ii = {};
    ii.ApiVersion = VK_API_VERSION_1_3;
    ii.Instance = v->inst;
    ii.PhysicalDevice = v->phys;
    ii.Device = v->dev;
    ii.QueueFamily = v->qfam;
    ii.Queue = v->queue;
    ii.DescriptorPoolSize = 16;
    ii.MinImageCount = 2;
    ii.ImageCount = 8;                                         // vertex buffers per frame: more than frames in flight
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.UseDynamicRendering = true;
    ii.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &fmt;
    return ImGui_ImplVulkan_Init(&ii);
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL,
                         0, NULL, 1, &b);
}

extern "C" VkImageLayout ui_draw(VkCommandBuffer cb, const GfxTarget *t) {
    bool open = g_open;
    float at = g_anim_at ? (SDL_GetTicksNS() - g_anim_at) / 1e9f : 1e9f;
    bool menu = open || at < SHUT_ALL_S;                       // (closed, but still playing its close)
    if ((!menu && !overlay_mode()) || g_vk_failed || !t->view) return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    EnterCriticalSection(&g_cs);
    if (!g_vk_ok && !(g_vk_ok = vk_setup(t))) {
        g_vk_failed = 1;
        rt_log("[menu] ImGui's Vulkan backend did not start: no menu\n");
        LeaveCriticalSection(&g_cs);
        return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    }
    float ks = t->width / 1280.f < t->height / 720.f ? t->width / 1280.f : t->height / 720.f;
    ImGui::GetIO().FontGlobalScale = ks / 2;                   // (the fonts are made at twice 1280x720's sizes)
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    overlay_draw();
    g_fx.on = false;
    if (menu) draw_menu(open, at);
    ImGui::Render();
    apply_anim();
    barrier(cb, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = t->view;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea.extent = {t->width, t->height};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    vkCmdBeginRendering(cb, &ri);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cb);
    vkCmdEndRendering(cb);
    LeaveCriticalSection(&g_cs);
    return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}
