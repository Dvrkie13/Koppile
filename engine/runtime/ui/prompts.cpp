// Copyright (c) 2026 Koppile contributors (MIT).
// Button prompts ([Controls] button_prompts = xbox / ps / nintendo / keyboard, read at start): the game draws its
// button glyphs from two picture fonts (romfs system/font.szs picture_font.bffnt and picture_font_S.bffnt, one BC3
// sheet each, the same in every language). texpack.c hands us a sheet's decoded texels the first time the game draws
// with it; we clear the cells of the buttons and paint our own glyphs there (shapes and the menu's Fredoka letters,
// nothing from any console maker's art). D-pad, the "which face button" diamonds, sticks on pads, HOME, SL / SR stay
// the game's: they mean the same on every pad.
// Sheet facts (TGLP): cells of (w+1) x (h+1) from the top left of the upright sheet, which is stored upside down: in
// memory the grid ends at the last row and starts h - rows * (ch + 1) + 1 down. Cell numbers here count memory rows
// from that start (picked by looking at the sheets), not the font's glyph indices.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"

extern "C" {
void rt_log(const char *fmt, ...);
int ini_get(const char *key, char *out, size_t n);
void input_prompt_name(int pad, int t, char *out, size_t n);
}
const unsigned char *ui_font_head_ttf(void);   // menu.cpp

enum { ST_NINTENDO, ST_XBOX, ST_PS, ST_KEYS };
static int g_style = -1;
extern "C" int prompts_style(void) {
    if (g_style < 0) {
        char v[32] = "";
        ini_get("button_prompts", v, sizeof v);
        g_style = !_stricmp(v, "xbox") ? ST_XBOX : !_stricmp(v, "ps") ? ST_PS : !_stricmp(v, "keyboard") ? ST_KEYS : ST_NINTENDO;
    }
    return g_style;
}

// Switch buttons (hid order, as input.c's targets) and their cells in each font
enum { B_A, B_B, B_X, B_Y, B_LS, B_RS, B_L, B_R, B_ZL, B_ZR, B_PLUS, B_MINUS };
struct Cell { int button, s, big; };   // cell number in picture_font_S / picture_font
static const Cell CELLS[] = {{B_A, 98, 108}, {B_A, 102, 116}, {B_B, 99, 99}, {B_X, 100, 100}, {B_Y, 101, 101},
    {B_L, 92, 104}, {B_R, 93, 105}, {B_ZL, 90, 102}, {B_ZR, 91, 103}, {B_PLUS, 95, 107}, {B_MINUS, 84, 90},
    {B_LS, 80, 98}, {B_RS, 94, 106}};

