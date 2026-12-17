// Copyright (c) 2026 Koppile contributors (MIT).
// The F7 performance overlay (design: docs/settings/fps-overlay.html), drawn with the menu's Dear ImGui context.
// Koppile.ini [Performance overlay]: show_fps 0 off / 1 compact / 2 detailed (F7 cycles and saves it), overlay_corner
// 0-3 (top left, top right, bottom left, bottom right), overlay_size 75-150 (%), overlay_opacity 40-100 (%).
// FPS counts true frames when the driver tells when images reach the screen (gfx.c, present wait): distinct images
// shown a second (not ones replaced before a refresh, not the same picture again, not smoothing's in-betweens that
// blend nothing); "real N" is the game's own frames a second with Motion smoothing; red under 97% of the target.
// Detailed: FPS, 1% and 0.1% lows (last 10 s), the frame-time graph against the target (60 / the game's present
// interval), where a frame's time went (Game: the presenting thread's busy time minus recording; Graphics: recording
// the game's command lists; GPU: timestamps around the frame's commands), and this PC: CPU % (GetSystemTimes), GPU %
// (the 3D engines' "GPU Engine" counters), the engine's VRAM (DXGI, against the adapter's budget) and RAM in use.
// Frame times are taken on the renderer's thread (ui_frame_times); the PC numbers on a small thread, only while the
// detailed view is showing.
// The look (v2): the accent frame round a navy screen (menu.cpp's ui_overlay_shell), DotGothic16 for numbers and
// Silkscreen for labels (SIL OFL 1.1, ui/fonts/), each made at the size it is drawn at.
#include <windows.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <float.h>
#include <math.h>
#include <string.h>
#include "imgui.h"
#include "overlay.h"

extern "C" {
void rt_log(const char *fmt, ...);
int ini_get(const char *key, char *out, size_t n);
int ini_set(const char *section, const char *key, const char *value);
extern volatile int g_present_interval;     // nvn/exec.c
extern volatile int g_pace_hz;              // patch.c: 60, 120 with legacy 120 FPS
extern volatile int g_image_hz;             // nvn/exec.c: images a second aimed at with frame_mode=interp (the display), else 0
extern volatile double g_pace_wait_ms;
extern volatile uint64_t g_game_frames;      // nvn/exec.c: the game's own frames (smoothing's in-betweens not counted)
extern volatile int g_true_frames;           // gfx.c: 1 when the screen's own timing is known (present wait)
}

