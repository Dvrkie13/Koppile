// Copyright (c) 2026 Koppile contributors (MIT).
// The F7 performance overlay (design: docs/settings/fps-overlay.html), drawn with the menu's Dear ImGui context.
// Koppile.ini [Performance overlay]: show_fps 0 off / 1 compact / 2 detailed (F7 cycles and saves it), overlay_corner
// 0-3 (top left, top right, bottom left, bottom right), overlay_size 75-150 (%), overlay_opacity 40-100 (%).
// Detailed: FPS, 1% and 0.1% lows (last 10 s), the frame-time graph against the target (60 / the game's present
// interval), where a frame's time went (Game: the presenting thread's busy time minus recording; Graphics: recording
// the game's command lists; GPU: timestamps around the frame's commands), and this PC: CPU % (GetSystemTimes), GPU %
// (the 3D engines' "GPU Engine" counters), the engine's VRAM (DXGI, against the adapter's budget) and RAM in use.
// Frame times are taken on the renderer's thread (ui_frame_times); the PC numbers on a small thread, only while the
// detailed view is showing.
#include <windows.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <float.h>
#include <math.h>
#include "imgui.h"
#include "overlay.h"

extern "C" {
void rt_log(const char *fmt, ...);
int ini_get(const char *key, char *out, size_t n);
int ini_set(const char *section, const char *key, const char *value);
extern volatile int g_present_interval;     // nvn/exec.c
extern volatile int g_pace_hz;              // patch.c: 60, 120 with legacy 120 FPS
extern volatile int g_image_hz;             // nvn/exec.c: images a second aimed at with frame_mode=interp, else 0
extern volatile double g_pace_wait_ms;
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

static int cmp_desc(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? 1 : x > y ? -1 : 0;
}

struct Stats { int fps, low1, low01, target; double game, gfx, gpu, last; float graph[240]; int ngraph; };

// the numbers shown, from the frames so far (recomputed 4 times a second so they can be read)
static void compute(Stats &s) {
    s.target = g_image_hz ? g_image_hz : g_pace_hz / g_present_interval;   // (smoothing: its in-betweens count too)
    unsigned have = g_n < N ? g_n : N;
    if (have < 2) return;
    double now = g_t[(g_n - 1) % N];
    static double iv[N];
    int k = 0, last1 = 0;
    double busy = 0, rec = 0, gpu = 0;
    for (unsigned j = 1; j < have; j++) {                      // newest first
        unsigned i = (g_n - j) % N;
        if (now - g_t[i] > 10000) break;
        iv[k++] = g_t[i] - g_t[(i + N - 1) % N];
        if (now - g_t[i] < 1000) last1++, busy += g_busy[i], rec += g_rec[i], gpu += g_gpu[i];
    }
    if (!k) return;
    s.last = iv[0];
    s.ngraph = k < s.target * 2 ? k : s.target * 2;
    if (s.ngraph > 240) s.ngraph = 240;
    for (int j = 0; j < s.ngraph; j++) s.graph[j] = (float)iv[s.ngraph - 1 - j];   // oldest first
    s.fps = last1 + 1;                                          // (frames shown in the last second)
    if (last1) s.game = (busy - rec) / last1, s.gfx = rec / last1, s.gpu = gpu / last1;
    if (s.game < 0) s.game = 0;
    qsort(iv, k, sizeof iv[0], cmp_desc);
    s.low1 = (int)(1000.0 / iv[k / 100] + 0.5);
    s.low01 = (int)(1000.0 / iv[k / 1000] + 0.5);
    if (s.fps > s.target) s.fps = s.target;                     // (a present early by a hair doesn't count as 31)
    if (s.low1 > s.target) s.low1 = s.target;
    if (s.low01 > s.target) s.low01 = s.target;
}

// ---- this PC (sampler thread)
static volatile int g_pc_wanted;
static volatile double g_cpu = -1, g_gpu_pct = -1, g_vram = -1, g_vram_budget = -1, g_ram = -1, g_ram_total = -1;
enum { NH = 40 };                                              // CPU / GPU % history for the sparklines (10 s)
static float g_cpu_h[NH], g_gpu_h[NH];
static volatile unsigned g_nh;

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
        g_cpu_h[g_nh % NH] = (float)g_cpu, g_gpu_h[g_nh % NH] = (float)g_gpu_pct;
        g_nh = g_nh + 1;
    }
}