// ---- drawing into an upright RGBA cell: shapes as signed distances (antialiased over one pixel)
struct Canvas { uint8_t *px; int w, h; };
static void over(Canvas &c, int x, int y, uint32_t rgb, float a) {
    if (a <= 0 || x < 0 || y < 0 || x >= c.w || y >= c.h) return;
    if (a > 1) a = 1;
    uint8_t *p = c.px + ((size_t)y * c.w + x) * 4;
    float da = p[3] / 255.f, oa = a + da * (1 - a);
    for (int k = 0; k < 3; k++) {
        float s = (rgb >> (16 - 8 * k) & 255) / 255.f, d = p[k] / 255.f;
        p[k] = (uint8_t)(oa > 0 ? (s * a + d * da * (1 - a)) / oa * 255 + .5f : 255);
    }
    p[3] = (uint8_t)(oa * 255 + .5f);
}
template <class F> static void fill(Canvas &c, uint32_t rgb, F sd) {   // sd(x, y) < 0 inside
    for (int y = 0; y < c.h; y++)
        for (int x = 0; x < c.w; x++) over(c, x, y, rgb, .5f - sd(x + .5f, y + .5f));
}
static float rrect(float x, float y, float cx, float cy, float hw, float hh, float r) {
    float qx = fabsf(x - cx) - hw + r, qy = fabsf(y - cy) - hh + r;
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0) - r;
}
static float seg(float x, float y, float ax, float ay, float bx, float by, float hw) {
    float px = x - ax, py = y - ay, dx = bx - ax, dy = by - ay, t = (px * dx + py * dy) / (dx * dx + dy * dy);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return hypotf(px - dx * t, py - dy * t) - hw;
}
static stbtt_fontinfo g_font;
static int g_font_ok = -1;
// text centred at (cx, cy), at most mw wide and px tall
static void text(Canvas &c, const char *s, float cx, float cy, float px, float mw, uint32_t rgb) {
    if (g_font_ok < 0) g_font_ok = stbtt_InitFont(&g_font, ui_font_head_ttf(), 0) != 0;
    if (!g_font_ok || !*s) return;
    float sc = stbtt_ScaleForPixelHeight(&g_font, px), w = 0;
    for (const char *p = s; *p; p++) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&g_font, *p, &adv, &lsb);
        w += adv * sc;
    }
    if (w > mw) sc *= mw / w, px *= mw / w, w = mw;
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&g_font, &asc, &desc, &gap);
    float x = cx - w / 2, base = cy + (asc + desc) * sc / 2;   // (the cap height is about asc + desc here: centred)
    for (const char *p = s; *p; p++) {
        int adv, lsb, gw, gh, ox, oy;
        stbtt_GetCodepointHMetrics(&g_font, *p, &adv, &lsb);
        unsigned char *g = stbtt_GetCodepointBitmapSubpixel(&g_font, sc, sc, x - floorf(x), 0, *p, &gw, &gh, &ox, &oy);
        for (int j = 0; j < gh; j++)
            for (int i = 0; i < gw; i++) over(c, (int)floorf(x) + ox + i, (int)floorf(base) + oy + j, rgb, g[j * gw + i] / 255.f);
        stbtt_FreeBitmap(g, NULL);
        x += adv * sc;
    }
}