static double now_ms(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static int ini_int(const char *key, int def, int lo, int hi) {
    char v[32];
    int x = ini_get(key, v, sizeof v) ? atoi(v) : def;
    return x < lo ? lo : x > hi ? hi : x;
}

int overlay_mode(void) { return ini_int("show_fps", 0, 0, 2); }

void overlay_cycle(void) {
    char b[4];
    snprintf(b, sizeof b, "%d", (overlay_mode() + 1) % 3);
    ini_set("Performance overlay", "show_fps", b);
    rt_log("[overlay] show_fps=%s\n", b);
}

// ---- frames (renderer thread only)
enum { N = 1024 };
static double g_t[N], g_busy[N], g_rec[N], g_gpu[N];
static unsigned g_n;

extern "C" void ui_frame_times(double record_ms, double gpu_ms) {
    unsigned i = g_n % N;
    g_t[i] = now_ms();
    g_busy[i] = g_n ? g_t[i] - g_t[(g_n - 1) % N] - g_pace_wait_ms : 0;   // (the last pace wait is in this interval)
    g_rec[i] = record_ms;
    g_gpu[i] = gpu_ms;
    g_n++;
}

// (gfx.c's waiter thread) a distinct image reached the screen at t_ms: what FPS and the lows count when known
static double g_d[N];
static volatile unsigned g_dn;
extern "C" void ui_display_time(double t_ms) {
    g_d[g_dn % N] = t_ms;
    MemoryBarrier();
    g_dn = g_dn + 1;
}

static int cmp_desc(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? 1 : x > y ? -1 : 0;
}

struct Stats { int fps, real, low1, low01, target; double game, gfx, gpu, last; float graph[240]; int ngraph; };

// the numbers shown, from the frames so far (recomputed 4 times a second so they can be read)
static void compute(Stats &s) {
    s.target = g_image_hz ? g_image_hz : g_pace_hz / g_present_interval;   // (smoothing: its in-betweens count too)
    // what FPS and the lows count: distinct images by when the screen showed them (gfx.c's true frames) when the
    // driver tells, else when each image was handed to the window
    const double *T = g_true_frames ? g_d : g_t;
    unsigned TN = g_true_frames ? g_dn : g_n, have = TN < N ? TN : N;
    if (have < 2 || g_n < 2) return;
    double now = T[(TN - 1) % N], wall = now_ms();
    // (no new image for a while: the rate falls, not frozen; the newest image on screen is up to a few frames behind
    // the one being drawn, 70+ ms at 30)
    if (wall - now > 250) now = wall - 250;
    static double iv[N];
    int k = 0, last1 = 0, n1 = 0;
    double busy = 0, rec = 0, gpu = 0;
    for (unsigned j = 1; j < have; j++) {                      // newest first
        unsigned i = (TN - j) % N;
        if (now - T[i] > 10000) break;
        iv[k++] = T[i] - T[(i + N - 1) % N];
        if (now - T[i] < 1000) last1++;
    }
    double tn = g_t[(g_n - 1) % N];
    for (unsigned j = 1; j < (g_n < N ? g_n : N); j++) {       // where the time of the presents in the last second went
        unsigned i = (g_n - j) % N;
        if (tn - g_t[i] >= 1000) break;
        n1++, busy += g_busy[i], rec += g_rec[i], gpu += g_gpu[i];
    }
    if (!k) return;
    s.last = iv[0];
    s.ngraph = k < s.target * 2 ? k : s.target * 2;
    if (s.ngraph > 240) s.ngraph = 240;
    for (int j = 0; j < s.ngraph; j++) s.graph[j] = (float)iv[s.ngraph - 1 - j];   // oldest first
    // images shown a second: the intervals ending in the last second over the time they span (not clamped to the
    // target: a 144 Hz target the PC doesn't reach shows what it does reach)
    double span = now - T[(TN - last1 - 1) % N];
    s.fps = last1 && span > 0 ? (int)(last1 * 1000.0 / span + 0.5) : 0;
    if (n1) s.game = (busy - rec) / n1, s.gfx = rec / n1, s.gpu = gpu / n1;
    if (s.game < 0) s.game = 0;
    qsort(iv, k, sizeof iv[0], cmp_desc);
    s.low1 = (int)(1000.0 / iv[k / 100] + 0.5);
    s.low01 = (int)(1000.0 / iv[k / 1000] + 0.5);
    if (s.low1 > s.fps) s.low1 = s.fps;                         // (a lone short interval isn't a better low)
    if (s.low01 > s.low1) s.low01 = s.low1;
    // the game's own frames a second, from its frame counter once a second (shown only when smoothing adds images)
    static double t0;
    static uint64_t f0;
    uint64_t f = g_game_frames;
    if (!t0) t0 = now, f0 = f;
    else if (now - t0 >= 1000) s.real = (int)((f - f0) * 1000.0 / (now - t0) + 0.5), t0 = now, f0 = f;
}

// ---- this PC (sampler thread)
static volatile int g_pc_wanted;
static volatile double g_cpu = -1, g_gpu_pct = -1, g_vram = -1, g_vram_budget = -1, g_ram = -1, g_ram_total = -1;

typedef PDH_STATUS(WINAPI *PdhOpen)(LPCWSTR, DWORD_PTR, PDH_HQUERY *);
typedef PDH_STATUS(WINAPI *PdhAdd)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *);
typedef PDH_STATUS(WINAPI *PdhCollect)(PDH_HQUERY);
typedef PDH_STATUS(WINAPI *PdhArray)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);

