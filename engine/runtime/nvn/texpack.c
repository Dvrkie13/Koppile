// Copyright (c) 2026 Koppile contributors (MIT).
// Texture packs ([Graphics] texture_packs=1, read at start): a game texture whose hash has a PNG under texture_packs/
// (next to the game: the folder Koppile.ini is in) is drawn with that PNG instead. The hash covers
// the texture's guest bytes (every level, as stored) and its size and format, so it doesn't depend on where the game
// put it. Files: texture_packs/<any folders>/<16 hex digits>[anything].png; the first one by path wins.
// [Graphics] texture_dump=1 (or KOPPILE_TEX_DUMP=1) writes each new texture as texture_dump/<hash>_<w>x<h>_<fmt>.png:
// level 0 decoded for RGBA8 / BGRA8 / R8 / RG8 / BC1-5 (signed ones + 128); other formats (BC7, BC6H, ASTC, float) are only logged.
// Layout and rules for pack makers: docs/TEXTURE_PACKS.md.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "nvn.h"
#include "texpack.h"

int ini_get(const char *key, char *out, size_t n);
const char *ini_path(void);
int prompts_style(void);                                    // ui/prompts.cpp: Button prompts
int prompts_paint(int big, uint8_t *rgba, int w, int h);
// the game's two picture fonts' sheets (romfs system/font.szs: picture_font_S.bffnt 512x1024, picture_font.bffnt
// 1024x1024, BC3; the same in every language), by this file's hash: Button prompts repaint them
#define FONT_S 0xd7cc6783b92582b8ull
#define FONT_L 0x7976da65eae535d4ull
int gfx_save_png_rgba(const char *path, const void *px, int w, int h);
void *gfx_load_png_rgba(const char *path, uint32_t *w, uint32_t *h);

typedef struct { uint64_t hash; char *path; void *bk; int bad; } Ent;
static Ent *g_ent;
static int g_n, g_cap, g_on, g_dump, g_prompts, g_silly;
static void rc_init(void);
static char g_dir[MAX_PATH];   // Koppile.ini's folder, with its slash (empty: the current folder)

static int hexval(char ch) {
    return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
}
static void scan(const char *dir) {
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA(pat, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (f.cFileName[0] == '.') continue;
        char p[MAX_PATH];
        snprintf(p, sizeof p, "%s\\%s", dir, f.cFileName);
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { scan(p); continue; }
        size_t n = strlen(f.cFileName);
        if (n < 20 || _stricmp(f.cFileName + n - 4, ".png")) continue;
        uint64_t v = 0;
        int i = 0;
        for (; i < 16 && hexval(f.cFileName[i]) >= 0; i++) v = v << 4 | (uint64_t)hexval(f.cFileName[i]);
        if (i < 16 || hexval(f.cFileName[16]) >= 0) continue;   // (exactly 16 hex digits first)
        if (g_n == g_cap) {
            Ent *e = realloc(g_ent, (g_cap ? g_cap * 2 : 256) * sizeof *e);
            if (!e) break;
            g_ent = e, g_cap = g_cap ? g_cap * 2 : 256;
        }
        g_ent[g_n++] = (Ent){v, _strdup(p), NULL, 0};
    } while (FindNextFileA(h, &f));
    FindClose(h);
}
static int by_hash(const void *a, const void *b) {
    const Ent *x = a, *y = b;
    if (x->hash != y->hash) return x->hash < y->hash ? -1 : 1;
    return strcmp(x->path, y->path);
}

void texpack_init(void) {
    char v[16];
    g_on = ini_get("texture_packs", v, sizeof v) && atoi(v);
    const char *e = getenv("KOPPILE_TEX_DUMP");
    g_dump = (e && atoi(e)) || (ini_get("texture_dump", v, sizeof v) && atoi(v));
    snprintf(g_dir, sizeof g_dir, "%s", ini_path());
    char *sl = strrchr(g_dir, '\\'), *s2 = strrchr(g_dir, '/');
    if (s2 > sl) sl = s2;
    if (sl) sl[1] = 0; else g_dir[0] = 0;
    char d[MAX_PATH];
    snprintf(d, sizeof d, "%stexture_dump", g_dir);
    if (g_dump) CreateDirectoryA(d, NULL);
    g_prompts = prompts_style() != 0;
    rc_init();
    if (!g_on) return;
    snprintf(d, sizeof d, "%stexture_packs", g_dir);
    scan(d);
    qsort(g_ent, g_n, sizeof *g_ent, by_hash);
    int k = 0;   // duplicates: the first by path stays
    for (int i = 0; i < g_n; i++)
        if (k && g_ent[k - 1].hash == g_ent[i].hash) free(g_ent[i].path);
        else g_ent[k++] = g_ent[i];
    g_n = k;
    LOG("[texpack] texture packs on: %d textures in %s\n", g_n, d);
}
int texpack_active(void) { return (g_on && g_n) || g_dump || g_prompts || g_silly; }