// ---- one glyph in a box (x0, y0, x1, y1) of the cell
static const uint32_t INK = 0x20242c, PAPER = 0xf4f6f8;
static void face_disc(Canvas &c, float cx, float cy, float r, uint32_t rim) {
    fill(c, rim, [&](float x, float y) { return hypotf(x - cx, y - cy) - r; });
    fill(c, INK, [&](float x, float y) { return hypotf(x - cx, y - cy) - r * .82f; });
}
static void shoulder(Canvas &c, float cx, float cy, float hw, float hh, const char *s, int trigger) {
    float r = trigger ? hh * .9f : hh * .45f;
    fill(c, PAPER, [&](float x, float y) { return rrect(x, y, cx, cy, hw, hh, r); });
    fill(c, INK, [&](float x, float y) { return rrect(x, y, cx, cy, hw - hh * .16f, hh * .84f, r * .84f); });
    text(c, s, cx, cy, hh * 1.25f, hw * 1.6f, PAPER);
}
static void bars(Canvas &c, float cx, float cy, float r) {   // three lines: Menu / Options
    for (int i = -1; i <= 1; i++)
        fill(c, PAPER, [&](float x, float y) { return seg(x, y, cx - r * .45f, cy + i * r * .32f, cx + r * .45f, cy + i * r * .32f, r * .09f); });
}
// a pad button (input.c's pad_names) in the style
static void pad_glyph(Canvas &c, const char *phys, float cx, float cy, float r, float hw, float hh) {
    struct F { const char *n, *xb, *ps; uint32_t xc, pc; };
    static const F FACE[] = {{"South", "A", "x", 0x5cb85c, 0x7fa8e8}, {"East", "B", "o", 0xe0524a, 0xe8707a},
                             {"West", "X", "s", 0x3d8fe0, 0xd884c8}, {"North", "Y", "t", 0xf0c419, 0x4fc4a0}};
    for (const F &f : FACE)
        if (!strcmp(phys, f.n)) {
            face_disc(c, cx, cy, r, g_style == ST_XBOX ? f.xc : PAPER);
            if (g_style == ST_XBOX) { text(c, f.xb, cx, cy, r * 1.15f, r * 1.3f, f.xc); return; }
            float k = r * .42f, t = r * .1f;
            uint32_t col = f.pc;
            if (*f.ps == 'x') fill(c, col, [&](float x, float y) { return fminf(seg(x, y, cx - k, cy - k, cx + k, cy + k, t), seg(x, y, cx - k, cy + k, cx + k, cy - k, t)); });
            else if (*f.ps == 'o') fill(c, col, [&](float x, float y) { return fabsf(hypotf(x - cx, y - cy) - k) - t; });
            else if (*f.ps == 's') fill(c, col, [&](float x, float y) { return fabsf(rrect(x, y, cx, cy, k * .85f, k * .85f, t)) - t; });
            else fill(c, col, [&](float x, float y) {
                float ax = cx, ay = cy - k, bx = cx + k, by = cy + k * .7f, qx = cx - k;
                return fminf(fminf(seg(x, y, ax, ay, bx, by, t), seg(x, y, bx, by, qx, by, t)), seg(x, y, qx, by, ax, ay, t));
            });
            return;
        }
    static const char *const SH[][3] = {{"LB", "LB", "L1"}, {"RB", "RB", "R1"}, {"LT", "LT", "L2"}, {"RT", "RT", "R2"},
                                        {"LStick", "LS", "L3"}, {"RStick", "RS", "R3"}};
    for (int i = 0; i < 6; i++)
        if (!strcmp(phys, SH[i][0])) {
            if (i >= 4) face_disc(c, cx, cy, r, PAPER), text(c, SH[i][g_style == ST_PS ? 2 : 1], cx, cy, r * .9f, r * 1.4f, PAPER);
            else shoulder(c, cx, cy, hw, hh, SH[i][g_style == ST_PS ? 2 : 1], i >= 2);
            return;
        }
    face_disc(c, cx, cy, r, PAPER);
    if (!strcmp(phys, "Start")) bars(c, cx, cy, r);
    else if (!strcmp(phys, "Back")) {
        if (g_style == ST_XBOX)   // View: two overlapping squares
            for (int i = 0; i < 2; i++) {
                float o = (i ? 1 : -1) * r * .13f;
                fill(c, i ? PAPER : 0x9098a4, [&](float x, float y) { return fabsf(rrect(x, y, cx + o, cy - o, r * .26f, r * .2f, r * .05f)) - r * .05f; });
            }
        else fill(c, PAPER, [&](float x, float y) { return fabsf(rrect(x, y, cx, cy, r * .2f, r * .38f, r * .18f)) - r * .07f; });   // Share / Create
    } else if (!strcmp(phys, "Up") || !strcmp(phys, "Down") || !strcmp(phys, "Left") || !strcmp(phys, "Right"))
        text(c, phys[0] == 'U' ? "Up" : phys[0] == 'D' ? "Dn" : phys[0] == 'L' ? "Lt" : "Rt", cx, cy, r, r * 1.4f, PAPER);
}
// a key cap with the key's name (input.c's names, shortened)
static void key_glyph(Canvas &c, const char *name, float cx, float cy, float hw, float hh) {
    static const char *const SHORT[][2] = {{"MouseLeft", "LMB"}, {"MouseRight", "RMB"}, {"MouseMiddle", "MMB"},
        {"Mouse4", "M4"}, {"Mouse5", "M5"}, {"WheelUp", "WhUp"}, {"WheelDown", "WhDn"}, {"Escape", "Esc"},
        {"Backspace", "Bksp"}, {"Control", "Ctrl"}, {"LControl", "LCtrl"}, {"RControl", "RCtrl"}};
    for (auto &s : SHORT) if (!strcmp(name, s[0])) name = s[1];
    if (!*name) name = "-";
    fill(c, 0x6c7480, [&](float x, float y) { return rrect(x, y, cx, cy + hh * .1f, hw, hh * .95f, hh * .3f); });
    fill(c, PAPER, [&](float x, float y) { return rrect(x, y, cx, cy - hh * .06f, hw * .9f, hh * .78f, hh * .24f); });
    text(c, name, cx, cy - hh * .06f, hh * (strlen(name) > 2 ? 1.f : 1.25f), hw * 1.6f, INK);
}