static DWORD WINAPI pc_thread(void *) {
    HMODULE pdh = LoadLibraryA("pdh.dll");
    PdhCollect collect = pdh ? (PdhCollect)(void *)GetProcAddress(pdh, "PdhCollectQueryData") : NULL;
    PdhArray array = pdh ? (PdhArray)(void *)GetProcAddress(pdh, "PdhGetFormattedCounterArrayW") : NULL;
    PdhOpen open = pdh ? (PdhOpen)(void *)GetProcAddress(pdh, "PdhOpenQueryW") : NULL;
    PdhAdd add = pdh ? (PdhAdd)(void *)GetProcAddress(pdh, "PdhAddEnglishCounterW") : NULL;
    PDH_HQUERY q = NULL;
    PDH_HCOUNTER c3d = NULL;
    if (open && add && collect && array && open(NULL, 0, &q) == ERROR_SUCCESS &&
        add(q, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &c3d) != ERROR_SUCCESS)
        c3d = NULL;
    if (!c3d) rt_log("[overlay] no GPU Engine counters: GPU %% not shown\n");
    IDXGIFactory1 *fac = NULL;
    HMODULE dxgi = LoadLibraryA("dxgi.dll");
    typedef HRESULT(WINAPI * MakeFactory)(REFIID, void **);
    MakeFactory mk = dxgi ? (MakeFactory)(void *)GetProcAddress(dxgi, "CreateDXGIFactory1") : NULL;
    if (!mk || FAILED(mk(__uuidof(IDXGIFactory1), (void **)&fac))) fac = NULL;
    uint64_t idle0 = 0, total0 = 0;
    static PDH_FMT_COUNTERVALUE_ITEM_W items[1 << 15];          // (the instance names are stored in it too)
    for (;;) {
        Sleep(250);
        if (!g_pc_wanted) continue;
        FILETIME fi, fk, fu;                                   // CPU: all cores, busy share since the last sample
        if (GetSystemTimes(&fi, &fk, &fu)) {
            uint64_t i = ((uint64_t)fi.dwHighDateTime << 32) | fi.dwLowDateTime;
            uint64_t t = (((uint64_t)fk.dwHighDateTime << 32) | fk.dwLowDateTime) + (((uint64_t)fu.dwHighDateTime << 32) | fu.dwLowDateTime);
            if (total0 && t > total0) g_cpu = 100.0 * (1.0 - (double)(i - idle0) / (double)(t - total0));
            idle0 = i, total0 = t;
        }
        MEMORYSTATUSEX ms = {sizeof ms};
        if (GlobalMemoryStatusEx(&ms)) g_ram = (double)(ms.ullTotalPhys - ms.ullAvailPhys), g_ram_total = (double)ms.ullTotalPhys;
        if (c3d && collect(q) == ERROR_SUCCESS) {              // (a rate: the first collect has nothing to compare with)
            DWORD bytes = sizeof items, n = 0;
            if (array(c3d, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &n, items) == ERROR_SUCCESS) {
                double sum = 0;
                for (DWORD j = 0; j < n; j++) if (items[j].FmtValue.CStatus == ERROR_SUCCESS) sum += items[j].FmtValue.doubleValue;
                g_gpu_pct = sum > 100 ? 100 : sum;
            }
        }
        if (fac) {                                             // VRAM: the adapter this process uses (the one with usage)
            IDXGIAdapter1 *a;
            double use = 0, budget = -1;
            for (UINT j = 0; fac->EnumAdapters1(j, &a) == S_OK; j++) {
                IDXGIAdapter3 *a3;
                if (SUCCEEDED(a->QueryInterface(__uuidof(IDXGIAdapter3), (void **)&a3))) {
                    DXGI_QUERY_VIDEO_MEMORY_INFO mi;
                    if (SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mi)) && (double)mi.CurrentUsage > use)
                        use = (double)mi.CurrentUsage, budget = (double)mi.Budget;
                    a3->Release();
                }
                a->Release();
            }
            g_vram = use, g_vram_budget = budget;
        }
    }
}

// ---- fonts: every number in DotGothic16, every label in Silkscreen, each size made for the overlay's scale
#pragma clang diagnostic ignored "-Wc23-extensions"   // (#embed: C23, a Clang extension in C++)
static const unsigned char DOT[] = {
#embed "fonts/DotGothic16-Regular.ttf"
};
static const unsigned char SILK[] = {
#embed "fonts/Silkscreen-Regular.ttf"
};
static const unsigned char SILKB[] = {
#embed "fonts/Silkscreen-Bold.ttf"
};
enum { N46, N30, N16, N14, N13, L11, L105, L9, H10, NF };
static const struct { float px; const unsigned char *ttf; int size; int digits; } FONT[NF] = {
    {46, DOT, sizeof DOT, 1}, {30, DOT, sizeof DOT, 1}, {16, DOT, sizeof DOT, 2}, {14, DOT, sizeof DOT, 2},
    {13, DOT, sizeof DOT, 2}, {11, SILK, sizeof SILK, 0}, {10.5f, SILK, sizeof SILK, 0}, {9, SILK, sizeof SILK, 0},
    {10, SILKB, sizeof SILKB, 0}};
