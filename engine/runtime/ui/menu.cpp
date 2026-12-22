// Copyright (c) 2026 Koppile contributors (MIT).
// The F1 settings menu, drawn with Dear ImGui (Omar Cornut, MIT; engine/third_party/imgui, from LAS Recomp) over the
// game's frame, to docs/settings/settings.html (v2). F1 (or Escape while open) opens and closes it. Settings are
// Koppile.ini keys, the names the old build writes; a change is applied at once (input_setting and friends) and
// written to the file (ini_set; a key the file doesn't have yet gets a comment line).
// Threads: SDL events arrive on the window thread (ui_event), frames are built and recorded on the renderer's thread
// (ui_draw); one lock keeps ImGui's state to one thread at a time.
// Every row of the design is listed; a row whose feature the engine doesn't have yet is greyed with "Coming soon" and
// can't be changed (docs/ENGINE_PROGRESS.md lists them and what each needs).
// Gamepads: Start+Back opens and closes it (as in the old build); the d-pad or left stick moves (up to the tabs, then left /
// right to change tab), A changes, B closes.
// They reach ImGui as its keyboard-navigation keys (ImGui's own pad support would open the pads on the renderer's
// thread). The game is paused while it is open (exec.c).
#include <windows.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <filesystem>
#include <initializer_list>
#include <SDL3/SDL_vulkan.h>
#include "menu.h"
#include "overlay.h"
#include "imgui.h"
#include "imgui_internal.h"   // SetFocusID, the nav cursor's state
#include "backends/imgui_impl_sdl3.h"
#include "backends/imgui_impl_vulkan.h"
// shortcut: the old build's font header (Fredoka 600 + Nunito 800, SIL OFL 1.1, made by tools/make_menu_fonts.py),
// used where it is; move it into engine/ when the old tree goes
#include "../../../recompiler/switchrecomp/runtime/menu_fonts_koppile.h"

extern "C" {
int las_imgui_dyn_vertex = 0;   // LAS Recomp's backend patches stay off: upstream ImGui behaviour
void rt_log(const char *fmt, ...);
void ach_casual(const char *why);
int ini_get(const char *key, char *out, size_t n);
int ini_set(const char *section, const char *key, const char *value);
void render_screenshot(void);
int ini_set_note(const char *section, const char *key, const char *value, const char *note);
void input_setting(const char *key, const char *value);
void gameopts_setting(const char *key, const char *value);   // gameopts.c: Cheats / Silly / depth of field
int gameopts_unlock(void);                                   // gameopts.c: Unlock all (bit 0 missions, bit 1 areas)
int gfx_pad(int n, uint64_t *buttons, int16_t axes[4]);
int gfx_fullscreen(void);
const char *gfx_monitors(void);
void gfx_display_changed(int fullscreen);
void gfx_vsync_changed(void);
void render_display_changed(void);
extern const char *g_sandbox_dir, *g_user_save_dir;   // fs.c: where the game's saves are
int input_remap_count(int pad);                          // input.c: the Remap buttons pages
const char *input_remap_name(int t);
void input_remap_text(int pad, int t, char *out, size_t n);
const char *input_remap_key_down(void);
void input_remap_key(int t, const char *name);
void input_remap_pad(int t, const char *phys);
void input_remap_reset(int pad);
}

// Remap buttons: the page shown in the Controls tab (-1 none, 0 keyboard, 1 controller), the target waiting for a
// press (-1 none) and when it started (a press is taken for 6 s; Escape cancels)
static volatile int g_remap = -1, g_cap = -1, g_refocus;   // (g_refocus: back from a remap page, focus its row)
static volatile double g_cap_at, g_reset_at, g_unlock_at;
static void unlock_all(void);   // the Cheats tab's Unlock all (below, with the save folder helpers)

static CRITICAL_SECTION g_cs;
static volatile LONG g_open;
static int g_ctx, g_vk_ok, g_vk_failed;
static ImFont *g_head;
ImFont *ui_font_head(void) { return g_head; }

// ImGui sizes a font by its ascent to descent; CSS by its em: the ratio, from the font's head and hhea tables
// the heading font (Fredoka, OFL), for the button prompts' glyphs (prompts.cpp)
const unsigned char *ui_font_head_ttf(void) { return menu_font_head; }
float ui_em_ratio(const unsigned char *t) {
    auto u16 = [&](const unsigned char *p) { return (unsigned)(p[0] << 8 | p[1]); };
    auto u32 = [&](const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; };
    unsigned upm = 0;
    int asc = 0, desc = 0;
    for (unsigned i = 0, n = u16(t + 4); i < n; i++) {
        const unsigned char *e = t + 12 + 16 * i, *d = t + u32(e + 8);
        if (!memcmp(e, "head", 4)) upm = u16(d + 18);
        if (!memcmp(e, "hhea", 4)) asc = (short)u16(d + 4), desc = (short)u16(d + 6);
    }
    return upm && asc > desc ? (float)(asc - desc) / upm : 1;
}
static float g_em_body = 1, g_em_head = 1, g_baked = -1, g_baked_o = -1;   // (the window / overlay scale the fonts were last made for)
// The fonts made at the sizes the menu draws at this window scale (the largest of each, so they are only ever drawn
// smaller: crisp at any window size). Body (Nunito): up to 15 px, Fredoka: up to 24 px; the overlay's, each at its size.
static void bake_fonts(float ks, float ko) {
    ImGuiIO &io = ImGui::GetIO();
    io.Fonts->Clear();
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;                           // (static arrays)
    io.Fonts->AddFontFromMemoryTTF((void *)menu_font_body, sizeof menu_font_body, fmaxf(15 * g_em_body * ks, 8), &fc);
    g_head = io.Fonts->AddFontFromMemoryTTF((void *)menu_font_head, sizeof menu_font_head, fmaxf(24 * g_em_head * ks, 8), &fc);
    overlay_fonts(ko);
    g_baked = ks, g_baked_o = ko;
}

// ---- rows (settings.html's lists): a toggle (0/1), a choice between values, a slider of whole steps stored as
// step / scale, a drop-down; a group heading, the Cheats warning, a row of buttons, the suit colour caps
enum { TOG, SEG, SLD, SEL, HEAD, WARN, BTN, CAPS };
enum { SOON = 1 };   // the feature isn't in the engine yet: greyed, "Coming soon", can't be changed
struct Row {
    int type;
    const char *label, *section, *key, *def;
    const char *opts, *vals;   // SEG/SEL/BTN: labels and stored values, '|' separated (SEL with no vals: 0, 1, 2...)
    int lo, hi;                // SLD: steps
    double scale;              // SLD: stored = step / scale ("%.2f" unless scale is 1)
    const char *unit;          // SLD: shown after the number ("%")
    int flags;
    unsigned off;              // SEG: options not available yet (bit i = option i)
    const char *note;          // Koppile.ini comment, written with a key the file doesn't have yet
};
static Row mk(int type, const char *label, const char *section, const char *key, const char *def, const char *note) {
    Row r = {};
    r.type = type, r.label = label, r.section = section, r.key = key, r.def = def, r.note = note;
    return r;
}
static Row Head(const char *label) { return mk(HEAD, label, NULL, NULL, NULL, NULL); }
static Row Tog(const char *label, const char *sec, const char *key, const char *def, const char *note = NULL) {
    return mk(TOG, label, sec, key, def, note);
}
static Row Seg(const char *label, const char *sec, const char *key, const char *def, const char *opts, const char *vals,
               const char *note = NULL) {
    Row r = mk(SEG, label, sec, key, def, note);
    r.opts = opts, r.vals = vals;
    return r;
}
static Row Sel(const char *label, const char *sec, const char *key, const char *def, const char *opts, const char *vals,
               const char *note = NULL) {
    Row r = Seg(label, sec, key, def, opts, vals, note);
    r.type = SEL;
    return r;
}
static Row Sld(const char *label, const char *sec, const char *key, const char *def, int lo, int hi, double scale,
               const char *unit, const char *note = NULL) {
    Row r = mk(SLD, label, sec, key, def, note);
    r.lo = lo, r.hi = hi, r.scale = scale, r.unit = unit;
    return r;
}
static Row Btn(const char *label, const char *opts) { Row r = mk(BTN, label, NULL, NULL, NULL, NULL); r.opts = opts; return r; }
static Row Warn(const char *label, const char *action) { Row r = mk(WARN, label, NULL, NULL, NULL, NULL); r.opts = action; return r; }
static Row Soon(Row r) { r.flags |= SOON; return r; }
static Row Off(Row r, unsigned mask) { r.off = mask; return r; }

// The existing rows keep their keys, sections, values and defaults (the old build's). New keys go in the section of
// their tab. Shown values of a Coming soon row are what the engine does today.
static const Row DISPLAY_ROWS[] = {
    Head("Window"),
    Seg("Window mode", "Display", "fullscreen", "0", "Windowed|Borderless|Fullscreen", "0|1|2",
        "0 windowed, 1 borderless fullscreen, 2 fullscreen (the display switched to the window size)"),
    Sel("Window size", "Display", "window_size", "1280x720",
        "Native (match monitor)|1280 x 720|1600 x 900|1920 x 1080|2560 x 1440|3840 x 2160",
        "native|1280x720|1600x900|1920x1080|2560x1440|3840x2160"),
    Sel("Monitor", "Display", "monitor", "0", NULL, NULL),   // (options from gfx_monitors)
    Seg("Aspect ratio", "Display", "aspect", "16:9", "16:9|Stretch|Ultrawide", "16:9|stretch|ultrawide",
        "16:9 = the game's own shape with black bars, stretch = fills the window, ultrawide = a window wider than 16:9 "
        "shows more at the sides (the HUD stays in the middle)"),
    Sld("Brightness", "Display", "brightness", "50", 0, 100, 1, NULL, "0 to 100, 50 = as the game made it"),
    Head("Frame rate"),
    // read once at start (interp.c, patch.c): the tab's note says so
    Seg("Motion smoothing", "Motion smoothing", "frame_mode", "off", "Off|On|Legacy", "off|interp|legacy60"),
    Sel("Legacy frame rate", "Performance", "fps_mode", "60", "60|120", "60|120"),
    Tog("VSync", "Display", "vsync", "1",
        "1 = images wait for the display's refresh (no tearing); 0 = the newest image at the next refresh"),
    Head("Performance overlay"),
    Seg("Performance overlay", "Performance overlay", "show_fps", "0", "Off|Compact|Detailed", "0|1|2"),
    Sel("Overlay corner", "Performance overlay", "overlay_corner", "1", "Top left|Top right|Bottom left|Bottom right", NULL),
    Sld("Overlay size", "Performance overlay", "overlay_size", "100", 75, 150, 1, "%"),
    Sld("Overlay opacity", "Performance overlay", "overlay_opacity", "90", 40, 100, 1, "%"),
    Tog("Include overlay in screenshots", "Display", "overlay_in_shots", "0",
        "1 = F3 screenshots include the F7 overlay (never the F1 menu)"),
};
static const Row GRAPHICS_ROWS[] = {
    Head("Resolution"),
    Seg("Render scale", "Graphics", "render_scale", "1", "1x|1.5x|2x|3x|4x|Window", "1|1.5|2|3|4|window",
        "the 3D and HUD drawn this many times larger, then fitted to the window; window = the window's height / 720"),
    // (SMAA / MSAA not offered: no such pass yet, and the game's own render targets aren't multisampled)
    Sel("Anti-aliasing", "Graphics", "aa", "off", "Off|FXAA", "off|fxaa", "off, or fxaa: edges smoothed in the finished image"),
    Sel("Upscaling", "Graphics", "upscale", "bilinear", "Bilinear|Bicubic|FSR 1", "bilinear|bicubic|fsr1",
        "how the game's image is enlarged to the window when it is drawn smaller (render scale below the window): bilinear "
        "(as before), bicubic (sharper), fsr1 (AMD FidelityFX Super Resolution 1: edge-aware, then sharpened)"),
    Sel("Texture filtering", "Graphics", "tex_filter", "default",
             "Default|Anisotropic 2x|Anisotropic 4x|Anisotropic 8x|Anisotropic 16x", "default|af2|af4|af8|af16"),
    Head("Quality"),
    // (numbers: the classic build reads this key with atoi, 0 = no shadow maps, so "high" would turn its shadows off)
    Seg("Shadow quality", "Graphics", "shadows", "1", "Default|High", "1|2",
        "1 = default, 2 = the sun's shadow map drawn at twice the size (the classic build: 0 = no shadow maps)"),
    Soon(Seg("Draw distance", "Graphics", "draw_distance", "default", "Default|Extended", "default|extended")),
    Tog("Depth of field", "Picture", "depth_of_field", "1"),
    Tog("Bloom", "Graphics", "bloom", "1", "0 = no glow around bright light (the game's bloom pass is skipped)"),
    Head("Advanced"),
    Sel("Graphics backend", "Graphics", "backend", "vulkan", "Vulkan", "vulkan", "the engine draws with Vulkan (the only one)"),
    Tog("Texture packs", "Graphics", "texture_packs", "0",
        "1 = textures from texture_packs\\ next to the game replace the game's (docs/TEXTURE_PACKS.md)"),
};
static const Row GAMEPLAY_ROWS[] = {
    Head("Text and language"),
    Seg("Text speed", "Gameplay", "text_speed", "normal", "Slow|Normal|Fast", "slow|normal|fast",
        "how fast the message window's letters appear: Slow half, Fast twice the game's"),
    Tog("Subtitles", "Gameplay", "subtitles", "1", "0 = no text under cutscenes and movies (their lines and captions)"),
    Sel("Language", "Gameplay", "language", "1",
        "English|Fran\xC3\xA7" "ais|Espa\xC3\xB1" "ol|Deutsch|Italiano|Nederlands|Japanese", "1|2|5|3|4|8|0",
        "the game's language, an index in the console's list (1 English); read at start"),
    Tog("Skip seen cutscenes", "Gameplay", "skip_cutscenes", "0",
        "1 = cutscenes already played with Koppile skip themselves (koppile_seen_cutscenes.txt next to Koppile.ini)"),
    Head("On screen"),
    Tog("Show timer", "Gameplay", "show_timer", "1"),
    Tog("Show radar", "Gameplay", "show_radar", "1"),
    Tog("Show squad count", "Gameplay", "show_squad", "1"),
    Head("Game"),
    Tog("Pause when window loses focus", "Gameplay", "pause_unfocused", "1",
        "1 = the game waits while its window isn't the active one"),
    Sld("Pikmin limit", "Gameplay", "pikmin_limit", "100", 100, 200, 1, NULL,
        "100 to 200 Pikmin out at once (the Onion menu lets more out); takes effect when an area loads"),
};
static const Row CONTROL_ROWS[] = {
    Head("Gamepad"),
    Seg("Control scheme", "Gamepad", "control_scheme", "keyboard", "Controller|Keyboard + mouse", "controller|keyboard"),
    Seg("Player 1 device", "Gamepad", "player1_device", "gamepad", "Keyboard + mouse|Gamepad 1", "keyboard|gamepad"),
    Btn("Remap buttons", "Controller...|Keyboard...|Reset to defaults"),
    Sel("Button prompts", "Controls", "button_prompts", "nintendo", "Xbox|PlayStation|Nintendo|Keyboard", "xbox|ps|nintendo|keyboard",
        "the game's button icons: xbox, ps, nintendo (the game's own) or keyboard (the keys from [Keys])"),
    Head("Mouse aim"),
    Seg("Mouse aim", "Mouse aim", "mouse_aim", "gyro", "Gyro|Right stick|Off", "gyro|stick|off"),
    Sld("Mouse aim sensitivity", "Mouse aim", "mouse_aim_sensitivity", "1.00", 1, 20, 10, NULL),
    Tog("Invert mouse aim Y", "Mouse aim", "mouse_aim_invert_y", "0"),
    Head("Camera"),
    Sld("Camera sensitivity X", "Gamepad", "camera_sensitivity_x", "10", 1, 20, 1, NULL),
    Sld("Camera sensitivity Y", "Gamepad", "camera_sensitivity_y", "10", 1, 20, 1, NULL),
    Tog("Invert camera X", "Gamepad", "camera_invert_x", "0"),
    Tog("Invert camera Y", "Gamepad", "camera_invert_y", "0"),
    Head("Sticks and vibration"),
    Sld("Left stick dead zone", "Gamepad", "gamepad_deadzone", "0.15", 0, 40, 100, "%"),
    Sld("Right stick dead zone", "Gamepad", "deadzone_right", "0.15", 0, 40, 100, "%"),
    Tog("Vibration", "Gamepad", "vibration", "1"),
    Sld("Vibration strength", "Gamepad", "vibration_strength", "70", 0, 100, 1, "%"),
};
static const Row CHEAT_ROWS[] = {
    Warn("Cheats can affect your save. Back up first.", "Open save manager"),
    Head("Time and movement"),
    Seg("Day length", "Cheats", "day_length", "1", "Normal|1.5x|2x|3x|Endless", "1|1.5|2|3|endless"),
    Seg("Walk speed", "Cheats", "walk_speed", "1", "1x|1.25x|1.5x|2x", "1|1.25|1.5|2"),
    Head("Pikmin"),
    Tog("Immortal Pikmin", "Cheats", "immortal_pikmin", "0"),
    Soon(Tog("Faster plucking", "Cheats", "fast_pluck", "0")),
    Tog("Faster carrying", "Cheats", "fast_carry", "0"),
    Head("Captains and items"),
    Tog("Infinite juice", "Cheats", "infinite_juice", "0"),
    Tog("Infinite sprays", "Cheats", "infinite_sprays", "0"),
    Tog("Captains can't be knocked out", "Cheats", "captains_safe", "0"),
    Head("Progress"),
    Btn("Unlock all areas / missions", "Unlock for this file..."),
};
static const Row SILLY_ROWS[] = {
    Head("Sizes"),
    Seg("Pikmin size", "Silly", "pikmin_size", "normal", "Tiny|Small|Normal|Big|Huge", "tiny|small|normal|big|huge"),
    Seg("Captain size", "Silly", "captain_size", "normal", "Tiny|Small|Normal|Big", "tiny|small|normal|big"),
    Seg("Enemy size", "Silly", "enemy_size", "normal", "Normal|Big|HUGE", "normal|big|huge"),
    Head("Colors"),
    mk(CAPS, "Captain suit colors", NULL, NULL, NULL, NULL),
    Tog("Pikmin color shuffle", "Silly", "color_shuffle", "0",
        "1 = red Pikmin look yellow, yellow look blue, blue look red (looks only; read at start)"),
    Tog("Rainbow leaves", "Silly", "rainbow_leaves", "0", "1 = Pikmin leaves in rainbow colours (read at start)"),
    Head("Just for fun"),
    Tog("Giant fruit", "Silly", "giant_fruit", "0", "1 = fruit drawn twice the size"),
    Tog("Big head mode", "Silly", "big_heads", "0", "1 = the captains' heads drawn twice the size"),
    Tog("Squeaky voices", "Silly", "squeaky", "0", "1 = Pikmin and captains speak higher (their voice sounds only)"),
    Tog("Low gravity throws", "Silly", "low_gravity", "0"),
};