// ---- a sheet: every button cell cleared and repainted
extern "C" int prompts_paint(int big, uint8_t *rgba, int w, int h) {
    if (prompts_style() == ST_NINTENDO) return 0;
    int cols = big ? 9 : 6, rows = big ? 13 : 18, cw = big ? 111 : 82, ch = big ? 76 : 55, n = 0, top = h - rows * (ch + 1) + 1;
    uint8_t *cell = (uint8_t *)malloc((size_t)cw * ch * 4);
    if (!cell) return 0;
    for (const Cell &e : CELLS) {
        int i = big ? e.big : e.s, x0 = i % cols * (cw + 1), y0 = top + i / cols * (ch + 1);
        if (x0 + cw > w || y0 + ch > h) continue;
        // the game's glyph's box (alpha), upright; ours fills the same box
        int bx0 = cw, by0 = ch, bx1 = -1, by1 = -1;
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++)
                if (rgba[((size_t)(y0 + ch - 1 - y) * w + x0 + x) * 4 + 3] > 64) {
                    if (x < bx0) bx0 = x;
                    if (x > bx1) bx1 = x;
                    if (y < by0) by0 = y;
                    if (y > by1) by1 = y;
                }
        if (bx1 < 0) continue;
        Canvas c = {cell, cw, ch};
        for (int k = 0; k < cw * ch; k++) memcpy(cell + k * 4, "\xff\xff\xff\x00", 4);
        float cx = (bx0 + bx1 + 1) / 2.f, cy = (by0 + by1 + 1) / 2.f, hw = (bx1 - bx0 + 1) / 2.f, hh = (by1 - by0 + 1) / 2.f;
        float r = fminf(hw, hh);
        char name[32];
        if (g_style == ST_KEYS) {
            if (e.button == B_LS || e.button == B_RS) {   // the stick's four directions' keys: "WASD" when they're letters
                int t0 = e.button == B_LS ? 16 : 20;
                static const int ORDER[4] = {0, 2, 1, 3};    // (targets Up, Down, Left, Right: shown W A S D)
                char all[8] = "";
                for (int k = 0; k < 4; k++) {
                    input_prompt_name(0, t0 + ORDER[k], name, sizeof name);
                    if (strlen(name) != 1) { all[0] = 0; break; }
                    strcat(all, name);
                }
                key_glyph(c, all[0] ? all : e.button == B_LS ? "Move" : "Cam", cx, cy, fmaxf(hw, r * 1.3f), r * .8f);
            } else {
                input_prompt_name(0, e.button, name, sizeof name);
                key_glyph(c, name, cx, cy, hw, hh * .9f);
            }
        } else {
            if (e.button == B_LS || e.button == B_RS) continue;   // (sticks: the game's)
            input_prompt_name(1, e.button, name, sizeof name);
            if (!name[0]) continue;
            pad_glyph(c, name, cx, cy, r, hw, hh * .85f);
        }
        for (int y = 0; y < ch; y++) memcpy(rgba + ((size_t)(y0 + ch - 1 - y) * w + x0) * 4, cell + (size_t)y * cw * 4, (size_t)cw * 4);
        n++;
    }
    free(cell);
    rt_log("[prompts] %s sheet: %d button glyphs painted (%s)\n", big ? "large" : "small", n,
           g_style == ST_XBOX ? "xbox" : g_style == ST_PS ? "ps" : "keyboard");
    return n;
}