uint64_t texpack_hash(const NvnTexture *t) {
    uint64_t n = tegra_total_size(&t->layout), h = 0x9E3779B97F4A7C15ull ^ ((uint64_t)t->width << 40 | (uint64_t)t->height << 16 | t->format);
    const uint8_t *p = rt_mem + t->addr;
    uint64_t i = 0, w;
    for (; i + 8 <= n; i += 8) {
        memcpy(&w, p + i, 8);
        h = (h ^ (w * 0xC2B2AE3D27D4EB4Full)) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

// ---- dumps: level 0 to RGBA8 (BC1-5 decoded here, written from the format's description, no copied code)
static void rgb565(uint16_t c, uint8_t *o) {
    o[0] = (uint8_t)((c >> 11) * 255 / 31), o[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63), o[2] = (uint8_t)((c & 31) * 255 / 31);
}
static void bc_colour(const uint8_t *b, uint8_t out[16][4], int bc1) {   // 8-byte colour block
    uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8);
    uint8_t p[4][4] = {{0}};
    rgb565(c0, p[0]), rgb565(c1, p[1]);
    p[0][3] = p[1][3] = p[2][3] = p[3][3] = 255;
    for (int k = 0; k < 3; k++)
        if (c0 > c1 || !bc1) p[2][k] = (uint8_t)((2 * p[0][k] + p[1][k]) / 3), p[3][k] = (uint8_t)((p[0][k] + 2 * p[1][k]) / 3);
        else p[2][k] = (uint8_t)((p[0][k] + p[1][k]) / 2), p[3][k] = 0;
    if (bc1 && c0 <= c1) p[3][3] = 0;
    uint32_t idx = (uint32_t)b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24;
    for (int i = 0; i < 16; i++) memcpy(out[i], p[(idx >> (2 * i)) & 3], 4);
}
// 8-byte BC3 alpha / BC4 channel block; signed (SNORM) blocks are written + 128
static void bc_alpha(const uint8_t *b, uint8_t out[16][4], int ch, int sn) {
    int e0 = sn ? (int8_t)b[0] : b[0], e1 = sn ? (int8_t)b[1] : b[1], lo = sn ? -127 : 0, hi = sn ? 127 : 255, a[8] = {e0, e1};
    for (int i = 2; i < 8; i++)
        a[i] = e0 > e1 ? ((8 - i) * e0 + (i - 1) * e1) / 7 : i < 6 ? ((6 - i) * e0 + (i - 1) * e1) / 5 : i == 6 ? lo : hi;
    if (sn) for (int i = 0; i < 8; i++) a[i] = (a[i] < -127 ? -127 : a[i]) + 128;
    uint64_t idx = 0;
    for (int i = 0; i < 6; i++) idx |= (uint64_t)b[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++) out[i][ch] = (uint8_t)a[(idx >> (3 * i)) & 7];
}
static int decode(const NvnTexture *t, uint8_t *dst) {   // 1 if written
    uint32_t f = t->format, w = t->width, h = t->height;
    const FormatInfo *fi = t->layout.fmt;
    LevelLayout l = tegra_level(&t->layout, 0);
    uint64_t n = (uint64_t)l.wb * l.hb * fi->bpb;
    uint8_t *lin = malloc(n ? n : 1);
    if (!lin) return 0;
    const uint8_t *src = rt_mem + t->addr + l.offset;
    if (t->stride) for (uint32_t y = 0; y < l.hb; y++) memcpy(lin + (uint64_t)y * l.wb * fi->bpb, src + y * t->stride, (size_t)l.wb * fi->bpb);
    else tegra_deswizzle(src, lin, l.wb, l.hb, 1, fi->bpb, l.block_height_log2, l.block_depth_log2);
    int ok = 1;
    if (fi->bw == 1) {
        for (uint32_t i = 0; i < w * h; i++) {
            const uint8_t *s = lin + (uint64_t)i * fi->bpb;
            uint8_t *o = dst + (uint64_t)i * 4;
            if (f == 0x25 || f == 0x37 || f == 0x38) memcpy(o, s, 4);
            else if (f >= 0x98 && f <= 0x9B) o[0] = s[2], o[1] = s[1], o[2] = s[0], o[3] = s[3];
            else if (f == 0x01) o[0] = o[1] = o[2] = s[0], o[3] = 255;
            else if (f == 0x0D) o[0] = s[0], o[1] = s[1], o[2] = 0, o[3] = 255;
            else { ok = 0; break; }
            if (f == 0x38 || f == 0x98 || f == 0x9A) o[3] = 255;   // (RGBX / BGRX)
        }
    } else if (f >= 0x41 && f <= 0x4C) {
        int sn = f == 0x4A || f == 0x4C;
        int bc = f == 0x41 || f == 0x42 || f == 0x45 || f == 0x46 ? 1 : f == 0x43 || f == 0x47 ? 2 : f == 0x44 || f == 0x48 ? 3 : f == 0x49 || f == 0x4A ? 4 : 5;
        for (uint32_t by = 0; by < l.hb; by++)
            for (uint32_t bx = 0; bx < l.wb; bx++) {
                const uint8_t *b = lin + ((uint64_t)by * l.wb + bx) * fi->bpb;
                uint8_t px[16][4];
                if (bc == 1) bc_colour(b, px, 1);
                else if (bc == 2) { bc_colour(b + 8, px, 0); for (int i = 0; i < 16; i++) px[i][3] = (uint8_t)(((b[i / 2] >> (4 * (i & 1))) & 15) * 17); }
                else if (bc == 3) bc_colour(b + 8, px, 0), bc_alpha(b, px, 3, 0);
                else {
                    for (int i = 0; i < 16; i++) px[i][1] = px[i][2] = 0, px[i][3] = 255;
                    bc_alpha(b, px, 0, sn);
                    if (bc == 5) bc_alpha(b + 8, px, 1, sn);
                    else for (int i = 0; i < 16; i++) px[i][1] = px[i][2] = px[i][0];
                }
                for (int i = 0; i < 16; i++) {
                    uint32_t x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                    if (x < w && y < h) memcpy(dst + ((uint64_t)y * w + x) * 4, px[i], 4);
                }
            }
    } else ok = 0;
    free(lin);
    return ok;
}
static void dump(const NvnTexture *t, uint64_t hash) {
    static uint64_t *seen;
    static int ns, cs;
    for (int i = 0; i < ns; i++) if (seen[i] == hash) return;
    if (ns == cs) { uint64_t *s = realloc(seen, (cs ? cs * 2 : 1024) * sizeof *s); if (!s) return; seen = s, cs = cs ? cs * 2 : 1024; }
    seen[ns++] = hash;
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%stexture_dump\\%016llx_%ux%u_%02x.png", g_dir, (unsigned long long)hash, t->width, t->height, t->format);
    uint8_t *px = t->width && t->height && t->width <= 16384 && t->height <= 16384 ? calloc((size_t)t->width * t->height, 4) : NULL;
    int ok = px && decode(t, px) && gfx_save_png_rgba(path, px, (int)t->width, (int)t->height);
    free(px);
    if (getenv("KOPPILE_TEX_RAW")) {   // (research: the guest bytes the hash covers, as <hash>.bin)
        snprintf(path, sizeof path, "%stexture_dump\\%016llx.bin", g_dir, (unsigned long long)hash);
        FILE *f = fopen(path, "wb");
        if (f) fwrite(rt_mem + t->addr, 1, (size_t)tegra_total_size(&t->layout), f), fclose(f);
    }
    LOG("[texpack] dump %016llx %ux%u fmt %#x levels %u target %u, %llu bytes at %08x%s\n", (unsigned long long)hash, t->width,
        t->height, t->format, t->levels, t->target, (unsigned long long)tegra_total_size(&t->layout), t->addr,
        ok ? "" : " (no png: format not decoded)");
}

// ---- Silly colours ([Silly] suit_alph / suit_brittany / suit_charlie / suit_olimar / suit_louie = rrggbb or default, color_shuffle,
// rainbow_leaves; read at start). The game's own textures, found by hash in texture dumps and draw traces: each
// captain's suit (one hue a suit; the buttons and dials are other hues and stay), the Pikmin body atlases (64x64:
// the body colour is the column at x 24-37 of the top half) and the Pikmin leaf (only the leaf draws sample it).
// Olimar's and Louie's suits (romfs player/pikminAll.szs playerE_body / playerD_body:
// the letters aren't the game's captain order; told apart on screen in Olimar's Assignment) were hashed from the romfs as
// texpack_hash does (the same method gives Alph's, Brittany's and Charlie's hashes exactly).
// Rock, winged, purple and white Pikmin have other textures (not found): Color shuffle leaves them as they are.
enum { K_SUIT, K_BODY, K_LEAF };
static const struct { uint64_t hash; int kind, arg; } RC[] = {
    {0xfab3db433e18e5b8ull, K_SUIT, 0}, {0x0a10d55e3300e4f0ull, K_SUIT, 1}, {0x77873aa3d271c4ccull, K_SUIT, 2},
    {0x458e09fab6e26b8aull, K_SUIT, 3}, {0x6412e2305b625684ull, K_SUIT, 4},
    {0xadc210bc144c32a2ull, K_BODY, 0}, {0xa92fe7ba7fff0400ull, K_BODY, 0}, {0x4b296a88a11c5d3bull, K_BODY, 1},
    {0xf391594a100cec90ull, K_BODY, 2}, {0xb71e9209f9177ca2ull, K_LEAF, 0}};
#define NRC (int)(sizeof RC / sizeof *RC)
static const uint32_t SUIT_OWN[5] = {0x2091cd, 0xe65f73, 0x318d00, 0xe64029, 0x005dcd};   // Alph, Brittany, Charlie, Olimar, Louie
static const uint32_t BODY_OWN[3] = {0xff1c00, 0xffe200, 0x0855ff};   // red, yellow, blue Pikmin
static int g_suit[5] = {-1, -1, -1, -1, -1}, g_shuffle, g_rainbow;
static void *g_rcbk[NRC];

static void hsv(const uint8_t *p, float *h, float *s, float *v) {
    float r = p[0] / 255.f, g = p[1] / 255.f, b = p[2] / 255.f, mx = r > g ? (r > b ? r : b) : (g > b ? g : b),
          mn = r < g ? (r < b ? r : b) : (g < b ? g : b), d = mx - mn;
    *v = mx, *s = mx > 0 ? d / mx : 0;
    *h = d <= 0 ? 0 : mx == r ? 60 * fmodf((g - b) / d + 6, 6) : mx == g ? 60 * ((b - r) / d + 2) : 60 * ((r - g) / d + 4);
}
static void rgb(float h, float s, float v, uint8_t *o) {
    h = fmodf(h + 720, 360) / 60;
    float c = v * s, x = c * (1 - fabsf(fmodf(h, 2) - 1)), m = v - c, r = 0, g = 0, b = 0;
    int i = (int)h;
    if (i == 0) r = c, g = x; else if (i == 1) r = x, g = c; else if (i == 2) g = c, b = x;
    else if (i == 3) g = x, b = c; else if (i == 4) r = x, b = c; else r = c, b = x;
    o[0] = (uint8_t)((r + m) * 255 + .5f), o[1] = (uint8_t)((g + m) * 255 + .5f), o[2] = (uint8_t)((b + m) * 255 + .5f);
}
static float clamp1(float f) { return f < 0 ? 0 : f > 1 ? 1 : f; }
// pixels within 25 degrees of src's hue (and not grey) take dst's hue, saturation and brightness, keeping their own
// shading as ratios; a 10-degree soft edge. Only x0..x1, y0..y1.
static void shift(uint8_t *px, int w, int x0, int y0, int x1, int y1, uint32_t src, uint32_t dst) {
    uint8_t sc[3] = {(uint8_t)(src >> 16), (uint8_t)(src >> 8), (uint8_t)src}, dc[3] = {(uint8_t)(dst >> 16), (uint8_t)(dst >> 8), (uint8_t)dst};
    float sh, ss, sv, dh, ds, dv;
    hsv(sc, &sh, &ss, &sv), hsv(dc, &dh, &ds, &dv);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            uint8_t *p = px + ((size_t)y * w + x) * 4, n[3];
            float h, s, v, d;
            hsv(p, &h, &s, &v);
            d = fabsf(fmodf(h - sh + 540, 360) - 180);
            float k = s < .2f ? 0 : clamp1((25 - d) / 10);
            if (k <= 0) continue;
            rgb(dh + fmodf(h - sh + 540, 360) - 180, clamp1(s * ds / ss), clamp1(v * dv / sv), n);
            for (int c = 0; c < 3; c++) p[c] = (uint8_t)(p[c] + k * (n[c] - p[c]) + .5f);
        }
}
static int rc_on(int i) {
    return RC[i].kind == K_SUIT ? g_suit[RC[i].arg] >= 0 : RC[i].kind == K_BODY ? g_shuffle : g_rainbow;
}
static void recolour(int i, uint8_t *px, int w, int h) {
    if (RC[i].kind == K_SUIT) shift(px, w, 0, 0, w, h, SUIT_OWN[RC[i].arg], (uint32_t)g_suit[RC[i].arg]);
    else if (RC[i].kind == K_BODY)   // red -> yellow -> blue -> red
        shift(px, w, w * 24 / 64, 0, w * 38 / 64, h / 2, BODY_OWN[RC[i].arg], BODY_OWN[(RC[i].arg + 1) % 3]);
    else
        for (int y = 0; y < h; y++)   // the leaf's greens become a rainbow across it
            for (int x = 0; x < w; x++) {
                uint8_t *p = px + ((size_t)y * w + x) * 4;
                float hu, s, v;
                hsv(p, &hu, &s, &v);
                if (hu > 50 && hu < 170 && s > .15f) rgb(360.f * x / w, s < .6f ? .6f : s, v < .45f ? .45f : v, p);
            }
}
static void rc_init(void) {
    static const char *const K[5] = {"suit_alph", "suit_brittany", "suit_charlie", "suit_olimar", "suit_louie"};
    char v[32];
    for (int i = 0; i < 5; i++) {
        char *e;
        unsigned long c = ini_get(K[i], v, sizeof v) ? strtoul(v, &e, 16) : 0;
        if (v[0] && strlen(v) == 6 && !*e && c != SUIT_OWN[i]) g_suit[i] = (int)c;
    }
    g_shuffle = ini_get("color_shuffle", v, sizeof v) && atoi(v);
    g_rainbow = ini_get("rainbow_leaves", v, sizeof v) && atoi(v);
    g_silly = g_suit[0] >= 0 || g_suit[1] >= 0 || g_suit[2] >= 0 || g_suit[3] >= 0 || g_suit[4] >= 0 || g_shuffle || g_rainbow;
}