// ---- drawing (inside the menu's ImGui frame): docs/settings/fps-overlay.html, its pixels (at 1280x720) times k
static ImU32 col(unsigned c, float a = 1) { return ImGui::GetColorU32(ImVec4(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, a)); }
enum : unsigned { AC = 0x3ad8ff, TXT = 0xeaf6ff, SOFT = 0x9fb8cc };

static float g_k;                                              // pixels per design pixel
static ImDrawList *g_dl;
static ImVec2 g_o;                                             // the card's top left
static float X(float x) { return g_o.x + x * g_k; }
static float Y(float y) { return g_o.y + y * g_k; }
static void text(ImFont *f, float px, float x, float y, unsigned c, const char *s, int right = 0) {
    float w = right ? f->CalcTextSizeA(px * g_k, FLT_MAX, 0, s).x : 0;
    g_dl->AddText(f, px * g_k, ImVec2(X(x) - w, Y(y)), col(c), s);
}
static float text_w(ImFont *f, float px, const char *s) { return f->CalcTextSizeA(px * g_k, FLT_MAX, 0, s).x / g_k; }
static void glow_rect(float x0, float y0, float x1, float y1, float r, unsigned c, float a) {   // a soft halo outside
    for (int i = 1; i <= 4; i++)
        g_dl->AddRect(ImVec2(X(x0 - i * 1.5f), Y(y0 - i * 1.5f)), ImVec2(X(x1 + i * 1.5f), Y(y1 + i * 1.5f)), col(c, a / (i + 1)),
                      (r + i * 1.5f) * g_k, 0, 1.5f * g_k);
}

// the card: dark glass, 2 px accent border, a faint 14 px grid and 3 px scanlines inside the rounded corners
static void card(float w, float h) {
    const float r = 14;
    glow_rect(0, 0, w, h, r, AC, 0.3f);
    g_dl->AddRectFilled(ImVec2(X(0), Y(0)), ImVec2(X(w), Y(h)), col(0x081226, 0.88f), r * g_k);
    auto inset = [&](float y) {                                // how far the rounded corner cuts into a line at y
        float d = y < r ? r - y : y > h - r ? y - (h - r) : 0;
        return r - sqrtf(r * r - d * d);
    };
    for (float y = 1; y < h - 1; y += 3) {
        float dx = inset(y);
        g_dl->AddLine(ImVec2(X(dx + 1), Y(y)), ImVec2(X(w - dx - 1), Y(y)), col(0, 0.14f), g_k);
    }
    for (float y = 14; y < h - 1; y += 14) {
        float dx = inset(y);
        g_dl->AddLine(ImVec2(X(dx + 1), Y(y)), ImVec2(X(w - dx - 1), Y(y)), col(AC, 0.054f), g_k);
    }
    for (float x = 14; x < w - 1; x += 14) {
        float dy = inset(x < w / 2 ? x : w - x);              // (same curve, sideways)
        g_dl->AddLine(ImVec2(X(x), Y(dy + 1)), ImVec2(X(x), Y(h - dy - 1)), col(AC, 0.054f), g_k);
    }
    g_dl->AddRect(ImVec2(X(1), Y(1)), ImVec2(X(w - 1), Y(h - 1)), col(AC), (r - 1) * g_k, 0, 2 * g_k);
}

static void dot(float cx, float cy, unsigned c) {
    for (int i = 4; i >= 1; i--) g_dl->AddCircleFilled(ImVec2(X(cx), Y(cy)), (5.5f + i * 1.6f) * g_k, col(c, 0.09f));
    g_dl->AddCircleFilled(ImVec2(X(cx), Y(cy)), 5.5f * g_k, col(c));
}

static void bar(float x, float y, float w, double frac, unsigned c) {   // 7 px high, rounded, with a glow
    float f = (float)(frac < 0 ? 0 : frac > 1 ? 1 : frac);
    g_dl->AddRectFilled(ImVec2(X(x), Y(y)), ImVec2(X(x + w), Y(y + 7)), col(0xffffff, 0.08f), 4 * g_k);
    if (f <= 0) return;
    g_dl->AddRectFilled(ImVec2(X(x - 1), Y(y - 1)), ImVec2(X(x + w * f + 1), Y(y + 8)), col(c, 0.25f), 5 * g_k);
    g_dl->AddRectFilled(ImVec2(X(x), Y(y)), ImVec2(X(x + w * f), Y(y + 7)), col(c), 4 * g_k);
}