// Display rows: "fullscreen" shows the window's real mode (F11 changes it without saving), "window_size" stands for
// window_native + window_width + window_height ("native" or "WxH")
static void get(const Row &r, char *v, size_t n) {
    if (r.flags & SOON) { snprintf(v, n, "%s", r.def ? r.def : ""); return; }
    if (!strcmp(r.key, "fullscreen")) { snprintf(v, n, "%d", gfx_fullscreen()); return; }
    if (!strcmp(r.key, "window_size")) {
        char w[16] = "1280", h[16] = "720", nat[16] = "0";
        ini_get("window_width", w, sizeof w), ini_get("window_height", h, sizeof h), ini_get("window_native", nat, sizeof nat);
        if (atoi(nat)) snprintf(v, n, "native");
        else snprintf(v, n, "%dx%d", atoi(w), atoi(h));
        return;
    }
    if (!ini_get(r.key, v, n)) snprintf(v, n, "%s", r.def);
    if (!strcmp(r.key, "shadows") && !_stricmp(v, "high")) snprintf(v, n, "2");   // (written by earlier engine builds)
}
static void put(const Row &r, const char *v) {
    int w, h;
    const char *k = r.key;
    if (!strcmp(k, "window_size")) {
        int sized = sscanf(v, "%dx%d", &w, &h) == 2;
        ini_set("Picture", "window_native", sized ? "0" : "1");
        char b[16];
        if (sized) {
            snprintf(b, sizeof b, "%d", w), ini_set(r.section, "window_width", b);
            snprintf(b, sizeof b, "%d", h), ini_set(r.section, "window_height", b);
        }
    } else ini_set_note(r.section, k, v, r.note);
    if (!strcmp(r.section, "Cheats") && strcmp(v, r.def)) ach_casual("cheats");   // unlocks stop counting as Ranked
    if (!strcmp(k, "fullscreen") || !strcmp(k, "window_size") || !strcmp(k, "monitor")) gfx_display_changed(-1);
    else if (!strcmp(k, "vsync")) gfx_vsync_changed();
    else if (!strcmp(k, "aspect") || !strcmp(k, "brightness") || !strcmp(k, "aa") || !strcmp(k, "upscale") || !strcmp(k, "render_scale") ||
             !strcmp(k, "shadows") || !strcmp(k, "big_heads")) render_display_changed();
    else input_setting(k, v), gameopts_setting(k, v);
    rt_log("[menu] %s=%s\n", k, v);
}

// the '|'-separated field i of s, into out
static void field(const char *s, int i, char *out, size_t n) {
    for (; i > 0 && s; i--) s = strchr(s, '|') ? strchr(s, '|') + 1 : NULL;
    size_t len = s ? strcspn(s, "|") : 0;
    if (len >= n) len = n - 1;
    memcpy(out, s ? s : "", len);
    out[len] = 0;
}

// ---- the look: docs/settings/settings.html, its pixels at 1280x720 times k (the largest 16:9 box in the window).
// Everything below is in those logical pixels; S() makes window pixels.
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
static float LY(float sy) { return (sy - g_o.y) / g_k; }       // window pixels -> logical
static ImVec4 V(unsigned c, float a = 1) { return ImVec4(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, a); }
static ImU32 C(unsigned c, float a = 1) { return ImGui::GetColorU32(V(c, a)); }   // (times the style's alpha: greyed rows)
static unsigned mix(unsigned a, unsigned b, float t) {         // t of a, the rest b
    unsigned o = 0;
    for (int sh = 0; sh < 24; sh += 8) o |= (unsigned)(((a >> sh) & 255) * t + ((b >> sh) & 255) * (1 - t) + 0.5f) << sh;
    return o;
}
static ImVec4 lerp4(ImVec4 a, ImVec4 b, float t) { return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t); }
static ImVec4 over(ImVec4 d, ImVec4 s) {                       // s painted over d (straight alpha)
    float a = s.w + d.w * (1 - s.w);
    if (a <= 0) return ImVec4(0, 0, 0, 0);
    float e = d.w * (1 - s.w);
    return ImVec4((s.x * s.w + d.x * e) / a, (s.y * s.w + d.y * e) / a, (s.z * s.w + d.z * e) / a, a);
}
struct Stop { float t; unsigned c; float a; };
static ImVec4 ramp(float t, std::initializer_list<Stop> st) {  // a CSS gradient's colour stops at t
    const Stop *s = st.begin();
    int n = (int)st.size();
    if (t <= s[0].t) return V(s[0].c, s[0].a);
    for (int i = 1; i < n; i++)
        if (t <= s[i].t) return lerp4(V(s[i - 1].c, s[i - 1].a), V(s[i].c, s[i].a), (t - s[i - 1].t) / (s[i].t - s[i - 1].t));
    return V(s[n - 1].c, s[n - 1].a);
}
static ImFont *body(void) { return ImGui::GetIO().Fonts->Fonts[0]; }

// The frame's colours from the accent: settings.html's frameVars(), the same maths (hue of the accent, the default
// blue's saturation / lightness steps; cyan, the default, keeps the original blue; yellow / orange lifted).
static UiFrame F;
static unsigned hsl(float h, float s, float l) {
    s /= 100, l /= 100;
    float a = s * fminf(l, 1 - l);
    unsigned o = 0;
    const float ns[3] = {0, 8, 4};
    for (int i = 0; i < 3; i++) {
        float k = fmodf(ns[i] + h / 30, 12);                   // (JavaScript's %: the sign of the dividend)
        float v = l - a * fmaxf(-1, fminf(fminf(k - 3, 9 - k), 1));
        long c = lroundf(255 * v);
        o = o << 8 | (unsigned)(c < 0 ? 0 : c > 255 ? 255 : c);
    }
    return o;
}
static float hue(unsigned c) {
    float r = ((c >> 16) & 255) / 255.f, g = ((c >> 8) & 255) / 255.f, b = (c & 255) / 255.f;
    float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b)), d = mx - mn;
    if (d == 0) return 0;
    float h = mx == r ? fmodf((g - b) / d, 6) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4;
    return fmodf(h * 60 + 360, 360);
}
UiFrame ui_frame_colours(unsigned ac) {
    UiFrame F;
    float h = hue(ac);
    if (h >= 180 && h <= 200) h += 12;
    bool warm = h >= 30 && h <= 70;
    auto L = [&](float l) { return warm ? l + 8 : l; };
    F.f0 = hsl(h, 85, L(82)), F.f1 = hsl(h, 80, L(68)), F.f2 = hsl(h, 65, L(54)), F.f3 = hsl(h, 62, L(44));
    F.f4 = hsl(h, 65, L(34)), F.f5 = hsl(h, 69, L(23)), F.fc = hsl(h, 62, L(44.5f));
    F.e0 = hsl(h - 19, 100, 92), F.e1 = hsl(h - 19, 66, 66), F.e2 = hsl(h - 19, 64, 43), F.e3 = hsl(h - 19, 74, 29);
    return F;
}
unsigned ui_accent(void) {
    char acc[16];
    if (!g_picking && ini_get("accent", acc, sizeof acc) && acc[0] == '#') g_ac = (unsigned)strtoul(acc + 1, NULL, 16) & 0xFFFFFF;
    return g_ac;
}