static ImFont *g_f[NF];
static float g_em[NF];                                         // ImGui size / CSS size

float overlay_k(float display_h) { return display_h / 720 * ini_int("overlay_size", 100, 75, 150) / 100.f; }

void overlay_fonts(float k) {
    // (DotGothic16 is a Japanese font: only the characters drawn, so the atlas stays small at 4K)
    static const ImWchar digits[] = {0x20, 0x20, 0x2D, 0x39, 0};
    static const ImWchar nums[] = {0x20, 0x20, 0x25, 0x25, 0x2D, 0x39, 0x42, 0x42, 0x47, 0x47, 0x6D, 0x6D, 0x73, 0x73, 0};
    static const ImWchar ascii[] = {0x20, 0x7E, 0};
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;                           // (static arrays)
    for (int i = 0; i < NF; i++) {
        g_em[i] = ui_em_ratio(FONT[i].ttf);
        g_f[i] = ImGui::GetIO().Fonts->AddFontFromMemoryTTF((void *)FONT[i].ttf, FONT[i].size, fmaxf(FONT[i].px * g_em[i] * k, 6),
                                                            &fc, FONT[i].digits == 1 ? digits : FONT[i].digits ? nums : ascii);
    }
}

// ---- drawing (inside the menu's ImGui frame): docs/settings/fps-overlay.html, its pixels (at 1280x720) times k.
// Positions are the page's own (its boxes measured in a browser), from the overlay's top left.
static ImU32 col(unsigned c, float a = 1) { return ImGui::GetColorU32(ImVec4(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, a)); }
enum : unsigned { SOFT = 0x8fb0cf, LABEL = 0xcfe0f0, WHITE = 0xffffff, CHIP = 0xe8f2fb, SLOW = 0xffa23a };