static void spark(float x, float y, float w, const float *h, unsigned n, unsigned c) {   // 16 px high, 0..100 %
    unsigned have = n < NH ? n : NH;
    if (have < 2) return;
    ImVec2 pts[NH];
    for (unsigned i = 0; i < have; i++) {
        float v = h[(n - have + i) % NH];
        v = v < 0 ? 0 : v > 100 ? 100 : v;
        pts[i] = ImVec2(X(x + w * i / (have - 1)), Y(y + 16 - v / 100 * 16));
    }
    g_dl->AddPolyline(pts, (int)have, col(c), 0, 1.6f * g_k);
}

static void section(float x0, float y, float w, const char *name) {   // KOPPILE ---------
    ImFont *f = ImGui::GetFont();
    text(f, 10, x0, y, AC, name);
    float x = x0 + text_w(f, 10, name) + 8;
    g_dl->AddLine(ImVec2(X(x), Y(y + 6.5f)), ImVec2(X(w), Y(y + 6.5f)), col(AC, 0.3f), g_k);
}

// a row: label (62 px), the middle (bar or sparkline), the value (56 px, right)
static float row_mid(float y) { return y + 6; }
static void row(float pad, float y, float w, const char *label, const char *value) {
    text(ImGui::GetFont(), 12.5f, pad, y + 1, SOFT, label);
    text(ui_font_head(), 14, pad + w, y, TXT, value, 1);
}