// ---- shapes: rounded boxes filled by a colour function, for CSS gradients and box-shadows at any size
struct Box { float x0, y0, x1, y1, r[4]; };                    // r: top left, top right, bottom right, bottom left
static Box B(float x0, float y0, float x1, float y1, float r) { return Box{x0, y0, x1, y1, {r, r, r, r}}; }
static Box grow(Box b, float e) {
    b.x0 -= e, b.y0 -= e, b.x1 += e, b.y1 += e;
    for (float &r : b.r) r = r > 0 ? fmaxf(r + e, 0) : 0;
    return b;
}
static Box move(Box b, float dx, float dy) { b.x0 += dx, b.x1 += dx, b.y0 += dy, b.y1 += dy; return b; }
static float sdf(const Box &b, float x, float y) {             // signed distance to the edge (< 0 inside)
    float cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2, hx = (b.x1 - b.x0) / 2, hy = (b.y1 - b.y0) / 2;
    if (hx <= 0 || hy <= 0) return 1e9f;
    float r = fminf(x < cx ? (y < cy ? b.r[0] : b.r[3]) : (y < cy ? b.r[1] : b.r[2]), fminf(hx, hy));
    float qx = fabsf(x - cx) - hx + r, qy = fabsf(y - cy) - hy + r, ox = fmaxf(qx, 0), oy = fmaxf(qy, 0);
    return fminf(fmaxf(qx, qy), 0) + sqrtf(ox * ox + oy * oy) - r;
}
// how much of a shape covers a point at signed distance s: blurred as a CSS shadow (Gaussian, sigma = blur / 2), or
// a hard edge a window pixel wide
static float cover(float s, float blur) {
    if (blur <= 0) return fminf(fmaxf(0.5f - s * g_k, 0), 1);
    return 0.5f * erfcf(s / (blur * 0.70710678f));
}
// a CSS inset box-shadow's strength at (x, y) in box b: offset, blur, spread
static float inset(const Box &b, float x, float y, float ox, float oy, float blur, float spread = 0) {
    return 1 - cover(sdf(grow(b, -spread), x - ox, y - oy), blur);
}
// The box's outline inset by d (its corners' arcs and long sides cut into points: the same count for any d).
struct Outline { int na[4], ns[4], n; float r[4]; };
static Outline outline_of(const Box &b) {
    Outline o;
    float hx = (b.x1 - b.x0) / 2, hy = (b.y1 - b.y0) / 2, half = fminf(hx, hy);
    o.n = 0;
    for (int i = 0; i < 4; i++) {
        o.r[i] = fminf(fmaxf(b.r[i], 0), half);
        o.na[i] = o.r[i] > 0 ? (int)fminf(fmaxf(o.r[i] * g_k / 2, 3), 40) : 0;
    }
    float len[4] = {2 * hx - o.r[0] - o.r[1], 2 * hy - o.r[1] - o.r[2], 2 * hx - o.r[2] - o.r[3], 2 * hy - o.r[3] - o.r[0]};
    for (int i = 0; i < 4; i++) o.ns[i] = len[i] > 40 ? (int)ceilf(len[i] / 40) : 1, o.n += o.na[i] + o.ns[i];
    return o;
}
static void outline_at(const Box &b, const Outline &o, float d, ImVec2 *p) {
    static const float A0[4] = {IM_PI, IM_PI * 1.5f, 0, IM_PI * 0.5f}, sx[4] = {1, -1, -1, 1}, sy[4] = {1, 1, -1, -1};
    const float bx[4] = {b.x0, b.x1, b.x1, b.x0}, by[4] = {b.y0, b.y0, b.y1, b.y1};
    auto corner = [&](int c, float a) {
        float m = fmaxf(o.r[c], d), rc = fmaxf(o.r[c] - d, 0);
        return ImVec2(bx[c] + sx[c] * m + cosf(a) * rc, by[c] + sy[c] * m + sinf(a) * rc);
    };
    int n = 0;
    for (int c = 0; c < 4; c++) {
        for (int j = 0; j <= o.na[c]; j++) p[n++] = corner(c, A0[c] + (o.na[c] ? IM_PI * 0.5f * j / o.na[c] : IM_PI * 0.25f));
        int c2 = (c + 1) & 3;
        ImVec2 e0 = p[n - 1], e1 = corner(c2, A0[c2] + (o.na[c2] ? 0 : IM_PI * 0.25f));
        for (int j = 1; j < o.ns[c]; j++) p[n++] = ImVec2(e0.x + (e1.x - e0.x) * j / o.ns[c], e0.y + (e1.y - e0.y) * j / o.ns[c]);
    }
}
// Fills box b with fn(x, y) -> colour: rings of the box inset by growing distances (close together at the edge, where
// CSS shading changes fast; vertex colours are blended between them), a half-pixel fringe outside the edge for
// anti-aliasing. hole > 0 leaves the box inset by hole empty (an outside shadow stops under its element, as CSS clips
// it there).
template <class Fn> static void fill(ImDrawList *dl, const Box &b, Fn fn, float hole = -1) {
    float hx = (b.x1 - b.x0) / 2, hy = (b.y1 - b.y0) / 2, half = fminf(hx, hy), px = 0.5f / g_k;
    if (half <= 0) return;
    float stop = hole > 0 ? fminf(hole + px, half) : half;
    static const float steps[] = {0, .5f, 1, 1.5f, 2, 3, 4, 5, 6, 8, 10, 12, 15, 18, 22, 27, 33, 40, 48, 58, 70, 84,
                                  100, 120, 145, 175, 210, 250, 300, 360, 430};
    float ds[40];
    int nd = 0;
    ds[nd++] = -px;
    for (float s : steps) {
        float d = fmaxf(s, px);
        if (d >= stop) break;
        if (d > ds[nd - 1] + 1e-4f) ds[nd++] = d;
    }
    ds[nd++] = stop;
    Outline o = outline_of(b);
    static ImVec2 pts[1024];
    if (o.n > 1024) return;
    int P = o.n, nv = nd * P;
    dl->PrimReserve((nd - 1) * P * 6, nv);
    unsigned base = dl->_VtxCurrentIdx;
    ImVec2 uv = dl->_Data->TexUvWhitePixel;
    float alpha = ImGui::GetStyle().Alpha;
    for (int i = 0; i < nd; i++) {
        outline_at(b, o, ds[i], pts);
        for (int p = 0; p < P; p++) {
            ImVec4 c = fn(pts[p].x, pts[p].y);
            c.w *= i ? alpha : 0;
            dl->_VtxWritePtr->pos = S(pts[p].x, pts[p].y), dl->_VtxWritePtr->uv = uv;
            dl->_VtxWritePtr->col = ImGui::ColorConvertFloat4ToU32(c);
            dl->_VtxWritePtr++;
        }
    }
    for (int i = 0; i + 1 < nd; i++)
        for (int p = 0; p < P; p++) {
            ImDrawIdx a = (ImDrawIdx)(base + i * P + p), q = (ImDrawIdx)(base + i * P + (p + 1) % P);
            ImDrawIdx c = (ImDrawIdx)(a + P), d = (ImDrawIdx)(q + P);
            ImDrawIdx *w = dl->_IdxWritePtr;
            w[0] = a, w[1] = q, w[2] = d, w[3] = a, w[4] = d, w[5] = c;
            dl->_IdxWritePtr += 6;
        }
    dl->_VtxCurrentIdx += nv;
}
// a CSS box-shadow outside box b (offset, blur, spread, colour), not under it
static void shadow(ImDrawList *dl, const Box &b, float ox, float oy, float blur, float spread, unsigned c, float a) {
    float e = blur * 1.5f + spread + fmaxf(fabsf(ox), fabsf(oy)) + 1;
    Box sb = move(grow(b, spread), ox, oy);
    fill(dl, grow(b, e), [&](float x, float y) { return V(c, a * cover(sdf(sb, x, y), blur)); }, e);
}
static void flat(ImDrawList *dl, const Box &b, unsigned c, float a = 1) { fill(dl, b, [&](float, float) { return V(c, a); }); }
// a CSS inset ring (box-shadow: inset 0 0 0 w) or an outside one (w < 0: 0 0 0 -w), as a stroke
static void ring(ImDrawList *dl, const Box &b, float w, ImU32 col) {
    float h = fabsf(w) / 2;
    Box r = grow(b, w > 0 ? -h : h);
    ImDrawFlags fl = (r.r[0] > 0 ? ImDrawFlags_RoundCornersTopLeft : 0) | (r.r[1] > 0 ? ImDrawFlags_RoundCornersTopRight : 0) |
                     (r.r[2] > 0 ? ImDrawFlags_RoundCornersBottomRight : 0) | (r.r[3] > 0 ? ImDrawFlags_RoundCornersBottomLeft : 0);
    float rr = fmaxf(fmaxf(r.r[0], r.r[1]), fmaxf(r.r[2], r.r[3]));
    dl->AddRect(S(r.x0, r.y0), S(r.x1, r.y1), col, rr * g_k, fl ? fl : ImDrawFlags_RoundCornersNone, fabsf(w) * g_k);
}
// recolours the vertices from v0 on with fn(x, y), keeping their coverage (ImGui's anti-aliased fringe)
template <class Fn> static void shade(ImDrawList *dl, int v0, Fn fn) {
    for (int i = v0; i < dl->VtxBuffer.Size; i++) {
        ImDrawVert &v = dl->VtxBuffer[i];
        ImVec4 c = fn((v.pos.x - g_o.x) / g_k, (v.pos.y - g_o.y) / g_k);
        c.w *= ((v.col >> 24) & 255) / 255.f;
        v.col = ImGui::ColorConvertFloat4ToU32(c);
    }
}

// ---- the F7 overlay's shell (docs/settings/fps-overlay.html: .po-shell, .po-frame, .po-screen), with the shapes above
void ui_overlay_shell(const ImVec2 &o, float k, float w, float h, bool compact) {
    ImVec2 so = g_o;                                           // (the menu's box is set again when it draws)
    float sk = g_k;
    g_o = o, g_k = k;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    UiFrame fr = ui_frame_colours(ui_accent());
    const float R = compact ? 12 : 15, P = compact ? 5 : 6, SR = compact ? 8 : 10;
    Box sh = B(0, 0, w, h, R);
    shadow(dl, sh, 0, 10, 18, 0, 0, .45f);                     // drop-shadow(0 10px 18px), (0 2px 3px)
    shadow(dl, sh, 0, 2, 3, 0, 0, .35f);
    fill(dl, sh, [&](float x, float y) {                       // the frame: light at the top, darker at the bottom
        ImVec4 c = ramp(y / h, {{0, fr.f1, 1}, {.5f, fr.f2, 1}, {1, fr.f3, 1}});
        c = over(c, V(0x0a285a, .35f * inset(sh, x, y, 0, -3, 6)));
        return over(c, V(0xffffff, .45f * inset(sh, x, y, 0, 2, 0)));
    }, P);
    Box sc = B(P, P, w - P, h - P, SR);
    ring(dl, sc, -2, C(fr.f5));
    // the screen: navy, darker at the edges, the glare from the top left (160deg, gone at 40%)
    const float gx = 0.34202f, gy = 0.93969f, glen = (w - 2 * P) * gx + (h - 2 * P) * gy;
    fill(dl, sc, [&](float x, float y) {
        ImVec4 c = over(V(0x0b1a2e), V(0, .55f * inset(sc, x, y, 0, 0, 24)));
        float t = ((x - w / 2) * gx + (y - h / 2) * gy) / glen + .5f;
        return over(c, V(0xffffff, .07f * fmaxf(0, 1 - t / .4f)));
    });
    // the 12 px grid, then the scanlines (1 px dark every 3), cut by the rounded corners
    auto cut = [&](float d) {                                  // how far the corner cuts in, d from the edge
        return d < SR ? SR - sqrtf(SR * SR - (SR - d) * (SR - d)) : 0;
    };
    float x0 = P, y0 = P, x1 = w - P, y1 = h - P;
    ImU32 grid = C(0xffffff, .028f), scan = C(0, .18f);
    for (float y = y0; y < y1; y += 12) {
        float d = cut(fminf(y + .5f - y0, y1 - y - .5f));
        dl->AddRectFilled(S(x0 + d, y), S(x1 - d, y + 1), grid);
    }
    for (float x = x0; x < x1; x += 12) {
        float d = cut(fminf(x + .5f - x0, x1 - x - .5f));
        dl->AddRectFilled(S(x, y0 + d), S(x + 1, y1 - d), grid);
    }
    for (float y = y0; y < y1; y += 3) {
        float d = cut(fminf(y + .5f - y0, y1 - y - .5f));
        dl->AddRectFilled(S(x0 + d, y), S(x1 - d, y + 1), scan);
    }
    g_o = so, g_k = sk;
}

// ---- text: ImGui's text box is the font's content area, which CSS centres in the line
static float em(ImFont *f) { return f == g_head ? g_em_head : g_em_body; }
static float tw(ImFont *f, float px, const char *t, float ls = 0) {   // logical width
    float w = f->CalcTextSizeA(px * em(f) * g_k, FLT_MAX, 0, t).x / g_k;
    for (const char *p = t; *p; p++) w += ((*p & 0xC0) != 0x80) * ls;
    return w - (*t ? ls : 0);
}
static void text(ImFont *f, float px, float x, float cy, ImU32 c, const char *t, float ls = 0) {
    px *= em(f);
    ImVec2 p = S(x, cy - px / 2);
    if (!ls) { g_dl->AddText(f, px * g_k, p, c, t); return; }
    for (const char *s = t; *s;) {
        const char *e = s + 1;
        while ((*e & 0xC0) == 0x80) e++;
        g_dl->AddText(f, px * g_k, p, c, s, e);
        p.x += f->CalcTextSizeA(px * g_k, FLT_MAX, 0, s, e).x + ls * g_k;
        s = e;
    }
}