static float g_k;                                              // window pixels per design pixel
static ImDrawList *g_dl;
static ImVec2 g_o;                                             // the overlay's top left
static float X(float x) { return g_o.x + x * g_k; }
static float Y(float y) { return g_o.y + y * g_k; }
static float fpx(int f) { return FONT[f].px * g_em[f] * g_k; } // ImGui size in window pixels
static float tw(int f, const char *s, float ls = 0) {          // design width; CSS letter-spacing (em) after every letter
    return (g_f[f]->CalcTextSizeA(fpx(f), FLT_MAX, 0, s).x + ls * FONT[f].px * g_k * (float)strlen(s)) / g_k;
}
// text whose line box is centred at cy (CSS centres the font's content area in it); x is its left, or right with right
static void text(int f, float x, float cy, ImU32 c, const char *s, int right = 0, float ls = 0, float dx = 0, float dy = 0) {
    float sz = fpx(f);
    ImVec2 p(floorf(X(right ? x - tw(f, s, ls) : x) + dx + .5f), floorf(Y(cy) - sz / 2 + dy + .5f));
    if (!ls) { g_dl->AddText(g_f[f], sz, p, c, s); return; }
    for (const char *q = s; *q; q++) {
        g_dl->AddText(g_f[f], sz, p, c, q, q + 1);
        p.x += g_f[f]->CalcTextSizeA(sz, FLT_MAX, 0, q, q + 1).x + ls * FONT[f].px * g_k;
    }
}
// the baseline's distance below the line box's centre (design pixels): to line up text of two sizes (flex baseline)
static float base(int f) { return (g_f[f]->Ascent / g_f[f]->FontSize - .5f) * FONT[f].px * g_em[f]; }
// the big FPS number with its glow (text-shadow 0 0 10px currentColor)
static void glow_text(int f, float x, float cy, unsigned c, const char *s) {
    static const float D[8][2] = {{1, 0}, {.71f, .71f}, {0, 1}, {-.71f, .71f}, {-1, 0}, {-.71f, -.71f}, {0, -1}, {.71f, -.71f}};
    for (int ring = 2; ring >= 1; ring--)
        for (auto &d : D) text(f, x, cy, col(c, ring == 2 ? .05f : .09f), s, 0, -.01f, d[0] * ring * 3 * g_k, d[1] * ring * 3 * g_k);
    text(f, x, cy, col(c), s, 0, -.01f);
}
// a 14-segment LCD meter: lit segments in the row's colour with a faint glow, unlit ones dim
static void meter(float x, float y, double frac, unsigned c) {
    const float w = 128, h = 9, gap = 2, sw = (w - 13 * gap) / 14;
    int lit = (int)lround((frac < 0 ? 0 : frac > 1 ? 1 : frac) * 14);
    if (lit) {
        float x1 = x + lit * (sw + gap) - gap;
        g_dl->AddRectFilled(ImVec2(X(x - 2), Y(y - 2)), ImVec2(X(x1 + 2), Y(y + h + 2)), col(c, .08f), 4 * g_k);
        g_dl->AddRectFilled(ImVec2(X(x - 1), Y(y - 1)), ImVec2(X(x1 + 1), Y(y + h + 1)), col(c, .14f), 3 * g_k);
    }
    for (int i = 0; i < 14; i++) {
        float x0 = x + i * (sw + gap);
        g_dl->AddRectFilled(ImVec2(X(x0), Y(y)), ImVec2(X(x0 + sw), Y(y + h)), i < lit ? col(c) : col(WHITE, .07f), 2 * g_k);
    }
}
// a section heading: KOPPILE, then a line fading out
static void section(float cy, const char *name, unsigned ac) {
    text(H10, 18, cy, col(ac), name, 0, .08f);
    float x = 18 + tw(H10, name, .08f) + 8;
    g_dl->AddRectFilledMultiColor(ImVec2(X(x), Y(cy - .5f)), ImVec2(X(282), Y(cy + .5f)), col(ac, .45f), col(ac, 0), col(ac, 0), col(ac, .45f));
}
// a row (19 px): label, meter, value on the right
static void row(float y, const char *label, const char *value, double frac, unsigned c) {
    text(L105, 18, y + 10, col(LABEL), label);
    meter(88, y + 5.5f, frac, c);
    text(N14, 282, y + 10, col(WHITE), value, 1);
}

// The shell (its shaded shapes are the costly part) only changes with its size, place, accent and opacity: drawn
// once, its vertices kept and copied on the next frames.
static void shell(float W, float H, unsigned ac, float alpha) {
    static ImVector<ImDrawVert> vtx;
    static ImVector<ImDrawIdx> idx;
    static float key[8];
    ImVec2 uv = ImGui::GetFontTexUvWhitePixel();                 // (the fonts made again: a new atlas)
    float now[8] = {g_o.x, g_o.y, g_k, W, H, (float)ac, alpha, uv.x * 4096 + uv.y};
    bool fits = sizeof(ImDrawIdx) > 2 || g_dl->_VtxCurrentIdx + (unsigned)vtx.Size <= 0xFFFF;
    if (vtx.Size && fits && !memcmp(now, key, sizeof key)) {
        g_dl->PrimReserve(idx.Size, vtx.Size);
        unsigned base = g_dl->_VtxCurrentIdx;
        memcpy(g_dl->_VtxWritePtr, vtx.Data, vtx.Size * sizeof vtx[0]);
        g_dl->_VtxWritePtr += vtx.Size;
        for (ImDrawIdx i : idx) *g_dl->_IdxWritePtr++ = (ImDrawIdx)(base + i);
        g_dl->_VtxCurrentIdx += vtx.Size;
        return;
    }
    int v0 = g_dl->VtxBuffer.Size, i0 = g_dl->IdxBuffer.Size;
    unsigned base = g_dl->_VtxCurrentIdx;
    ui_overlay_shell(g_o, g_k, W, H, H < 100);
    vtx.resize(g_dl->VtxBuffer.Size - v0), idx.resize(g_dl->IdxBuffer.Size - i0);
    memcpy(vtx.Data, g_dl->VtxBuffer.Data + v0, vtx.Size * sizeof vtx[0]);
    for (int i = 0; i < idx.Size; i++) idx[i] = (ImDrawIdx)(g_dl->IdxBuffer[i0 + i] - base);
    memcpy(key, now, sizeof key);
}