void overlay_draw(void) {
    int mode = overlay_mode();
    g_pc_wanted = mode == 2;
    if (!mode) return;
    static int started;
    if (mode == 2 && !started) {
        started = 1;
        HANDLE h = CreateThread(NULL, 256 << 10, pc_thread, NULL, 0, NULL);
        if (h) CloseHandle(h);
    }
    static Stats s;
    static double next;
    double t = now_ms();
    if (t >= next) next = t + (mode == 2 ? 125 : 250), compute(s);   // (redrawn 8 / 4 times a second, as designed)
    int corner = ini_int("overlay_corner", 1, 0, 3);
    float size = ini_int("overlay_size", 100, 75, 150) / 100.f, alpha = ini_int("overlay_opacity", 90, 40, 100) / 100.f;
    ImGuiIO &io = ImGui::GetIO();
    float px = io.DisplaySize.y / 720;                         // the design is drawn at 1280x720
    g_k = px * size;
    ImFont *head = ui_font_head(), *big = ui_font_big();
    double r = s.target ? (double)s.fps / s.target : 1;
    unsigned st = r >= 0.95 ? 0x4ee08a : r >= 0.8 ? 0xffd24a : 0xff5a5a;
    char num[16], b[64];
    snprintf(num, sizeof num, "%d", s.fps);
    // the card's size in design pixels
    float W, H;
    if (mode == 1) W = 11 + 11 + 9 + (text_w(big, 26, num) > 40 ? text_w(big, 26, num) : 40) + 9 + text_w(head, 13, "FPS") + 14, H = 38;
    else W = 260 + 24, H = 372;
    float m = 16 * px;                                        // 16 px from the corner (not scaled by the overlay size)
    g_o = ImVec2(corner & 1 ? io.DisplaySize.x - m - W * g_k : m, corner & 2 ? io.DisplaySize.y - m - H * g_k : m);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    g_dl = ImGui::GetBackgroundDrawList();                    // (under the F1 menu)
    card(W, H);
    if (mode == 1) {
        dot(11 + 5.5f, H / 2, st);
        float nw = text_w(big, 26, num), x = 11 + 11 + 9 + (nw > 40 ? nw : 40);
        text(big, 26, x, 6 + 0.5f, st, num, 1);
        text(head, 13, x + 9, 6 + 11, SOFT, "FPS");
    } else {
        const float P = 12, CW = 260;                          // padding, content width
        float y = 10;
        text(big, 44, P, y - 3, st, num);                      // (Fredoka's line box: the digits sit 3 px into it)
        text(head, 13, P + text_w(big, 44, num) + 8, y + 26, SOFT, "FPS");
        // lows: two lines, label right-aligned, then the value
        snprintf(b, sizeof b, "%d", s.low1);
        text(ImGui::GetFont(), 11.5f, P + CW - 34, y + 12, SOFT, "1% low", 1);
        text(head, 14, P + CW, y + 10, TXT, b, 1);
        snprintf(b, sizeof b, "%d", s.low01);
        text(ImGui::GetFont(), 11.5f, P + CW - 34, y + 29, SOFT, "0.1% low", 1);
        text(head, 14, P + CW, y + 27, TXT, b, 1);
        y += 44 + 8;
        // the frame-time graph: 56 px, the target dashed, the last 2 s in the status colour
        float gx = P, gw = CW, gh = 56;
        g_dl->AddRectFilled(ImVec2(X(gx), Y(y)), ImVec2(X(gx + gw), Y(y + gh)), col(0, 0.3f), 8 * g_k);
        g_dl->AddRect(ImVec2(X(gx), Y(y)), ImVec2(X(gx + gw), Y(y + gh)), col(AC, 0.3f), 8 * g_k, 0, g_k);
        double budget = 1000.0 / (s.target ? s.target : 30), top = budget * 2.2;
        float inner = gh - 13, ty = y + gh - (float)(budget / top) * inner - 2;
        for (float x = 0; x < gw; x += 6)
            g_dl->AddLine(ImVec2(X(gx + x), Y(ty)), ImVec2(X(gx + (x + 3 < gw ? x + 3 : gw)), Y(ty)), col(AC, 0.7f), g_k);
        if (s.ngraph > 1) {
            ImVec2 pts[240];
            for (int j = 0; j < s.ngraph; j++) {
                float v = s.graph[j] > top ? (float)top : s.graph[j];
                pts[j] = ImVec2(X(gx + gw * j / (s.ngraph - 1)), Y(y + gh - v / (float)top * inner - 2));
            }
            g_dl->AddPolyline(pts, s.ngraph, col(st), 0, 1.2f * g_k);
        }
        text(ImGui::GetFont(), 10, gx + 7, y + 4, SOFT, "FRAME TIME");
        snprintf(b, sizeof b, "%.1f ms", s.last);
        text(ImGui::GetFont(), 10.5f, gx + gw - 7, y + 4, TXT, b, 1);
        y += gh + 10;
        // KOPPILE: where the frame's time went
        const float RH = 26, BX = P + 62 + 8, BW = CW - 62 - 56 - 16;
        section(P, y, P + CW, "KOPPILE");
        y += 17;
        struct { const char *k; double v; unsigned c; } kr[3] = {{"Game", s.game, 0xf7b45c}, {"Graphics", s.gfx, 0xb596f0}, {"GPU", s.gpu, 0x7fd3e0}};
        for (auto &e : kr) {
            snprintf(b, sizeof b, "%.1f ms", e.v);
            row(P, y, CW, e.k, b);
            bar(BX, row_mid(y), BW, e.v / budget, e.c);
            y += RH;
        }
        y += 2;
        section(P, y, P + CW, "THIS PC");
        y += 17;
        snprintf(b, sizeof b, g_cpu < 0 ? "-" : "%.0f%%", g_cpu);
        row(P, y, CW, "CPU", b), spark(BX, y + 1, BW, g_cpu_h, g_nh, 0xf7b45c), y += RH;
        snprintf(b, sizeof b, g_gpu_pct < 0 ? "-" : "%.0f%%", g_gpu_pct);
        row(P, y, CW, "GPU", b), spark(BX, y + 1, BW, g_gpu_h, g_nh, 0x7fd3e0), y += RH;
        snprintf(b, sizeof b, g_vram < 0 ? "-" : "%.1f GB", g_vram / 1073741824.0);
        row(P, y, CW, "VRAM", b), bar(BX, row_mid(y), BW, g_vram_budget > 0 ? g_vram / g_vram_budget : 0, 0x9fd36a), y += RH;
        snprintf(b, sizeof b, g_ram < 0 ? "-" : "%.1f GB", g_ram / 1073741824.0);
        row(P, y, CW, "RAM", b), bar(BX, row_mid(y), BW, g_ram_total > 0 ? g_ram / g_ram_total : 0, 0xe6a0d8), y += RH;
    }
    ImGui::PopStyleVar();
    // a line in the log every 10 s while it shows: the numbers it draws (for tests, and reports without a screenshot)
    static double logged;
    if (t - logged > 10000 && s.target) {
        logged = t;
        rt_log("[overlay] %d FPS (target %d), lows %d / %d, frame %.1f ms: game %.1f, graphics %.1f, GPU %.1f ms; "
               "CPU %.0f%%, GPU %.0f%%, VRAM %.2f GB, RAM %.1f GB\n", s.fps, s.target, s.low1, s.low01, s.last, s.game, s.gfx,
               s.gpu, g_cpu, g_gpu_pct, g_vram / 1073741824.0, g_ram / 1073741824.0);
    }
}