// ---- the device (background list): its shadows, the cream body, KOPPILE, LED, speaker slots, side buttons, the
// accent frame and the screen's glass
static void device(ImDrawList *dl) {
    float k = g_k;
    Box dev = B(84, 20, 1196, 704, 56);
    shadow(dl, dev, 0, 34, 60, 0, 0, .55f);
    shadow(dl, dev, 0, 10, 20, 0, 0, .35f);
    shadow(dl, dev, 0, 3, 0, 0, 0xc9b073, 1);
    const float gx = 0.13917f, gy = 0.99027f, glen = 1112 * gx + 684 * gy;   // linear-gradient(172deg ...)
    fill(dl, dev, [&](float x, float y) {
        ImVec4 c = ramp(((x - 640) * gx + (y - 362) * gy) / glen + .5f, {{0, 0xfbf3d6, 1}, {.48f, 0xf1e3b4, 1}, {1, 0xe0cb8e, 1}});
        c = over(c, V(0xa07d37, .35f * inset(dev, x, y, 0, 0, 0, 1)));   // (the last inset shadow first)
        c = over(c, V(0x967328, .18f * inset(dev, x, y, -10, 0, 18)));
        c = over(c, V(0xffffff, .25f * inset(dev, x, y, 10, 0, 18)));
        c = over(c, V(0x967328, .30f * inset(dev, x, y, 0, -14, 22)));
        return over(c, V(0xffffff, .85f * inset(dev, x, y, 0, 4, 0)));
    });
    // KOPPILE, debossed (a light edge under it, a dark one over it)
    g_dl = dl;
    ImFont *h = ui_font_head();
    text(h, 15, 144, 39.1f, C(0x8c6923, .35f), "KOPPILE", 3);
    text(h, 15, 144, 41.1f, C(0xffffff, .85f), "KOPPILE", 3);
    text(h, 15, 144, 40.1f, C(0xd8c58c), "KOPPILE", 3);
    // the LED (2.4 s pulse)
    float pulse = .775f + .225f * cosf((float)fmod(ImGui::GetTime(), 2.4) / 2.4f * 2 * IM_PI);
    float sa = ImGui::GetStyle().Alpha;
    ImGui::GetStyle().Alpha = sa * pulse;
    Box led = B(1122, 34, 1134, 46, 6);
    shadow(dl, led, 0, 0, 10, 0, 0x4ed36a, 1);
    fill(dl, led, [&](float x, float y) {
        float d = sqrtf((x - 1126.2f) * (x - 1126.2f) + (y - 38.2f) * (y - 38.2f)) / 11.03f;
        return over(ramp(d, {{0, 0xd8ffd2, 1}, {1, 0x4ed36a, 1}}), V(0x003c00, .5f * inset(led, x, y, 0, -1, 2)));
    });
    ImGui::GetStyle().Alpha = sa;
    // speaker slots
    for (int i = 0; i < 6; i++) {
        Box s = B(96, 270 + i * 16.f, 118, 276 + i * 16.f, 3);
        shadow(dl, s, 0, 1, 0, 0, 0xffffff, .8f);
        fill(dl, s, [&](float x, float y) { return over(V(0xd2bd80), V(0x785a19, .55f * inset(s, x, y, 0, 2, 2))); });
    }
    // two round buttons in the frame's colour, one small cream one
    for (int i = 0; i < 2; i++) {
        Box b = B(1159, 282 + i * 42.f, 1187, 310 + i * 42.f, 14);
        shadow(dl, b, 0, 5, 8, 0, 0, .3f);
        shadow(dl, b, 0, 3, 0, 0, F.f4, 1);
        float fx = b.x0 + 10.64f, fy = b.y0 + 8.96f;
        fill(dl, b, [&](float x, float y) {
            float d = sqrtf((x - fx) * (x - fx) + (y - fy) * (y - fy)) / 25.8f;
            return over(ramp(d, {{0, F.f0, 1}, {.6f, F.f2, 1}, {1, F.f3, 1}}), V(0xffffff, .5f * inset(b, x, y, 0, 2, 0)));
        });
    }
    Box sb = B(1164, 366, 1182, 384, 9);
    shadow(dl, sb, 0, 2, 0, 0, 0xb59e5e, 1);
    fill(dl, sb, [&](float x, float y) {
        float d = sqrtf((x - 1170.84f) * (x - 1170.84f) + (y - 371.76f) * (y - 371.76f)) / 16.56f;
        return over(ramp(d, {{0, 0xfff6d8, 1}, {1, 0xd8c58c, 1}}), V(0xffffff, .8f * inset(sb, x, y, 0, 1, 0)));
    });
    // the frame in the accent colour: light at the top, darker at the bottom
    Box bz = B(130, 60, 1150, 632, 40);
    shadow(dl, bz, 0, -2, 0, 0, 0x785a1e, .25f);
    shadow(dl, bz, 0, 2, 0, 0, 0xffffff, .8f);
    fill(dl, bz, [&](float x, float y) {
        ImVec4 c = ramp((y - 60) / 572, {{0, F.f1, 1}, {.5f, F.f2, 1}, {1, F.f3, 1}});
        c = over(c, V(0x0a285a, .45f * inset(bz, x, y, 0, -6, 10)));
        return over(c, V(0xffffff, .55f * inset(bz, x, y, 0, 4, 0)));
    });
    // the screen's glass: the dark line round it, the navy glow from the top
    dl->AddRectFilled(S(145, 75), S(1135, 617), C(F.f5), 27 * k);
    Box sc = B(148, 78, 1132, 614, 24);
    fill(dl, sc, [&](float x, float y) {
        float dx = (x - 640) / 1180.8f, dy = (y - 78) / 482.4f;
        ImVec4 c = ramp(sqrtf(dx * dx + dy * dy), {{0, 0x14365a, 1}, {.45f, 0x0c2340, 1}, {1, 0x071629, 1}});
        return over(c, V(0xffffff, .05f * inset(sc, x, y, 0, 0, 0, 1)));
    });
}

// the screen's faint grid (under the content: squashed with it in the CRT animation)
static void grid(ImDrawList *dl) {
    ImU32 c = C(0x78beff, .06f);
    const float x0 = 148, y0 = 78, x1 = 1132, y1 = 614, r = 24;
    for (float y = y0 + 26; y < y1 - 1; y += 26) {
        float d = y - y0 < r ? r - (y - y0) : y1 - y < r ? r - (y1 - y) : 0, dx = r - sqrtf(r * r - d * d);
        dl->AddRectFilled(S(x0 + dx, y), S(x1 - dx, y + 1), c);
    }
    for (float x = x0 + 26; x < x1 - 1; x += 26) {
        float d = x - x0 < r ? r - (x - x0) : x1 - x < r ? r - (x1 - x) : 0, dy = r - sqrtf(r * r - d * d);
        dl->AddRectFilled(S(x, y0 + dy), S(x + 1, y1 - dy), c);
    }
}

// a stroked path in a viewBox: pts in viewBox units, placed at (x, y) logical with scale u
static void strokes(ImDrawList *dl, std::initializer_list<float> xy, float x, float y, float u, ImU32 c, float w) {
    const float *p = xy.begin();
    int n = (int)xy.size() / 2;
    ImVec2 q[16];
    for (int i = 0; i < n && i < 16; i++) q[i] = S(x + p[2 * i] * u, y + p[2 * i + 1] * u);
    dl->AddPolyline(q, n, c, 0, w * g_k);
}

// the "Settings" banner between two pairs of chevrons
static void banner(void) {
    ImFont *h = ui_font_head();
    float w = tw(h, 24, "Settings", .5f) + 52, x0 = 640 - w / 2, y0 = 96, y1 = 133.2f, cy = (y0 + y1) / 2;
    Box bb = B(x0, y0, x0 + w, y1, 12);
    shadow(g_dl, bb, 0, 0, 18, 0, g_ac, .45f);
    flat(g_dl, bb, 0xffffff, .06f);
    ring(g_dl, bb, 1.5f, C(g_ac));
    text(h, 24, x0 + 26, cy, C(0xffffff), "Settings", .5f);
    ImU32 cc = C(g_ac, .8f);
    float lx = x0 - 14 - 26, rx = x0 + w + 14, ty = cy - 7;
    strokes(g_dl, {12, 1, 6, 7, 12, 13}, lx, ty, 1, cc, 2.4f), strokes(g_dl, {20, 1, 14, 7, 20, 13}, lx, ty, 1, cc, 2.4f);
    strokes(g_dl, {6, 1, 12, 7, 6, 13}, rx, ty, 1, cc, 2.4f), strokes(g_dl, {14, 1, 20, 7, 14, 13}, rx, ty, 1, cc, 2.4f);
}

// a press target in window pixels, with the design's :focus-visible ring (2 px white, 2 px off) for keys and pads
static bool hit(const char *id, ImVec2 a, ImVec2 b, bool *hover = NULL, float r = 0) {
    ImGui::SetCursorScreenPos(a);
    bool pressed = ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y), ImGuiButtonFlags_EnableNav);
    if (hover) *hover = ImGui::IsItemHovered();
    if (ImGui::IsItemFocused() && GImGui->NavCursorVisible) {
        float e = 3 * g_k;
        g_dl->AddRect(ImVec2(a.x - e, a.y - e), ImVec2(b.x + e, b.y + e), C(0xffffff), r * g_k + e, 0, 2 * g_k);
    }
    return pressed;
}

// settings.html's SVG icons as ImGui paths: (x, y) the top left, px the drawn size of the 24-unit viewBox (Controls:
// 26 x 24, fitted as the SVG does), w the stroke width in viewBox units
enum { IC_DISPLAY, IC_GRAPHICS, IC_GAMEPLAY, IC_CONTROLS, IC_CHEATS, IC_SILLY, IC_EXTRAS, IC_MULTI, IC_GALLERY, IC_VR };
static void icon(int id, float x, float y, float px, ImU32 col, float w) {
    float u = px / 24;
    ImDrawList *d = g_dl;
    auto P = [&](float a, float b) { return S(x + a * u, y + b * u); };
    auto L = [&](float a, float b) { d->PathLineTo(P(a, b)); };
    auto Bz = [&](float ax, float ay, float bx, float by, float ex, float ey) { d->PathBezierCubicCurveTo(P(ax, ay), P(bx, by), P(ex, ey)); };
    auto A = [&](float cx, float cy, float r, float a0, float a1) { d->PathArcTo(P(cx, cy), r * u * g_k, a0 * IM_PI / 180, a1 * IM_PI / 180); };
    auto open = [&]() { d->PathStroke(col, 0, w * u * g_k); };
    auto shut = [&]() { d->PathStroke(col, ImDrawFlags_Closed, w * u * g_k); };
    auto line = [&](float x0, float y0, float x1, float y1) { L(x0, y0), L(x1, y1), open(); };
    auto rect = [&](float rx, float ry, float rw, float rh, float rr) { d->AddRect(P(rx, ry), P(rx + rw, ry + rh), col, rr * u * g_k, 0, w * u * g_k); };
    auto ring = [&](float cx, float cy, float r) { d->AddCircle(P(cx, cy), r * u * g_k, col, 0, w * u * g_k); };
    auto dot = [&](float cx, float cy, float r) { d->AddCircleFilled(P(cx, cy), r * u * g_k, col); };
    switch (id) {
    case IC_DISPLAY: rect(3, 4, 18, 12, 2), line(8, 20, 16, 20), line(12, 16, 12, 20); break;
    case IC_GRAPHICS: rect(3, 4, 18, 16, 2), ring(9, 10, 2), L(21, 16), L(16, 11), L(7, 20), open(); break;
    case IC_GAMEPLAY: line(5, 21, 5, 4), L(5, 4), L(16, 4), L(14, 8), L(16, 12), L(5, 12), open(); break;
    case IC_CONTROLS:                                          // (viewBox 26 x 24 in 20 x 18: scale 0.75 of 24)
        u = px / 24 * 0.75f * 24 / 18, x += 0.25f * u;
        L(7, 7), L(19, 7), A(19, 12, 5, -90, 0), L(24, 13.5f), A(20.5f, 13.5f, 3.5f, 0, 143.13f), L(16.5f, 14), L(9.5f, 14);
        L(8.3f, 15.6f), A(5.5f, 13.5f, 3.5f, 36.87f, 180), L(2, 12), A(7, 12, 5, 180, 270), shut();
        line(8, 10, 8, 14), line(6, 12, 10, 12), dot(17.5f, 11, .9f + w / 2), dot(19.5f, 13, .9f + w / 2);
        break;
    case IC_CHEATS: L(13, 2), L(4, 14), L(11, 14), L(10, 22), L(19, 10), L(12, 10), shut(); break;
    case IC_SILLY:
        ring(12, 12, 9), L(8, 14), Bz(9, 15.7f, 10.4f, 16.5f, 12, 16.5f), Bz(13.6f, 16.5f, 15, 15.7f, 16, 14), open();
        dot(9, 9.5f, 1.5f), dot(15, 9.5f, 1.5f);
        break;
    case IC_EXTRAS: rect(3, 3, 7, 7, 1.5f), rect(14, 3, 7, 7, 1.5f), rect(3, 14, 7, 7, 1.5f), line(17.5f, 14, 17.5f, 21), line(14, 17.5f, 21, 17.5f); break;
    case IC_MULTI:
        ring(8, 8, 3.5f), ring(17, 9, 2.8f);
        L(2, 20), Bz(2, 16.5f, 4.7f, 14, 8, 14), Bz(11.3f, 14, 14, 16.5f, 14, 20), open();
        L(14, 14.5f), Bz(14.9f, 14.1f, 15.9f, 13.9f, 17, 13.9f), Bz(19.8f, 13.9f, 22, 15.9f, 22, 18.9f), open();
        break;
    case IC_GALLERY: L(12, 2), L(21, 7), L(21, 17), L(12, 22), L(3, 17), L(3, 7), shut(), line(12, 22, 12, 12), L(21, 7), L(12, 12), L(3, 7), open(); break;
    case IC_VR:
        L(3, 8), L(21, 8), L(21, 16), L(15, 16), L(13.5f, 14), L(10.5f, 14), L(9, 16), L(3, 16), shut();
        ring(8, 12, 1.4f), ring(16, 12, 1.4f);
        break;
    }
}

// the Extras tab: three "Coming soon" cards (nothing behind them yet, so they take no input)
static void extras(void) {
    static const struct { const char *name; int ic; } cards[] = {{"Multiplayer", IC_MULTI}, {"3D Gallery", IC_GALLERY}, {"VR Mode", IC_VR}};
    float w = (928 - 64 - 40) / 3.f, x = 176 + 32, y0 = 182 + 87, y1 = y0 + 200;
    ImFont *h = ui_font_head();
    for (auto &c : cards) {
        Box cb = B(x, y0, x + w, y1, 16);
        fill(g_dl, cb, [&](float, float y) { return lerp4(V(0xffffff, .05f), V(0xffffff, .015f), (y - y0) / 200); });
        ring(g_dl, cb, 1.5f, C(g_ac, .25f));
        float cx = x + w / 2, top = y0 + 42.5f;
        icon(c.ic, cx - 22, top, 44, C(g_ac), 1.8f);
        text(h, 20, cx - tw(h, 20, c.name) / 2, top + 44 + 12 + 12, C(0xffffff), c.name);
        const char *pill = "COMING SOON";
        float pw = tw(body(), 11, pill, 1.4f) + 20, py = top + 44 + 12 + 24 + 12;
        g_dl->AddRectFilled(S(cx - pw / 2, py), S(cx + pw / 2, py + 23), C(g_ac), 11.5f * g_k);
        text(body(), 11, cx - pw / 2 + 10, py + 11.5f, C(0x06202e), pill, 1.4f);
        x += w + 20;
    }
}

static int g_capsel, g_btnsel;   // Captain suit colors / button rows: the part Enter / A uses
struct Tab { const char *name; int ic; const Row *rows; int n; const char *note; };
#define ROWS(a) a, (int)(sizeof a / sizeof *a)
static const Tab TABS[] = {
    {"Display", IC_DISPLAY, ROWS(DISPLAY_ROWS),
     "Motion smoothing and Legacy frame rate apply the next time the game starts.\n"
     "F11 or Alt+Enter switches the window mode for this run. F7 cycles the overlay. F3 saves a screenshot."},
    {"Graphics", IC_GRAPHICS, ROWS(GRAPHICS_ROWS), "Texture filtering and Texture packs apply the next time the game starts."},
    {"Gameplay", IC_GAMEPLAY, ROWS(GAMEPLAY_ROWS), "Language applies the next time the game starts. Pikmin limit applies when an area loads."},
    {"Controls", IC_CONTROLS, ROWS(CONTROL_ROWS), "Keys and buttons: [Keys] and [Gamepad buttons] in Koppile.ini.\n"
     "Button prompts apply the next time the game starts."},
    {"Cheats", IC_CHEATS, ROWS(CHEAT_ROWS), NULL},
    {"Silly", IC_SILLY, ROWS(SILLY_ROWS), "Captain suit colors, Pikmin color shuffle and Rainbow leaves apply the next time the game starts."},
    {"Extras", IC_EXTRAS, NULL, 0, NULL},
};
static const int NT = (int)(sizeof TABS / sizeof *TABS);