void **texpack_find(const NvnTexture *t, void **rgba, uint32_t *w, uint32_t *h) {
    uint64_t hs = texpack_hash(t);
    if (g_dump) dump(t, hs);
    for (int i = 0; i < NRC; i++) {   // (before packs, as the prompts: the menu's choice wins)
        if (RC[i].hash != hs || !rc_on(i) || !t->width || !t->height) continue;
        *rgba = NULL;
        if (g_rcbk[i]) return &g_rcbk[i];
        uint8_t *px = calloc((size_t)t->width * t->height, 4);
        if (!px || !decode(t, px)) { free(px); return NULL; }
        recolour(i, px, (int)t->width, (int)t->height);
        LOG("[texpack] %016llx (%ux%u) recoloured (Silly colours)\n", (unsigned long long)hs, t->width, t->height);
        if (g_dump) {
            char path[MAX_PATH];
            snprintf(path, sizeof path, "%stexture_dump\\%016llx_silly.png", g_dir, (unsigned long long)hs);
            gfx_save_png_rgba(path, px, (int)t->width, (int)t->height);
        }
        *rgba = px, *w = t->width, *h = t->height;
        return &g_rcbk[i];
    }
    if (g_prompts && (hs == FONT_S || hs == FONT_L) && t->width * t->height) {   // (before packs: the menu's choice wins)
        static void *bk[2];
        void **slot = &bk[hs == FONT_L];
        *rgba = NULL;
        if (*slot) return slot;
        uint8_t *px = calloc((size_t)t->width * t->height, 4);
        if (!px || !decode(t, px)) { free(px); return NULL; }
        prompts_paint(hs == FONT_L, px, (int)t->width, (int)t->height);
        if (g_dump) {   // (the repainted sheet beside the game's: tests)
            char path[MAX_PATH];
            snprintf(path, sizeof path, "%stexture_dump\\%016llx_prompts.png", g_dir, (unsigned long long)hs);
            gfx_save_png_rgba(path, px, (int)t->width, (int)t->height);
        }
        *rgba = px, *w = t->width, *h = t->height;
        return slot;
    }
    int lo = 0, hi = g_n - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (g_ent[m].hash == hs) {
            *rgba = NULL;
            if (g_ent[m].bad) return NULL;
            if (!g_ent[m].bk) {
                *rgba = gfx_load_png_rgba(g_ent[m].path, w, h);
                if (!*rgba) { LOG("[texpack] %s: not a readable PNG\n", g_ent[m].path); g_ent[m].bad = 1; return NULL; }
                LOG("[texpack] %016llx (%ux%u) replaced by %s (%ux%u)\n", (unsigned long long)hs, t->width, t->height, g_ent[m].path, *w, *h);
            }
            return &g_ent[m].bk;
        }
        if (g_ent[m].hash < hs) lo = m + 1;
        else hi = m - 1;
    }
    return NULL;
}