void overlay_draw(void) {
    int mode = overlay_mode();
    g_pc_wanted = mode == 2;
    if (!mode || !g_f[0]) return;
    static int started;
    if (mode == 2 && !started) {
        started = 1;
        HANDLE h = CreateThread(NULL, 256 << 10, pc_thread, NULL, 0, NULL);
        if (h) CloseHandle(h);
    }
    static Stats s;
    static double next, cost, cost_max;                       // this function's time on the renderer's thread (log line)
    static int ncost, nvtx;
    double t = now_ms();
    if (t >= next) next = t + (mode == 2 ? 125 : 250), compute(s);   // (redrawn 8 / 4 times a second, as designed)
    int corner = ini_int("overlay_corner", 1, 0, 3);
    float alpha = ini_int("overlay_opacity", 90, 40, 100) / 100.f;
    ImGuiIO &io = ImGui::GetIO();
    float px = io.DisplaySize.y / 720;                         // the design is drawn at 1280x720
    g_k = overlay_k(io.DisplaySize.y);
    unsigned ac = ui_accent();
    double r = s.target ? (double)s.fps / s.target : 1;        // (the page's 57 and 45 at 60)
    unsigned st = r >= 0.97 ? 0x7fe36a : 0xff7a5c;              // (under the target by more than 3%: red)
    char num[16], b[64];
    snprintf(num, sizeof num, "%d", s.fps);
    char real[24] = "";                                        // (smoothing on: the game's own frames, after "FPS")
    if (g_image_hz && s.real) snprintf(real, sizeof real, "real %d", s.real);
    float W, H, nw = 0;                                        // the overlay's size in design pixels
    float rw = *real ? 6 + tw(L11, real, .04f) : 0;
    if (mode == 1) nw = tw(N30, num, -.01f), W = 5 + 10 + nw + 5 + tw(L11, "FPS", .04f) + rw + 10 + 5, H = 52;
    else W = 300, H = 336.19f;
    float m = 16 * px;                                        // 16 px from the corner (not scaled by the overlay size)
    g_o = ImVec2(corner & 1 ? io.DisplaySize.x - m - W * g_k : m, corner & 2 ? io.DisplaySize.y - m - H * g_k : m);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    g_dl = ImGui::GetBackgroundDrawList();                    // (under the F1 menu)
    int v0 = g_dl->VtxBuffer.Size;
    shell(W, H, ac, alpha);
    if (mode == 1) {
        glow_text(N30, 15, 24.5f, st, num);
        text(L11, 15 + nw + 5, 33, col(SOFT), "FPS", 0, .04f);
        if (*real) text(L11, 15 + nw + 5 + tw(L11, "FPS", .04f) + 6, 33, col(SOFT), real, 0, .04f);
    } else {
        glow_text(N46, 18, 39.885f, st, num);
        text(L11, 18 + tw(N46, num, -.01f) + 6, 55.19f, col(SOFT), "FPS", 0, .04f);
        if (*real) text(L11, 18 + tw(N46, num, -.01f) + 6, 55.19f + 13, col(SOFT), real, 0, .04f);
        // the lows: label and value on one baseline, the values right-aligned in 26 px
        const float c1 = 26.795f, c2 = c1 + 21.59f, lab = base(N16) - base(L9);
        snprintf(b, sizeof b, "%d", s.low1);
        float lx = 282 - fmaxf(26, tw(N16, b)) - 6;
        text(N16, 282, c1, col(CHIP), b, 1), text(L9, lx, c1 + lab, col(SOFT), "1% low", 1);
        snprintf(b, sizeof b, "%d", s.low01);
        lx = 282 - fmaxf(26, tw(N16, b)) - 6;
        text(N16, 282, c2, col(CHIP), b, 1), text(L9, lx, c2 + lab, col(SOFT), "0.1% low", 1);
        // FRAME TIME: one bar per frame (the last 2 s) up to 3x the target, the target dashed, slow frames orange
        const float gx = 18, gy = 70.19f, gw = 264, gh = 62;
        g_dl->AddRectFilled(ImVec2(X(gx), Y(gy)), ImVec2(X(gx + gw), Y(gy + gh)), col(0, .32f), 7 * g_k);
        g_dl->AddRect(ImVec2(X(gx + .5f), Y(gy + .5f)), ImVec2(X(gx + gw - .5f), Y(gy + gh - .5f)), col(WHITE, .06f), 6.5f * g_k, 0, g_k);
        double budget = 1000.0 / (s.target ? s.target : 30), top = budget * 3;
        float ty = gy + gh - (float)(budget / top) * (gh - 2);
        for (float x = 6; x < 246; x += 6)
            g_dl->AddRectFilled(ImVec2(X(gx + x), Y(ty - .5f)), ImVec2(X(gx + fminf(x + 3, 246)), Y(ty + .5f)), col(WHITE, .35f));
        if (s.ngraph > 0) {
            float bw = 252.f / s.ngraph, ww = fmaxf(1, bw - 1);
            ImU32 ok = col(ac, .85f), slow = col(SLOW);
            for (int j = 0; j < s.ngraph; j++) {
                float bh = fmaxf(1.5f, fminf(gh - 2, (float)(s.graph[j] / top) * (gh - 2))), x = gx + j * bw + .5f;
                g_dl->AddRectFilled(ImVec2(X(x), Y(gy + gh - bh)), ImVec2(X(x + ww), Y(gy + gh)), s.graph[j] > budget * 1.5 ? slow : ok);
            }
        }
        text(L9, gx + 8, 80.69f, col(SOFT), "FRAME TIME", 0, .06f);
        snprintf(b, sizeof b, "%.1f ms", s.last);
        text(N13, gx + gw - 8, 82.69f, col(WHITE), b, 1);
        // KOPPILE: where the frame's time went, against the frame's budget
        section(147.69f, "KOPPILE", ac);
        struct { const char *k; double v; unsigned c; } kr[3] = {{"Game", s.game, 0xffb347}, {"Graphics", s.gfx, 0xb79bff}, {"GPU", s.gpu, 0x5fd8e8}};
        float y = 159.19f;
        for (auto &e : kr) {
            snprintf(b, sizeof b, "%.1f ms", e.v);
            row(y, e.k, b, e.v / budget, e.c), y += 19;
        }
        // THIS PC
        section(231.69f, "THIS PC", ac);
        y = 243.19f;
        snprintf(b, sizeof b, g_cpu < 0 ? "-" : "%.0f%%", g_cpu);
        row(y, "CPU", b, g_cpu / 100, 0xffb347), y += 19;
        snprintf(b, sizeof b, g_gpu_pct < 0 ? "-" : "%.0f%%", g_gpu_pct);
        row(y, "GPU", b, g_gpu_pct / 100, 0x5fd8e8), y += 19;
        snprintf(b, sizeof b, g_vram < 0 ? "-" : "%.1f GB", g_vram / 1073741824.0);
        row(y, "VRAM", b, g_vram_budget > 0 ? g_vram / g_vram_budget : 0, 0x9be06a), y += 19;
        snprintf(b, sizeof b, g_ram < 0 ? "-" : "%.1f GB", g_ram / 1073741824.0);
        row(y, "RAM", b, g_ram_total > 0 ? g_ram / g_ram_total : 0, 0xff8fc8);
    }
    ImGui::PopStyleVar();
    double c = now_ms() - t;
    cost += c, ncost++, cost_max = c > cost_max ? c : cost_max, nvtx = g_dl->VtxBuffer.Size - v0;
    // a line in the log every 10 s while it shows: the numbers it draws (for tests, and reports without a screenshot)
    static double logged;
    if (t - logged > 10000 && s.target) {
        logged = t;
        rt_log("[overlay] %d FPS (real %d, target %d), lows %d / %d, frame %.1f ms: game %.1f, graphics %.1f, GPU %.1f ms; "
               "CPU %.0f%%, GPU %.0f%%, VRAM %.2f GB, RAM %.1f GB; drawn in %.3f ms (most %.3f), %d vertices\n", s.fps,
               s.real, s.target, s.low1, s.low01, s.last, s.game, s.gfx, s.gpu, g_cpu, g_gpu_pct, g_vram / 1073741824.0,
               g_ram / 1073741824.0, ncost ? cost / ncost : 0, cost_max, nvtx);
        cost = cost_max = 0, ncost = 0;
    }
}