static void tabs(void) {
    ImFont *h = ui_font_head();
    float ws[8], total = 0;
    for (int i = 0; i < NT; i++) ws[i] = 11 + (TABS[i].ic == IC_CONTROLS ? 20 : 18) + 6 + tw(h, 15, TABS[i].name) + 11, total += ws[i] + (i ? 5 : 0);
    float x = 640 - total / 2, y0 = 144, y1 = 182;
    for (int i = 0; i < NT; i++) {
        bool on = i == g_tab, hov;
        Box tb = {x, y0, x + ws[i], y1, {12, 12, 0, 0}};
        ImGui::PushID(i);
        if (hit("tab", S(x, y0), S(x + ws[i], y1), &hov, 12)) g_tab = i;
        ImGui::PopID();
        if (on) {
            shadow(g_dl, tb, 0, -6, 18, 0, g_ac, .45f);
            fill(g_dl, tb, [&](float px, float py) { return over(V(g_ac), V(0xffffff, .6f * inset(tb, px, py, 0, 1, 0))); });
        } else fill(g_dl, tb, [&](float px, float py) { return over(V(0xffffff, .04f), V(0xffffff, .06f * inset(tb, px, py, 0, 1, 0))); });
        ImU32 tc = C(on ? 0x06202e : hov ? 0xdbe9f7 : 0x9cb7d6);
        float iw = TABS[i].ic == IC_CONTROLS ? 20 : 18;
        icon(TABS[i].ic, x + 11 + (iw - 18) / 2, (y0 + y1) / 2 - 9, 18, tc, 2.2f);
        text(h, 15, x + 11 + iw + 6, (y0 + y1) / 2, tc, TABS[i].name);
        x += ws[i] + 5;
    }
}

// the footer: accent swatches (and any colour) left, key hints right
static const unsigned ACCENTS[] = {0x3ad8ff, 0x4cf08a, 0xffb347, 0xff5c8a, 0xb98cff, 0xffe14a};
static void save_accent(unsigned c) {
    char b[16];
    snprintf(b, sizeof b, "#%06x", c);
    ini_set("Settings menu", "accent", b);
    rt_log("[menu] accent=%s\n", b);
}
static void footer(void) {
    float k = g_k, cy = 584;
    text(body(), 12, 188, cy, C(0x9cb7d6), "ACCENT", 1.2f);
    float x = 188 + tw(body(), 12, "ACCENT", 1.2f) + 14;
    bool custom = true;
    for (unsigned c : ACCENTS) {
        bool on = c == g_ac;
        custom &= !on;
        Box sw = B(x, cy - 11, x + 22, cy + 11, 11);
        ImGui::PushID((int)c);
        if (hit("acc", S(x, cy - 11), S(x + 22, cy + 11), NULL, 11)) save_accent(c);
        ImGui::PopID();
        if (on) shadow(g_dl, sw, 0, 0, 10, 0, 0xffffff, .6f), ring(g_dl, sw, -2, C(0xffffff));
        g_dl->AddCircleFilled(S(x + 11, cy), 11 * k, C(c));
        if (!on) ring(g_dl, sw, 2, C(0xffffff, .25f));
        x += 32;
    }
    // any colour: a hue ring (the colour inside when it is one of no swatch); its picker is a popup above it, saved
    // when the popup closes (not on every drag: the ini is on a spinning disk)
    Box cb = B(x, cy - 11, x + 22, cy + 11, 11);
    if (hit("custom", S(x, cy - 11), S(x + 22, cy + 11), NULL, 11)) ImGui::OpenPopup("picker");
    if (custom) shadow(g_dl, cb, 0, 0, 10, 0, 0xffffff, .6f), ring(g_dl, cb, -2, C(0xffffff));
    for (int i = 0; i < 24; i++) {
        float a0 = i / 24.f * 2 * IM_PI, a1 = (i + 1.05f) / 24.f * 2 * IM_PI;
        g_dl->PathArcTo(S(x + 11, cy), 9 * k, a0 - IM_PI / 2, a1 - IM_PI / 2);
        g_dl->PathStroke(C(hsl(i * 15.f, 90, 60)), 0, 4 * k);
    }
    g_dl->AddCircleFilled(S(x + 11, cy), 6 * k, custom ? C(g_ac) : C(0x0b1a30));
    ImGui::SetNextWindowPos(S(x, cy - 11 - 8), 0, ImVec2(0, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 12 * k), ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.5f * k);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * k, 10 * k));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, C(0x0c2340, .98f)), ImGui::PushStyleColor(ImGuiCol_Border, C(g_ac, .5f));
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
    // key hints, right to left: [F1] Close  [Q][E] Change tab  [Esc] Back
    struct { const char *keys[2]; const char *what; } hints[] = {{{"Esc", 0}, "Back"}, {{"Q", "E"}, "Change tab"}, {{"F1", 0}, "Close"}};
    float xr = 1092;
    for (auto &hn : hints) {
        xr -= tw(body(), 12, hn.what);
        text(body(), 12, xr, cy, C(0xc3d6ea), hn.what);
        xr -= 6;
        for (int j = 1; j >= 0; j--) {
            if (!hn.keys[j]) continue;
            float w = fmaxf(tw(body(), 11, hn.keys[j]) + 12, 24);
            xr -= w;
            Box kb = B(xr, cy - 11, xr + w, cy + 11, 6);
            shadow(g_dl, kb, 0, 2, 0, 0, 0x7c95ab, 1);
            fill(g_dl, kb, [&](float, float y) { return ramp((y - (cy - 11)) / 22, {{0, 0xf6fbff, 1}, {1, 0xcfe1ef, 1}}); });
            text(body(), 11, xr + (w - tw(body(), 11, hn.keys[j])) / 2, cy, C(0x0b2338), hn.keys[j]);
            xr -= 6;
        }
        xr -= 4;
    }
}

// a round knob (the switch's and the slider's): radial highlight at (35%, 30%), its own shadow
static void knob(float cx, float cy, float r, unsigned mid, float midt, unsigned edge) {
    Box b = B(cx - r, cy - r, cx + r, cy + r, r);
    float fx = cx - r + .7f * r, fy = cy - r + .6f * r, R = sqrtf(1.3f * r * 1.3f * r + 1.4f * r * 1.4f * r);
    fill(g_dl, b, [&](float x, float y) {
        return ramp(sqrtf((x - fx) * (x - fx) + (y - fy) * (y - fy)) / R, {{0, 0xffffff, 1}, {midt, mid, 1}, {1, edge, 1}});
    });
}

// "Coming soon": a small grey tag
static float soon_tag(float x, float cy) {
    const char *t = "COMING SOON";
    float w = tw(body(), 10, t, 1) + 16;
    g_dl->AddRectFilled(S(x, cy - 9), S(x + w, cy + 9), C(0xffffff, .09f), 9 * g_k);
    text(body(), 10, x + 8, cy, C(0x8ea9c6), t, 1);
    return w;
}

// one row, 50 high from y (logical): the label left, the control right (x1 = the row's right edge). The row is one stop
// for the keyboard and pads (Up / Down move row by row): Left / Right change a choice or a slider, Space / A flips a
// switch, steps a choice or opens a list. The mouse works on the controls themselves, and its row takes the focus
// look (as in settings.html, where hovering a row focuses it).
static const Row *g_row_focused;                                // (the row with the focus this frame, if any)
static void row(const Row &r, float x0, float x1, float y, bool first) {
    char v[64] = "", o[64], lab[96];
    bool soon = r.flags & SOON;
    if (r.key) get(r, v, sizeof v);
    float k = g_k, h = 50, cy = y + h / 2, xr = x1 - 14;
    ImGuiIO &io = ImGui::GetIO();
    ImGui::PushID(r.key ? r.key : r.label);
    ImGui::SetCursorScreenPos(S(x0, y));
    ImGui::SetNextItemAllowOverlap();                          // (the slider under the mouse wins)
    if (first || (g_refocus && r.type == BTN && !strcmp(r.label, "Remap buttons"))) ImGui::SetKeyboardFocusHere(), g_refocus = 0;
    bool pressed = ImGui::InvisibleButton("row", ImVec2((x1 - x0) * k, h * k), ImGuiButtonFlags_EnableNav);
    ImGuiID rid = ImGui::GetItemID();
    bool focus = ImGui::IsItemFocused(), hover = ImGui::IsItemHovered(), mouse = pressed && ImGui::IsMouseReleased(0);
    if (focus) g_row_focused = &r;
    if (hover && !focus && (io.MouseDelta.x || io.MouseDelta.y) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
        ImGui::SetFocusID(rid, ImGui::GetCurrentWindow()), focus = true;
    if (focus && r.type != SEL && !soon)                       // Left / Right are this row's, not navigation's
        ImGui::SetKeyOwner(ImGuiKey_LeftArrow, rid), ImGui::SetKeyOwner(ImGuiKey_RightArrow, rid);
    // (held keys repeat on sliders only: a window-mode switch stalls frames long enough to count as a hold, and each
    // repeat wrote the row again and re-made the window)
    ImGuiInputFlags rep = r.type == SLD ? ImGuiInputFlags_Repeat : 0;
    int dir = focus && !soon ? ImGui::IsKeyPressed(ImGuiKey_RightArrow, rep, rid) - ImGui::IsKeyPressed(ImGuiKey_LeftArrow, rep, rid) : 0;
    if (soon) pressed = mouse = false;
    Box rb = B(x0, y, x1, y + h, 12);
    if (focus) fill(g_dl, rb, [&](float px, float py) { return over(V(g_ac, .14f), V(g_ac, inset(rb, px, py, 3, 0, 0))); });
    else if (hover) flat(g_dl, rb, 0xffffff, .035f);
    text(body(), 15, x0 + 14, cy, C(0xe8f2fb, soon ? .45f : 1), r.label);
    if (soon) soon_tag(x0 + 14 + tw(body(), 15, r.label) + 10, cy);
    float sa = ImGui::GetStyle().Alpha;
    if (soon) ImGui::GetStyle().Alpha = sa * .4f;
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);          // (the row is the stop, not its parts)
    if (r.type == SEG) {
        float ws[8], total = 6;
        int n = 0, cur = 0;
        for (; n < 8; n++) {
            field(r.opts, n, lab, sizeof lab);
            if (!lab[0]) break;
            field(r.vals, n, o, sizeof o);
            if (!_stricmp(v, o)) cur = n;
            ws[n] = tw(body(), 13, lab) + 28, total += ws[n] + (n ? 2 : 0);
        }
        float x = xr - total, by0 = cy - 15, by1 = cy + 15;
        int want = cur;
        auto ok = [&](int i) { return i >= 0 && i < n && !(r.off >> i & 1); };
        if (mouse) {                                           // the segment clicked
            float mx = (io.MousePos.x - g_o.x) / k, a = x + 3;
            for (int i = 0; i < n; a += ws[i++] + 2) if (mx >= a && mx < a + ws[i] && ok(i)) want = i;
        } else if (pressed) {
            for (int s = 1; s <= n; s++) if (ok((cur + s) % n)) { want = (cur + s) % n; break; }
        } else if (dir)
            for (int i = cur + dir; i >= 0 && i < n; i += dir) if (ok(i)) { want = i; break; }
        if (want != cur) field(r.vals, want, o, sizeof o), put(r, o), cur = want;
        Box cb = B(x, cy - 18, xr, cy + 18, 11);
        shadow(g_dl, cb, 0, 1, 0, 0, 0xffffff, .05f);
        fill(g_dl, cb, [&](float px, float py) { return over(V(0, .35f), V(0, .6f * inset(cb, px, py, 0, 1, 2))); });
        float bx = x + 3;
        for (int i = 0; i < n; i++) {
            field(r.opts, i, lab, sizeof lab);
            bool on = i == cur, hov = ImGui::IsMouseHoveringRect(S(bx, by0), S(bx + ws[i], by1)) && !soon;
            Box sb = B(bx, by0, bx + ws[i], by1, 8);
            if (on) {
                shadow(g_dl, sb, 0, 0, 12, 0, g_ac, .45f), shadow(g_dl, sb, 0, 2, 6, 0, 0, .4f);
                ring(g_dl, sb, -1, C(g_ac));
                fill(g_dl, sb, [&](float, float py) { return ramp((py - by0) / 30, {{0, 0xffffff, 1}, {1, 0xdff6ff, 1}}); });
            }
            unsigned tc = on ? 0x05263a : hov ? 0xffffff : 0xa9c2dc;
            text(body(), 13, bx + 14, cy, C(tc, ok(i) || on ? 1 : .35f), lab);
            bx += ws[i] + 2;
        }
    } else if (r.type == TOG) {
        bool on = atoi(v) != 0;
        if (pressed || (dir && (dir > 0) != on)) put(r, on ? "0" : "1"), on = !on;
        float *t = ImGui::GetStateStorage()->GetFloatRef(rid, on ? 1.f : 0.f);   // the knob slides (.18 s)
        *t += ((on ? 1.f : 0.f) - *t) * (1 - expf(-io.DeltaTime * 22));
        float x = xr - 52;
        Box tb = B(x, cy - 14, xr, cy + 14, 14);
        if (*t > .01f) shadow(g_dl, tb, 0, 0, 14, 0, g_ac, .45f * *t);
        fill(g_dl, tb, [&](float px, float py) {
            ImVec4 c = lerp4(V(0, .45f), V(g_ac), *t);
            return over(c, V(0, (.7f - .35f * *t) * inset(tb, px, py, 0, 1, 3)));
        });
        float kx = x + 14 + 24 * *t;
        shadow(g_dl, B(kx - 11, cy - 11, kx + 11, cy + 11, 11), 0, 2, 5, 0, 0, .5f);
        knob(kx, cy, 11, 0xdfe9f2, .65f, 0xb9c7d4);
    } else if (r.type == SLD) {
        int step = (int)lround(atof(v) * r.scale), was = step;
        float vx0 = xr - 58, sx0 = vx0 - 12 - 220, sx1 = sx0 + 220;
        // the mouse drags ImGui's slider (drawn invisible; the track and thumb are drawn over it); keys step it
        if (!soon) {
            ImGui::PushStyleColor(ImGuiCol_FrameBg, 0), ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, 0);
            ImGui::PushStyleColor(ImGuiCol_FrameBgActive, 0), ImGui::PushStyleColor(ImGuiCol_SliderGrab, 0);
            ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, 0);
            ImGui::SetCursorScreenPos(ImVec2(SX(sx0), SY(cy) - ImGui::GetFrameHeight() / 2));
            ImGui::SetNextItemWidth(220 * k);
            ImGui::SliderInt("##v", &step, r.lo, r.hi, "", ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopStyleColor(5);
        }
        step += dir;
        step = step < r.lo ? r.lo : step > r.hi ? r.hi : step;
        if (step != was) {
            if (r.scale == 1) snprintf(o, sizeof o, "%d", step);
            else snprintf(o, sizeof o, "%.2f", step / r.scale);
            put(r, o);
        }
        float f = r.hi > r.lo ? (float)(step - r.lo) / (r.hi - r.lo) : 0, tx = sx0 + 10 + f * 200;
        Box tb = B(sx0, cy - 4, sx1, cy + 4, 4);
        float px_fill = sx0 + f * 220;
        fill(g_dl, tb, [&](float px, float py) { return over(px < px_fill ? V(g_ac) : V(0, .45f), V(0, .6f * inset(tb, px, py, 0, 1, 2))); });
        Box th = B(tx - 10, cy - 10, tx + 10, cy + 10, 10);
        shadow(g_dl, th, 0, 0, 12, 2, g_ac, .45f), shadow(g_dl, th, 0, 2, 6, 0, 0, .5f);
        ring(g_dl, th, -2, C(g_ac));
        knob(tx, cy, 10, 0xd7f3ff, .6f, 0xa6d9ee);
        if (r.unit) snprintf(lab, sizeof lab, "%d%%", step);
        else if (r.scale != 1) snprintf(lab, sizeof lab, "%.2f", step / r.scale);
        else snprintf(lab, sizeof lab, "%d", step);
        text(ui_font_head(), 15, xr - tw(ui_font_head(), 15, lab), cy, C(0xffffff), lab);
    } else if (r.type == SEL) {                                // the design's select box; its list is a popup
        const char *opts = r.opts ? r.opts : gfx_monitors();
        char shown[64];
        snprintf(shown, sizeof shown, "%s", v);              // (a value not in the list shows as it is)
        float wmax = 0;
        int nopt = 0;
        for (int i = 0; field(opts, i, lab, sizeof lab), lab[0]; i++, nopt++) {
            if (r.vals) field(r.vals, i, o, sizeof o); else snprintf(o, sizeof o, "%d", i);
            if (!_stricmp(v, o)) snprintf(shown, sizeof shown, "%s", lab);
            wmax = fmaxf(wmax, tw(body(), 13, lab));
        }
        float w = fmaxf(wmax + 50, 190);
        Box sb = B(xr - w, cy - 18, xr, cy + 18, 10);
        fill(g_dl, sb, [&](float px, float py) {
            ImVec4 c = over(V(0, .35f), V(0, .6f * inset(sb, px, py, 0, 1, 2)));
            return over(c, V(g_ac, (focus || hover ? .6f : .3f) * inset(sb, px, py, 0, 0, 0, 1)));
        });
        text(body(), 13, xr - w + 14, cy, C(0xe8f2fb), shown);
        strokes(g_dl, {1, 1, 6, 6, 11, 1}, xr - 13 - 12, cy - 4, 1, C(g_ac), 2);
        ImGui::PopItemFlag();
        if (pressed) ImGui::OpenPopup("list");
        float lh = nopt * 30 + 12;                             // below the box, or above it near the screen's bottom
        bool up = cy + 22 + lh > 610;
        ImGui::SetNextWindowPos(S(xr - w, up ? cy - 22 : cy + 22), 0, ImVec2(0, up ? 1.f : 0.f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(w * k, 0), ImVec2(w * k, FLT_MAX));
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 10 * k), ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.5f * k);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6 * k, 6 * k));
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0, .5f));
        if (ImGui::BeginPopup("list")) {
            for (int i = 0; field(opts, i, lab, sizeof lab), lab[0]; i++) {
                if (r.vals) field(r.vals, i, o, sizeof o); else snprintf(o, sizeof o, "%d", i);
                bool sel = !_stricmp(v, o);
                if (ImGui::Selectable(lab, sel, 0, ImVec2(0, 30 * k))) put(r, o);
                if (sel && ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(4);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);      // (balances the pop below)
    } else if (r.type == BTN) {
        int nb = 0;
        while (nb < 4 && (field(r.opts, nb, lab, sizeof lab), lab[0])) nb++;
        if (dir) g_btnsel += dir;                              // Left / Right: the button Enter / A presses
        g_btnsel = g_btnsel < 0 ? 0 : g_btnsel >= nb ? nb - 1 : g_btnsel;
        float x = xr;
        for (int i = 3; i >= 0; i--) {
            field(r.opts, i, lab, sizeof lab);
            if (!lab[0]) continue;
            float w = tw(body(), 13, lab) + 28;
            x -= w;
            Box bb = B(x, cy - 17, x + w, cy + 17, 10);
            fill(g_dl, bb, [&](float px, float py) {
                ImVec4 c = over(V(0, .35f), V(0, .5f * inset(bb, px, py, 0, 1, 2)));
                return over(c, V(g_ac, .35f * inset(bb, px, py, 0, 0, 0, 1)));
            });
            bool unl = !strcmp(r.label, "Unlock all areas / missions");
            bool again = ImGui::GetTime() < (unl ? g_unlock_at : i == 2 ? g_reset_at : 0);
            text(body(), 13, x + 14, cy, C(0xe8f2fb), again ? "Press again" : lab);
            if (!soon && (unl || !strcmp(r.label, "Remap buttons"))) {   // Controller / Keyboard pages; Reset and Unlock ask twice
                ImGui::PushID(i);
                ImGui::SetCursorScreenPos(S(x, cy - 17));
                bool key = pressed && !mouse && focus && i == g_btnsel;   // (the row is the keyboard's stop, not its buttons)
                if (ImGui::InvisibleButton("b", ImVec2(w * k, 34 * k), ImGuiButtonFlags_EnableNav) || key) {
                    if (unl) { if (again) unlock_all(), g_unlock_at = 0; else g_unlock_at = ImGui::GetTime() + 3; }
                    else if (i < 2) g_remap = i == 0, g_cap = -1;
                    else if (again) input_remap_reset(0), input_remap_reset(1), g_reset_at = 0;
                    else g_reset_at = ImGui::GetTime() + 3;
                }
                if (focus && i == g_btnsel) ring(g_dl, B(x - 2, cy - 19, x + w + 2, cy + 19, 12), 2, C(g_ac));
                ImGui::PopID();
            }
            x -= 8;
        }
    } else if (r.type == CAPS) {                               // each suit swatch steps through the palette (texpack.c paints it)
        // the game's own suit colours first
        static const struct { const char *n, *key; unsigned own; } caps[] = {
            {"Alph", "suit_alph", 0x2091cd}, {"Brittany", "suit_brittany", 0xe65f73}, {"Charlie", "suit_charlie", 0x318d00},
            {"Olimar", "suit_olimar", 0xe64029}, {"Louie", "suit_louie", 0x005dcd}};
        static const unsigned pal[] = {0xe53935, 0xfb8c00, 0xfdd835, 0x43a047, 0x00acc1, 0x1e88e5, 0x8e24aa, 0xec407a, 0xf5f5f5, 0x303030};
        const int np = (int)(sizeof pal / sizeof *pal);
        if (dir) g_capsel = g_capsel + dir < 0 ? 0 : g_capsel + dir > 4 ? 4 : g_capsel + dir;   // Left / Right: the captain
        float x = xr;
        for (int i = 4; i >= 0; i--) {
            char v[16] = "";
            ini_get(caps[i].key, v, sizeof v);
            char *e;
            unsigned c = (unsigned)strtoul(v, &e, 16);
            if (strlen(v) != 6 || *e) c = caps[i].own;
            float w = fmaxf(26, tw(body(), 11, caps[i].n)), cx = x - w / 2;
            Box cb = B(cx - 13, cy - 21, cx + 13, cy + 5, 13);
            shadow(g_dl, cb, 0, 2, 5, 0, 0, .5f);
            g_dl->AddCircleFilled(S(cx, cy - 8), 15 * k, C(0xffffff, .85f));
            g_dl->AddCircleFilled(S(cx, cy - 8), 13 * k, C(c));
            text(body(), 11, cx - tw(body(), 11, caps[i].n) / 2, cy + 14, C(0xa9c2dc), caps[i].n);
            float mx = (io.MousePos.x - g_o.x) / k;
            bool hit = mouse ? fabsf(mx - cx) < 18 : pressed && i == g_capsel;   // a click on it, or Enter / A on the chosen one
            if (!soon && hit) {
                int at = -1;                                    // own -> palette -> own
                for (int j = 0; j < np; j++) if (pal[j] == c) at = j;
                auto near_own = [&](unsigned p) {               // (a step to a colour like the suit's own looks like nothing)
                    int d = 0;
                    for (int s = 0; s < 24; s += 8) d += abs((int)(p >> s & 255) - (int)(caps[i].own >> s & 255));
                    return d < 60;
                };
                int nx = at + 1;
                while (nx < np && near_own(pal[nx])) nx++;
                char nv[16];
                if (nx >= np) snprintf(nv, sizeof nv, "default");
                else snprintf(nv, sizeof nv, "%06x", pal[nx]);
                ini_set_note("Silly", caps[i].key, nv, "rrggbb or default (the game's own); read at start");
                rt_log("[menu] %s=%s\n", caps[i].key, nv);
                g_capsel = i;
            }
            if (focus && i == g_capsel) g_dl->AddCircle(S(cx, cy - 8), 17 * k, C(g_ac), 0, 2 * k);
            x -= w + 10;
        }
    }
    ImGui::PopItemFlag();
    ImGui::GetStyle().Alpha = sa;
    ImGui::PopID();
}

// the Cheats warning bar: 58 high from y
// "Open save manager": the launcher's Saves page (a running launcher is asked by a window message and comes forward),
// else the saves folder's path in the warning for a while
static char g_warn_say[360];
static double g_warn_until;
static void save_dir(char *full, size_t n) {   // the game's saves: the old build's user folder with --game, else the sandbox's
    char rel[300];
    if (g_user_save_dir) snprintf(rel, sizeof rel, "%s", g_user_save_dir);
    else snprintf(rel, sizeof rel, "%s\\save", g_sandbox_dir ? g_sandbox_dir : "build\\sandbox\\engine");
    if (!GetFullPathNameA(rel, (DWORD)n, full, NULL)) snprintf(full, n, "%s", rel);
}
// "Unlock all areas / missions" (after "Press again"): the save folder copied to <folder>_backup_<date> beside it
// first (nothing is unlocked if that fails), then gameopts_unlock; the result in the warning for a while
static void unlock_all(void) {
    char dir[300], bk[340];
    save_dir(dir, sizeof dir);
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(bk, sizeof bk, "%s_backup_%04d%02d%02d_%02d%02d%02d", dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::error_code e;
    std::filesystem::copy(dir, bk, std::filesystem::copy_options::recursive, e);
    const char *name = strrchr(bk, '\\') ? strrchr(bk, '\\') + 1 : bk;
    int r = e ? -1 : gameopts_unlock();
    if (r > 0) ach_casual("cheats");
    if (r < 0) snprintf(g_warn_say, sizeof g_warn_say, "Not unlocked: the save backup failed (%s).", e.message().c_str());
    else if (r == 0) snprintf(g_warn_say, sizeof g_warn_say, "Not unlocked: the game data isn't loaded yet. Backup: %s", name);
    else if (r & 2) snprintf(g_warn_say, sizeof g_warn_say, "Areas and missions unlocked; saved at the game's next save. Backup: %s", name);
    else snprintf(g_warn_say, sizeof g_warn_say, "Missions unlocked. Areas: load a Story file first. Backup: %s", name);
    rt_log("[menu] unlock all: %s\n", g_warn_say);
    g_warn_until = ImGui::GetTime() + 8;
}
static void open_saves(void) {
    static const UINT msg = RegisterWindowMessageA("KoppileShowSaves");
    HWND l = FindWindowA("KoppileLauncher", NULL);
    DWORD pid = 0;
    if (l) {
        GetWindowThreadProcessId(l, &pid);
        AllowSetForegroundWindow(pid);
        PostMessageA(l, msg, 0, 0);
        snprintf(g_warn_say, sizeof g_warn_say, "The launcher's Saves page is open.");
    } else {
        char full[300];
        save_dir(full, sizeof full);
        snprintf(g_warn_say, sizeof g_warn_say, "No launcher open. Saves: %s", full);
    }
    rt_log("[menu] open save manager: %s\n", g_warn_say);
    g_warn_until = ImGui::GetTime() + 8;
}
static void warn(const Row &r, float x0, float x1, float y) {
    Box wb = B(x0 + 4, y, x1 - 4, y + 58, 12);
    float cy = y + 29;
    flat(g_dl, wb, 0xffb03c, .1f);
    ring(g_dl, wb, 1.5f, C(0xffb03c, .55f));
    ImU32 ic = C(0xffb03c);
    float ix = x0 + 18, iy = cy - 10;
    strokes(g_dl, {12, 3, 22, 21, 2, 21, 12, 3}, ix, iy, 20 / 24.f, ic, 2.2f * 24 / 20);
    strokes(g_dl, {12, 10, 12, 15}, ix, iy, 20 / 24.f, ic, 2.2f * 24 / 20);
    g_dl->AddCircleFilled(S(ix + 12 * 20 / 24.f, iy + 18 * 20 / 24.f), 1.2f * g_k, ic);
    bool say = ImGui::GetTime() < g_warn_until;
    text(body(), say ? 12 : 14, ix + 20 + 12, cy, C(0xffe2b0), say ? g_warn_say : r.label);
    float w = tw(body(), 13, r.opts) + 28, bx = x1 - 4 - 14 - w;
    if (!(r.flags & SOON)) {                                   // the button: mouse, Enter / A when focused
        ImGui::PushID(r.label);
        ImGui::SetCursorScreenPos(S(bx, cy - 17));
        if (ImGui::InvisibleButton("act", ImVec2(w * g_k, 34 * g_k), ImGuiButtonFlags_EnableNav)) open_saves();
        if (ImGui::IsItemFocused()) ring(g_dl, B(bx - 2, cy - 19, bx + w + 2, cy + 19, 12), 2, C(g_ac));
        ImGui::PopID();
    }
    float sa = ImGui::GetStyle().Alpha;
    if (r.flags & SOON) soon_tag(bx - 10 - tw(body(), 10, "COMING SOON", 1) - 16, cy), ImGui::GetStyle().Alpha = sa * .4f;
    Box bb = B(bx, cy - 17, bx + w, cy + 17, 10);
    fill(g_dl, bb, [&](float px, float py) {
        ImVec4 c = over(V(0, .35f), V(0, .5f * inset(bb, px, py, 0, 1, 2)));
        return over(c, V(g_ac, .35f * inset(bb, px, py, 0, 0, 0, 1)));
    });
    text(body(), 13, bx + 14, cy, C(0xe8f2fb), r.opts);
    ImGui::GetStyle().Alpha = sa;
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
// After ImGui::Render: the background list from v0 is the device (moved and faded); the window lists and the
// foreground list's [fq0, fq1) (the glass over the screen: scanlines, glare, vignette) are the screen's content
// (squashed toward the screen's middle, brightened, then moved with the device); the rest of the foreground list (the
// CRT line, the frame's arc and the emblem) moves with the device. The dim before v0 only fades.
static struct { bool on; Anim a; int vdim, v0, c0, fq0, fq1; } g_fx;
static void apply_anim(void) {
    if (!g_fx.on) return;
    const Anim &a = g_fx.a;
    ImVec2 dc = S(640, 362), sc = S(640, 346);
    float s = .94f + .06f * a.dev, ty = 40 * (1 - a.dev) * g_k;
    auto dev = [&](ImVec2 p) { return ImVec2(dc.x + (p.x - dc.x) * s, dc.y + (p.y - dc.y) * s + ty); };
    ImDrawList *bg = ImGui::GetBackgroundDrawList(), *fg = ImGui::GetForegroundDrawList();
    for (ImDrawList *l : ImGui::GetDrawData()->CmdLists) {
        int v = l == bg ? g_fx.vdim : 0, c = l == bg ? g_fx.c0 : 0;
        for (; v < l->VtxBuffer.Size; v++) {
            ImDrawVert &x = l->VtxBuffer[v];
            if (l == bg && v < g_fx.v0) { x.col = col_scale(x.col, 1, a.dim); continue; }
            if ((l != bg && l != fg) || (l == fg && v >= g_fx.fq0 && v < g_fx.fq1))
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

// the glass over the screen's content: scanlines, the glare, the vignette (settings.html's .ks-scan, .ks-glare, .ks-vig)
static int clip_half(const ImVec2 *in, int n, ImVec2 *out, float a, float b, float c) {   // keep a x + b y + c >= 0
    int m = 0;
    for (int i = 0; i < n; i++) {
        ImVec2 p = in[i], q = in[(i + 1) % n];
        float dp = a * p.x + b * p.y + c, dq = a * q.x + b * q.y + c;
        if (dp >= 0) out[m++] = p;
        if ((dp >= 0) != (dq >= 0)) { float t = dp / (dp - dq); out[m++] = ImVec2(p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t); }
    }
    return m;
}
static void glass(ImDrawList *dl) {
    const Box sc = B(148, 78, 1132, 614, 24);
    // scanlines: 1 px of white at 2.5% every 3 px, shortened at the round corners
    ImU32 c = C(0xffffff, .025f);
    for (float y = 78; y < 614; y += 3) {
        float yc = y + .5f, d = yc - 78 < 24 ? 24 - (yc - 78) : 614 - yc < 24 ? 24 - (614 - yc) : 0, dx = 24 - sqrtf(fmaxf(576 - d * d, 0));
        dl->AddRectFilled(S(148 + dx, y), S(1132 - dx, y + 1), c);
    }
    // the glare: a box (-10%, -60%, 80% x 120% of the screen) turned -8 degrees, white 9% fading out at 55% along 115
    // degrees; cut to the screen's outline and to where it has faded
    const float cx = 148 + 295.2f, cy = 78, th = -8 * IM_PI / 180, ct = cosf(th), st = sinf(th);
    const float ux = 0.90631f, uy = 0.42262f, glen = 787.2f * ux + 643.2f * uy;   // linear-gradient(115deg)
    auto local = [&](float x, float y) { float dx = x - cx, dy = y - cy; return ImVec2(cx + dx * ct + dy * st, cy - dx * st + dy * ct); };
    auto tof = [&](ImVec2 p) { return ((p.x - cx) * ux + (p.y - cy) * uy) / glen + .5f; };
    static ImVec2 pa[1100], pb[1100];
    int n = 0;
    for (ImVec2 q : {ImVec2(-393.6f, -321.6f), ImVec2(393.6f, -321.6f), ImVec2(393.6f, 321.6f), ImVec2(-393.6f, 321.6f)})
        pa[n++] = ImVec2(cx + q.x * ct - q.y * st, cy + q.x * st + q.y * ct);
    // where it has faded (t = .55): in screen space, local = R(-th) (p - c) + c, so the line through it is turned too
    float a = ux * ct - uy * st, b = ux * st + uy * ct;      // (t grows along (a, b))
    n = clip_half(pa, n, pb, -a, -b, (a * cx + b * cy) + (.55f - .5f) * glen);
    Outline o = outline_of(sc);
    static ImVec2 so[1024];
    outline_at(sc, o, 0, so);
    ImVec2 *in = pb, *out = pa;
    for (int i = 0; i < o.n && n > 2 && n < 1000; i++) {   // (the outline runs clockwise on screen: inside is to the right)
        ImVec2 p = so[i], q = so[(i + 1) % o.n];
        n = clip_half(in, n, out, -(q.y - p.y), q.x - p.x, (q.y - p.y) * p.x - (q.x - p.x) * p.y);
        ImVec2 *t = in; in = out, out = t;
    }
    if (n > 2) {
        for (int i = 0; i < n; i++) out[i] = S(in[i].x, in[i].y);
        int v0 = dl->VtxBuffer.Size;
        dl->AddConvexPolyFilled(out, n, C(0xffffff));
        shade(dl, v0, [&](float x, float y) { return V(0xffffff, .09f * fmaxf(1 - tof(local(x, y)) / .55f, 0)); });
    }
    // the vignette: inset 0 0 80px rgba(0,0,0,.55)
    fill(dl, sc, [&](float x, float y) { return V(0, .55f * inset(sc, x, y, 0, 0, 80)); });
}

// the bright line across the screen's middle and its glowing centre
static void crt_line(ImDrawList *d, const Anim &a) {
    float k = g_k, hw = 492 * a.line_sx, y = 346;
    d->PushClipRect(S(148, 78), S(1132, 614), true);
    if (a.line > 0.003f) {
        Box lb = B(640 - hw, y - 1.5f, 640 + hw, y + 1.5f, 0);
        shadow(d, lb, 0, 0, 40, 0, g_ac, a.line * .8f);
        shadow(d, lb, 0, 0, 18, 0, 0xffffff, a.line * .8f);
        fill(d, lb, [&](float x, float) { return ramp((x - (640 - hw)) / (2 * hw), {{0, 0xffffff, 0}, {.2f, 0xffffff, a.line}, {.8f, 0xffffff, a.line}, {1, 0xffffff, 0}}); });
    }
    if (a.dot > 0.003f) {                                      // (radial gradient: white, accent at 40%, clear at 72%)
        unsigned ac2 = mix(g_ac, 0xffffff, 0.55f);
        d->AddEllipseFilled(S(640, y), ImVec2(50 * k, 9.4f * k), C(ac2, a.dot * 0.35f));
        d->AddEllipseFilled(S(640, y), ImVec2(28 * k, 5.2f * k), C(ac2, a.dot * 0.8f));
        d->AddEllipseFilled(S(640, y), ImVec2(12 * k, 2.4f * k), C(0xffffff, a.dot));
    }
    d->PopClipRect();
}

// The strawberry of art/icon-flat.svg (its 512-unit paths), size logical px wide with its top left at (x, y)
static void strawberry(ImDrawList *dl, float x, float y, float size, ImU32 shadow_col, float dy) {
    float u = size / 512;
    auto P = [&](float a, float b) { return S(x + a * u, y + b * u + dy); };
    auto body = [&](ImU32 col) {
        dl->PathLineTo(P(256, 150));
        dl->PathBezierCubicCurveTo(P(336, 136), P(432, 168), P(432, 254));
        dl->PathBezierCubicCurveTo(P(432, 356), P(330, 446), P(256, 478));
        dl->PathBezierCubicCurveTo(P(182, 446), P(80, 356), P(80, 254));
        dl->PathBezierCubicCurveTo(P(80, 168), P(176, 136), P(256, 150));
        dl->_Path.pop_back();                                  // (the end is the start)
        dl->PathFillConcave(col);
    };
    auto top = [&](ImU32 col) {
        const float lf[] = {256, 176, 176, 120, 228, 130, 204, 70, 256, 112, 308, 70, 284, 130, 336, 120};
        ImVec2 q[8];
        for (int i = 0; i < 8; i++) q[i] = P(lf[2 * i], lf[2 * i + 1]);
        dl->AddConcavePolyFilled(q, 8, col);
        dl->AddRectFilled(P(246, 40), P(266, 124), col, 10 * u * g_k);
    };
    if (shadow_col) { body(shadow_col), top(shadow_col); return; }
    body(C(0xe23c34));
    static const float seeds[][5] = {{180, 236, 9, 14, -18}, {256, 222, 9, 14, 0}, {332, 236, 9, 14, 18}, {148, 306, 9, 14, -22},
                                     {218, 300, 9, 14, -8}, {294, 300, 9, 14, 8}, {364, 306, 9, 14, 22}, {196, 370, 9, 14, -14},
                                     {256, 378, 9, 14, 0}, {316, 370, 9, 14, 14}, {256, 436, 8, 12, 0}};
    for (auto &s : seeds) dl->AddEllipseFilled(P(s[0], s[1]), ImVec2(s[2] * u * g_k, s[3] * u * g_k), C(0xffe3a3), s[4] * IM_PI / 180);
    top(C(0x3d9a46));
}

// The frame rising in an arc round the emblem (settings.html's SVG path: its 420..620 x 568..614 box here at +120, +20,
// arcs about the emblem's centre and two fillets of 10), the dark screen line along its top, then the emblem: a silver
// rim, the glossy centre in the accent's hue, the strawberry.
static void emblem(ImDrawList *dl) {
    const float ex = 640, ey = 650, R = 58.5f, fy = 605.5f, fr = 10, ly = 615.5f;
    float fx = ex - sqrtf((R + fr) * (R + fr) - (ey - fy) * (ey - fy));   // the left fillet's centre (587.92)
    float a = atan2f(ey - fy, ex - fx);                                   // towards the emblem's centre
    static ImVec2 p[160];
    int n = 0;
    auto arc = [&](float cx, float cy, float r, float a0, float a1, int segs) {
        for (int i = n ? 1 : 0; i <= segs; i++) {
            float t = a0 + (a1 - a0) * i / segs;
            p[n++] = S(cx + cosf(t) * r, cy + sinf(t) * r);
        }
    };
    p[n++] = S(540, ly);
    arc(fx, fy, fr, IM_PI / 2, a, 12);
    arc(ex, ey, R, IM_PI + a, 2 * IM_PI - a, 64);
    arc(2 * ex - fx, fy, fr, IM_PI - a, IM_PI / 2, 12);
    p[n++] = S(740, ly);
    int ns = n;
    p[n++] = S(740, 618), p[n++] = S(540, 618);
    dl->AddConcavePolyFilled(p, n, C(F.fc));
    dl->AddPolyline(p, ns, C(F.f5), 0, 3 * g_k);
    // the button
    float k = g_k;
    Box ob = B(ex - 38, ey - 38, ex + 38, ey + 38, 38);
    shadow(dl, ob, 0, 5, 10, 0, 0, .4f);
    dl->AddCircleFilled(S(ex, ey), 43 * k, C(0xffffff, .35f));
    dl->AddCircleFilled(S(ex, ey), 41 * k, C(F.f5));
    fill(dl, ob, [&](float x, float y) {
        return over(ramp((y - (ey - 38)) / 76, {{0, 0xffffff, 1}, {.45f, 0xe4eef1, 1}, {1, 0xb9ccd3, 1}}), V(0xffffff, .5f * inset(ob, x, y, 0, 2, 0)));
    });
    dl->AddCircleFilled(S(ex, ey), 31.5f * k, C(0x5f8f98));
    Box ib = B(ex - 30, ey - 30, ex + 30, ey + 30, 30);
    const float gx = ex - 30 + 25.2f, gy = ey - 30 + 18;   // radial-gradient(circle at 42% 30%), to the farthest corner
    fill(dl, ib, [&](float x, float y) {
        float d = sqrtf((x - gx) * (x - gx) + (y - gy) * (y - gy)) / 54.5f;
        ImVec4 c = ramp(d, {{0, F.e0, 1}, {.3f, F.e1, 1}, {.7f, F.e2, 1}, {1, F.e3, 1}});
        c = over(c, V(0xffffff, .6f * inset(ib, x, y, 0, 2, 3)));
        return over(c, V(0x003c3c, .45f * inset(ib, x, y, 0, -4, 7)));
    });
    int v0 = dl->VtxBuffer.Size;                               // the gloss: a 40 x 20 ellipse, white 65% fading down
    dl->AddEllipseFilled(S(ex, ey - 15), ImVec2(20 * k, 10 * k), C(0xffffff));
    shade(dl, v0, [&](float, float y) { return V(0xffffff, .65f * fminf(fmaxf(1 - (y - (ey - 25)) / 20, 0), 1)); });
    strawberry(dl, ex - 21, ey - 21, 42, C(0x003232, .45f), 2);
    strawberry(dl, ex - 21, ey - 21, 42, 0, 0);
}

// the panel's rows: settings.html's .ks-scroll (padding 10 18 16; margins collapse as CSS's do)
// a Remap buttons page: Back, then every action with what it's bound to; choosing one waits for the press
static float remap_page(float x0, float x1, float y) {
    int pad = g_remap;
    if (g_cap >= 0 && ImGui::GetTime() > g_cap_at + 6) g_cap = -1;
    char txt[128];
    ImGui::SetCursorScreenPos(S(x0 + 4, y));
    float bw = tw(body(), 13, "< Back") + 28;
    Box bb = B(x0 + 4, y, x0 + 4 + bw, y + 34, 10);
    flat(g_dl, bb, 0, .35f);
    text(body(), 13, x0 + 18, y + 17, C(0xe8f2fb), "< Back");
    if (ImGui::InvisibleButton("remap_back", ImVec2(bw * g_k, 34 * g_k), ImGuiButtonFlags_EnableNav)) g_remap = -1, g_cap = -1, g_refocus = 1;
    if (ImGui::IsItemFocused()) ring(g_dl, B(x0 + 2, y - 2, x0 + 6 + bw, y + 36, 12), 2, C(g_ac));
    text(body(), 13, x0 + 4 + bw + 16, y + 17, C(0xa9c2dc),
         pad ? "Controller: choose an action, then press a pad button. Escape cancels."
             : "Keyboard and mouse: choose an action, then press a key or mouse button. Escape cancels.");
    y += 46;
    for (int t = 0; t < input_remap_count(pad); t++) {
        float cy = y + 19;
        ImGui::PushID(t);
        ImGui::SetCursorScreenPos(S(x0, y));
        if (ImGui::InvisibleButton("t", ImVec2((x1 - x0) * g_k, 38 * g_k), ImGuiButtonFlags_EnableNav))
            g_cap = t, g_cap_at = ImGui::GetTime();
        bool focus = ImGui::IsItemFocused() || ImGui::IsItemHovered();
        Box rb = B(x0, y, x1, y + 38, 10);
        if (focus) flat(g_dl, rb, g_ac, .14f);
        text(body(), 15, x0 + 14, cy, C(0xe8f2fb), input_remap_name(t));
        if (g_cap == t) snprintf(txt, sizeof txt, "%s", pad ? "Press a pad button..." : "Press a key...");
        else input_remap_text(pad, t, txt, sizeof txt);
        text(body(), 14, x1 - 14 - tw(body(), 14, txt), cy, C(g_cap == t ? g_ac : 0xa9c2dc), txt);
        ImGui::PopID();
        y += 40;
    }
    return y;
}

static void rows(const Tab &tb, bool open) {
    ImVec2 c0 = ImGui::GetCursorScreenPos();
    float x0 = 194, x1 = 1086, y = LY(c0.y) + 10, m = 0;
    if (tb.rows != CONTROL_ROWS || !open) g_remap = -1, g_cap = -1;
    if (g_remap >= 0) {
        y = remap_page(x0, x1, y);
        ImGui::SetCursorScreenPos(S(x0, y + 16));
        ImGui::Dummy(ImVec2(1, 1));
        return;
    }
    // another tab: focus its first row; opened again on the same tab: the row last used there
    static uint64_t opened_at;
    static int last_tab = -1;
    static const Row *used[16];
    bool want_first = open && (g_anim_at != opened_at || g_tab != last_tab);
    const Row *back = want_first && g_tab == last_tab && g_tab < 16 ? used[g_tab] : NULL;
    if (open) opened_at = g_anim_at, last_tab = g_tab;
    g_row_focused = NULL;
    for (int i = 0; i < tb.n && back; i++) if (&tb.rows[i] == back) want_first = false;
    for (int i = 0; i < tb.n; i++) {
        const Row &r = tb.rows[i];
        if (r.type == HEAD) {
            y += fmaxf(m, 14);
            float cy = y + 8;
            char up[64];
            snprintf(up, sizeof up, "%s", r.label);
            for (char *p = up; *p; p++) *p = (char)toupper((unsigned char)*p);   // (text-transform: uppercase)
            text(body(), 12, x0 + 4, cy, C(g_ac), up, 1.6f);
            float lx = x0 + 4 + tw(body(), 12, up, 1.6f) + 10;
            Box lb = B(lx, cy - .5f, x1 - 4, cy + .5f, 0);
            fill(g_dl, lb, [&](float x, float) { return V(g_ac, .35f * (1 - (x - lx) / (x1 - 4 - lx))); });
            y += 16, m = 6;
        } else if (r.type == WARN) {
            y += fmaxf(m, 8);
            warn(r, x0, x1, y);
            y += 58, m = 6;
        } else {
            y += fmaxf(m, 2);
            row(r, x0, x1, y, want_first || &r == back);
            want_first = false;
            y += 50, m = 2;
        }
    }
    if (open && g_row_focused && g_tab < 16) used[g_tab] = g_row_focused;
    if (tb.note) {
        y += fmaxf(m, 12);
        int lines = 1;
        for (const char *p = tb.note; *p; p++) lines += *p == '\n';
        g_dl->AddText(body(), 12 * g_em_body * g_k, S(x0 + 6, y), C(0x7f9bbb), tb.note);
        y += 12 * g_em_body * lines, m = 2;
    }
    ImGui::SetCursorScreenPos(S(x0, y + m + 16 - 1));
    ImGui::Dummy(ImVec2(1, 1));                                // (the scroll height)
}

static void draw_menu(bool open, float t) {
    ImGuiIO &io = ImGui::GetIO();
    ImVec2 ds = io.DisplaySize;
    g_k = ds.x / 1280 < ds.y / 720 ? ds.x / 1280 : ds.y / 720;
    g_o = ImVec2((ds.x - 1280 * g_k) / 2, (ds.y - 720 * g_k) / 2);
    if (!open && GImGui->OpenPopupStack.Size) ImGui::ClosePopupToLevel(0, false);   // (closing: a list or the picker goes; the picker saves. It reads the stack: never when empty)
    F = ui_frame_colours(ui_accent());
    g_tab = (g_tab + (int)InterlockedExchange(&g_tab_step, 0) + NT * 8) % NT;
    g_fx.a = anim(open, t);
    g_fx.on = open ? t < OPEN_S : true;
    // the dimmed game and the device on the background list (over the F7 overlay), so they don't squash with the content
    ImDrawList *bg = ImGui::GetBackgroundDrawList(), *fg = ImGui::GetForegroundDrawList();
    g_fx.vdim = bg->VtxBuffer.Size;
    bg->AddRectFilled(ImVec2(0, 0), ds, C(0x040806, 0.45f));
    g_fx.v0 = bg->VtxBuffer.Size;
    bg->AddDrawCmd();                                          // (the device's own commands: their clip rects move)
    g_fx.c0 = bg->CmdBuffer.Size - 1;
    device(bg);
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ds);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_NavCursor, 0);              // (the design's own focus looks instead)
    ImGui::Begin("##settings", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
    g_dl = ImGui::GetWindowDrawList();
    grid(g_dl);
    banner();
    tabs();
    float k = g_k;
    Box pb = B(176, 182, 1104, 556, 16);
    shadow(g_dl, pb, 0, 10, 30, 0, 0, .35f);
    fill(g_dl, pb, [&](float x, float y) {
        return over(lerp4(V(0x09192e, .92f), V(0x061222, .92f), (y - 182) / 374), V(0xffffff, .05f * inset(pb, x, y, 0, 1, 0)));
    });
    footer();
    const Tab &tb = TABS[g_tab];
    if (tb.rows) {
        ImGui::SetCursorScreenPos(S(176, 182));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 6 * k), ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 3 * k);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, 0), ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, C(g_ac, 0.7f));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, C(g_ac)), ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, C(g_ac));
        ImGui::PushStyleColor(ImGuiCol_PopupBg, C(0x0c2340, .98f)), ImGui::PushStyleColor(ImGuiCol_Header, C(g_ac, .14f));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, C(g_ac, .25f)), ImGui::PushStyleColor(ImGuiCol_HeaderActive, C(g_ac, .35f));
        ImGui::PushStyleColor(ImGuiCol_Border, C(g_ac, .3f)), ImGui::PushStyleColor(ImGuiCol_Text, C(0xe8f2fb));
        ImGui::BeginChild("rows", ImVec2(928 * k, 374 * k), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
        g_dl = ImGui::GetWindowDrawList();
        rows(tb, open);
        // the bottom 28 px fade out (the design's mask), then the panel's outline over everything
        g_dl->PushClipRect(S(176, 182), S(1104, 556), false);
        Box fb = {176, 528, 1104, 556, {0, 0, 16, 16}};
        fill(g_dl, fb, [&](float, float y) { return V(0x061223, (y - 528) / 28); });
        ring(g_dl, pb, 1.5f, C(g_ac, .35f));
        g_dl->PopClipRect();
        ImGui::EndChild();
        ImGui::PopStyleColor(10);
        ImGui::PopStyleVar(2);
    } else {
        extras();
        ring(g_dl, pb, 1.5f, C(g_ac, .35f));
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    // over everything: the glass (squashed with the content), the CRT line, the frame's arc and the emblem
    g_fx.fq0 = fg->VtxBuffer.Size;
    fg->PushClipRect(S(148, 78), S(1132, 614), true);
    glass(fg);
    fg->PopClipRect();
    g_fx.fq1 = fg->VtxBuffer.Size;
    if (g_fx.on) crt_line(fg, g_fx.a);
    emblem(fg);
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
    g_em_body = ui_em_ratio(menu_font_body), g_em_head = ui_em_ratio(menu_font_head);
    bake_fonts(1, 1);                                             // (again at the window's scale: ui_draw)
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

// Remap buttons waiting for a press: the next key, mouse button or wheel (keyboard page) or pad button / trigger
// (controller page) is the new binding; nothing else sees it. Escape cancels.
static int remap_event(const SDL_Event *e) {
    int t = g_cap;
    if (t < 0 || !g_open) return 0;
    const char *name = NULL;
    if (e->type == SDL_EVENT_KEY_DOWN) {
        if (e->key.repeat) return 1;
        if (e->key.key == SDLK_ESCAPE) { g_cap = -1; return 1; }
        if (g_remap == 0) name = input_remap_key_down();
    } else if (g_remap == 0 && e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        static const char *const mb[] = {NULL, "MouseLeft", "MouseMiddle", "MouseRight", "Mouse4", "Mouse5"};
        name = e->button.button < 6 ? mb[e->button.button] : NULL;
    } else if (g_remap == 0 && e->type == SDL_EVENT_MOUSE_WHEEL && e->wheel.y)
        name = e->wheel.y > 0 ? "WheelUp" : "WheelDown";
    else if (g_remap == 1 && e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        static const char *const pb[] = {"South", "East", "West", "North", "Back", NULL, "Start", "LStick", "RStick",
                                         "LB", "RB", "Up", "Down", "Left", "Right"};
        name = e->gbutton.button < 15 ? pb[e->gbutton.button] : NULL;
    } else if (g_remap == 1 && e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e->gaxis.value > 16000 &&
               (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || e->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
        name = e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? "LT" : "RT";
    else return 0;                                             // (releases go on: ImGui saw the press that chose the action)
    if (!name) return 1;
    if (g_remap == 1) input_remap_pad(t, name);
    else input_remap_key(t, name);
    g_cap = -1;
    return 1;
}

extern "C" int ui_event(const SDL_Event *e) {
    if (!g_ctx) return 0;
    if (remap_event(e)) return 1;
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
        if (k == ImGuiKey_Escape && down && g_remap >= 0) g_remap = -1, g_cap = -1, g_refocus = 1;   // Back: a remap page to its list
        else if (k == ImGuiKey_Escape && down && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) set_open(0);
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
        if (e->key.key == SDLK_ESCAPE && g_remap >= 0) g_remap = -1, g_cap = -1, g_refocus = 1;   // Back: a remap page to its list
        else set_open(!g_open);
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

// KOPPILE_TEST_SET="<s>:<key>=<value>;..." (tests): at <s> seconds after the first present, the setting changed as a
// click in the F1 menu changes it (put, on this thread)
static void test_set(void) {
    static const char *next = getenv("KOPPILE_TEST_SET");
    static Uint64 t0 = SDL_GetTicksNS();
    while (next && *next && (SDL_GetTicksNS() - t0) / 1e9 >= atof(next)) {
        const char *c = strchr(next, ':'), *end = strchr(next, ';');
        size_t len = end ? (size_t)(end - next) : strlen(next);
        char kv[128] = "";
        if (c && c < next + len && (size_t)(next + len - c - 1) < sizeof kv) memcpy(kv, c + 1, (size_t)(next + len - c - 1));
        next = end ? end + 1 : "";
        char *eq = strchr(kv, '=');
        if (!strcmp(kv, "shot")) { rt_log("[test] screenshot\n"); render_screenshot(); continue; }   // (F3's)
        if (!eq) continue;
        *eq = 0;
        const Row *row = NULL;
        for (int i = 0; i < NT && !row; i++)
            for (int j = 0; j < TABS[i].n && !row; j++) if (TABS[i].rows[j].key && !strcmp(TABS[i].rows[j].key, kv)) row = &TABS[i].rows[j];
        if (row) put(*row, eq + 1);
        else rt_log("[test] no menu row for %s\n", kv);
    }
}
extern "C" VkImageLayout ui_draw(VkCommandBuffer cb, const GfxTarget *t) {
    test_set();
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
    float ko = overlay_mode() ? overlay_k((float)t->height) : g_baked_o;
    if (fabsf(ks - g_baked) > 0.01f || fabsf(ko - g_baked_o) > 0.01f) {   // (a new window or overlay size: the fonts made again)
        bake_fonts(ks, ko);
        ImGui_ImplVulkan_CreateFontsTexture();
    }
    ImGui::GetIO().FontGlobalScale = 13 / 15.f;                // (ImGui's own text, the lists and the picker: 13 px)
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
