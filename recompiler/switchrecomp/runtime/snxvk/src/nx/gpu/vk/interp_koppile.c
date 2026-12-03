/* Koppile (our code; built into the GPL-3.0 renderer library, so this file is GPL-3.0-or-later): frame_mode=interp,
   the renderer's side. The game runs at its own 30 ticks a second, untouched. The frames in between are its last
   tick's GPU commands replayed, with each draw's constant buffers (the camera, the objects' matrices, the bones)
   interpolated between the last two ticks (docs/settings/FPS_AND_FRAMERATE_PROMPT.md, runtime/interp_koppile.c).

   Each tick, while the GPU thread runs the game's commands: the methods are logged (kip_method, from gpu.c's
   method_call) and every draw's constant buffers are copied (kip_draw and kip_cb, from render.c). At the tick's end
   (kip_frame, queued by QueueBuffer on the GPU thread behind the tick's commands) the frame the game drew is copied
   aside, the tick is replayed m-1 times at 1/m, 2/m... of the way from the last tick, each into the game's own targets
   and copied out, and the presenter thread shows the copies then the game's frame, 1/m of a tick apart.

   A replay writes nothing the game can see: no syncpoints, semaphores, reports or compute (kip_method drops them,
   gpu_release_write and query_get check g_kip_replay). Draws are matched across ticks by their shaders, index range
   and vertex count, the closest constants first where several share those. A camera cut (the view turning or moving
   further in a tick than any camera does) shows the new frame at once. */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "nx/gpu/gpu.h"
#include "nx/runtime/platform/log.h"
#include "nx/runtime/platform/plat.h"
#include "nx/gpu/vk/vk.h"

void kip_method_call(GpuChannel* ch, u32 sub, u32 m, u32 v, int last); /* gpu.c */
void r3d_const_flush(GpuChannel* ch);
void r3d_pending_flush(void);

int g_kip_dump;         /* test: frames still to write to the dump file (set by the runtime) */
int g_kip_on;           /* frame_mode=interp: logging and replays (set by the runtime) */
volatile float g_kip_r = 1;    /* frames shown per tick: the rate / 30 (2 at 60, 4 at 120, 4.8 at 144); set by the runtime */
volatile float g_kip_reff = 1; /* what the GPU thread keeps up with now (adapt_r); the presenter spaces frames by it */
int g_kip_replay;       /* a replay is running */
u32 g_kip_tickno = 1;   /* counts ticks: buffer.c serves a replay the vertex and index data this tick's own draws used */
u32 g_kip_tag = 16;     /* g_kip_tickno x16, plus the replay's number during one: who draws now (surface.c, test log) */
int g_kip_norep;        /* test (hfr norep 1): no replays, the game's own frames only */
int g_kip_rtlog;        /* test (hfr rtlog <ticks>): log the render targets draws sample, and who drew them */
void kip_rtlog(u64 gva, u32 w, u32 h, u32 rw, u32 rh, u32 wtag, u32 now, u32 fmt) {
    static u64 seen[256]; static u32 nseen, seen_now;
    if (seen_now != now) nseen = 0, seen_now = now;
    for (u32 i = 0; i < nseen; i++) if (seen[i] == gva) return;
    if (nseen < 256) seen[nseen++] = gva;
    if (wtag == ~0u) { LOG("rtlog: tick %u %s%u samples %llx %ux%u FROM MEMORY (levels %u layers %u fmt %x)\n", now >> 4, now & 15 ? "replay " : "own ", now & 15, (unsigned long long)gva, w, h, rw, rh, fmt); return; }
    int d = (int)(now >> 4) - (int)(wtag >> 4);
    LOG("rtlog: tick %u %s%u samples %llx %ux%u (target %ux%u fmt %x) drawn by %s%s%u%s\n", now >> 4, now & 15 ? "replay " : "own ", now & 15, (unsigned long long)gva, w, h, rw, rh, fmt,
        d == 0 ? "this tick's " : d == 1 ? "LAST tick's " : "an older tick's ", wtag & 15 ? "replay " : "own frame ", wtag & 15, (wtag & 15) != 0 && d > 0 ? " <- a replay's picture read by a later tick" : "");
}
int g_kip_nolerp;       /* test: replays with the tick's own constants, nothing interpolated */
int g_kip_qlog;         /* test (hfr qlog N): log the next N flipped unit 4-vectors in lerped buffers */
int g_kip_lerpmask = ~0;  /* test (hfr lerpmask N): what is interpolated, bit 0 the camera buffer, bit 1+stage a draw's own buffers of that stage */
int g_kip_camdump;       /* test (hfr camdump N): log the camera buffer words that differ between ticks */
int g_kip_check;        /* test: count the replays' reads whose guest memory changed since the tick ("hfr check 1") */
volatile u64 g_kip_stats[17]; /* ticks, replays, cuts, draws matched, draws not, lerped buffers, skipped ticks, ms*1000,
                                 replay reads, changed, early lets go (GPU, game), draws snapped (too far apart) */
float g_kip_snapd = 40.0f;    /* two same-looking draws further apart than this (their own constants) aren't one thing moving */
static FILE* g_kdf;

/* ---------------------------------------------------------------- a tick's draws and their constants */
/* flat: 1 = drawn into the frame the game shows (its HUD, the last passes): not interpolated; 2 = uses the camera's
   constants (a thing in the world); 4 = matched to a draw too far away to be the same thing: its own constants snap */
typedef struct { u64 key; u32 cb0, ncb, flat; } KDraw;
/* the targets the game showed its last frames from: draws into them are the HUD and the final passes */
static u64 g_shown_gva[4];
typedef struct { u8 stage, slot; u16 pad; u32 size, off; u64 addr; } KCb;
typedef struct {
    KDraw* d; u32 nd, capd;
    KCb* c; u32 nc, capc;
    u8* pool; u32 np, capp;
    int ok;
    u32 vcb; u64 va; /* the camera's constants (the buffer most draws share): its index in c, ~0 = none; its address */
    /* the game writes more than one camera at that address in a tick (shadows, the Plasm Wraith's reflection, then
       the main view): each different content (a version), its first index in c and how many draws used it; and,
       found when the replays need it, the last tick's version that goes with it (-1: none, -2: not looked up yet) */
    u32 nv, vi[8], vn[8];
    int vmap[8];
} KTick;
static KTick g_t[2];
static int g_cur;
static int grow(void** p, u32* cap, u32 need, u32 each) {
    if (need <= *cap) return 1;
    u32 n = *cap ? *cap : 1024;
    while (n < need) n *= 2;
    void* q = realloc(*p, (size_t)n * each);
    if (!q) return 0;
    *p = q;
    *cap = n;
    return 1;
}

/* the methods of the tick, on the channel that draws */
typedef struct { u32 a, v; } KM; /* a: method | sub << 12 | last << 15 */
static KM* g_log;
static u32 g_nlog, g_caplog;
static int g_log_ok;
static GpuChannel* g_kch; /* the one channel logged (Pikmin 3 Deluxe draws on one) */
static GpuChannel* g_snap_start; /* the channel as the tick began */
static GpuChannel* g_snap_end;
static int g_have_start;

/* ---------------------------------------------------------------- the tick's syncpoint increments
   The game reuses the memory of a tick (its constants, vertices, texture tables) as soon as the tick's fences are
   reached, and a replay reads that memory after the tick. So the increments of a tick wait until its replays are
   recorded (kip_frame), unless something waits on one first: a GPU wait (gpu_park) or the game's (kip_cpu_wait, from
   the runtime's syncpoint ioctls) lets them all go at once, and that tick's replays read what's there then. */
#define DI_N 256
static u32 g_dinc[DI_N], g_ndinc;
volatile u32 g_kip_held[256]; /* increments held, by syncpoint */
volatile int g_kip_flush_asked;
static void incr_now(u32 id) {
    void kip_stream_incr_now(u32 id); /* gpu.c: what stream_incr did */
    kip_stream_incr_now(id);
}
void kip_flush_incr(void) {
    u32 n = g_ndinc;
    g_ndinc = 0;
    for (u32 i = 0; i < n; i++) {
        __atomic_sub_fetch(&g_kip_held[g_dinc[i] & 255], 1, __ATOMIC_SEQ_CST);
        incr_now(g_dinc[i]);
    }
    g_kip_flush_asked = 0;
}
/* a syncpoint increment of the stream: 1 = held for kip_frame */
int kip_incr(u32 id) {
    if (!g_kip_on || g_kip_replay) return 0;
    if (g_ndinc == DI_N) {
        g_kip_stats[10]++;
        kip_flush_incr();
    }
    __atomic_add_fetch(&g_kip_held[id & 255], 1, __ATOMIC_SEQ_CST);
    g_dinc[g_ndinc++] = id;
    return 1;
}
/* the GPU stream is about to wait on syncpoint id */
void kip_gpu_wait(u32 id) {
    if (g_ndinc && g_kip_held[id & 255]) {
        g_kip_stats[10]++;
        kip_flush_incr();
    }
}
/* the runtime's gpu_call when the game waits on a held syncpoint */
void kip_flush_call(void* arg) {
    (void)arg;
    if (g_ndinc) g_kip_stats[11]++;
    kip_flush_incr();
}

static u64 mix(u64 h, u64 v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); return h * 0xFF51AFD7ED558CCDull; }
static u32 g_draw_n;  /* draws since the tick began (in a replay, since it began) */
static u64 g_kip_key; /* the draw being made */

/* method_call's start: 1 = drop it */
int kip_method(GpuChannel* ch, u32 sub, u32 m, u32 v, int last) {
    if (g_kip_replay) {
        if (m < 0x40) return m != 0; /* the puller's semaphores and syncpoints; SET_OBJECT is the same as before */
        u32 cls = ch->sub_class[sub] & 0xFF;
        if (cls != 0x97) return 1;             /* compute, copies, 2D, inline-to-memory: the tick's results stay */
        return m == 0xB2 || m == 0x6C3 || m == 0x6C || m == 0x6D; /* syncpoint, report, inline-to-memory */
    }
    if (!g_kip_on) return 0;
    if (!g_kch) g_kch = ch;
    if (ch != g_kch) { g_log_ok = 0; return 0; } /* another channel draws too: no replay of this tick */
    if (g_nlog == g_caplog && !grow((void**)&g_log, &g_caplog, g_nlog + 1, sizeof *g_log)) { g_log_ok = 0; return 0; }
    g_log[g_nlog++] = (KM){m | sub << 12 | (last ? 1u << 15 : 0), v};
    return 0;
}

void kip_draw(GpuChannel* ch, int indexed, u32 first, u32 count, u32 base_vertex, u32 instances) {
    const u32* r = ch->r3d;
    u64 code = ((u64)r[0x582] << 32) | r[0x583];
    u64 ia = ((u64)r[0x5F2] << 32) | r[0x5F3];
    /* the first vertex stream too: a model's vertices stay where they are from tick to tick, an effect's or the HUD's
       are written anew each tick at another place, and those draws aren't matched (they show the tick's own) */
    u64 vs0 = ((u64)r[0x701] << 32) | r[0x702];
    u64 k = mix(mix(mix(mix(mix(mix(0, code + r[0x811]), code + r[0x851]), indexed ? ia : 0), first | (u64)count << 32),
                    base_vertex | (u64)instances << 32), vs0);
    g_kip_key = k;
    g_draw_n++;
    if (g_kip_on && !g_kip_replay) {
        KTick* t = &g_t[g_cur];
        u64 rt0 = ((u64)r[0x800] << 32) | r[0x801];
        u32 flat = rt0 && (rt0 == g_shown_gva[0] || rt0 == g_shown_gva[1] || rt0 == g_shown_gva[2] || rt0 == g_shown_gva[3]);
        if (grow((void**)&t->d, &t->capd, t->nd + 1, sizeof *t->d)) t->d[t->nd++] = (KDraw){k, t->nc, 0, flat};
        else t->ok = 0;
    }
    if (g_kdf) {
        u64 vb0 = ((u64)r[0x701] << 32) | r[0x702];
        u32 rec[16] = {0x44524157u, g_draw_n, (u32)k, (u32)(k >> 32), r[0x811], r[0x851], (u32)ia, first, count,
                       base_vertex, instances, (u32)vb0, (u32)(vb0 >> 32), (u32)indexed};
        fwrite(rec, 4, 16, g_kdf);
    }
}

/* ---------------------------------------------------------------- replays */
static u32* g_match;   /* by draw of the current tick: the last tick's draw, or ~0 */
static u32 g_capmatch;
static float g_alpha;
/* buffers made this replay, by the pair of captured buffers they are made from */
#define LC_N 4096
static struct { u32 a, b, gen; VkBuffer buf; u64 off; } g_lc[LC_N];
static u32 g_lc_gen;

/* a word worth interpolating: 0, or a float between 2^-63 and 2^64 in size. Constant buffers also hold integers, such
   as texture handles (texture and sampler numbers, e.g. 09745ca0): read as floats they're tiny (or huge), and
   blending two of them gives a handle to some other texture (the Plasm Wraith went black or spotted at 144). No
   real position, colour or weight is that small or large */
static int is_num(u32 w) { u32 e = (w >> 23) & 0xFF; return (w & 0x7FFFFFFF) == 0 || (e >= 0x40 && e <= 0xBF); }
static const KCb* find_cb(const KTick* t, const KDraw* d, int stage, int slot) {
    for (u32 j = 0; j < d->ncb; j++) {
        const KCb* c = &t->c[d->cb0 + j];
        if (c->stage == stage && c->slot == slot) return c;
    }
    return NULL;
}

/* two versions of the camera buffer: how far apart (its floats, summed) */
static double cam_dist(const KTick* t, u32 kt, const KTick* p, u32 kp) {
    const KCb *a = &t->c[t->vi[kt]], *b = &p->c[p->vi[kp]];
    if (a->size != b->size) return 1e30;
    const u32 *wa = (const u32*)(t->pool + a->off), *wb = (const u32*)(p->pool + b->off);
    double s = 0;
    for (u32 j = 0; j < a->size / 4; j++)
        if (wa[j] != wb[j]) {
            if (!is_num(wa[j]) || !is_num(wb[j])) return 1e30;
            float x, y;
            memcpy(&x, &wa[j], 4);
            memcpy(&y, &wb[j], 4);
            s += fabs((double)x - y);
        }
    return s;
}
/* the last tick's camera buffer to interpolate a draw's from: the version of it closest to the draw's own, if the
   draw's is also the closest to that one (else none: the draw shows its tick's own, as at 30) */
static const KCb* cam_pair(KTick* t, const KTick* p, const KCb* b) {
    u32 kt = 0;
    for (; kt < t->nv; kt++) {
        const KCb* v = &t->c[t->vi[kt]];
        if (v->size == b->size && !memcmp(t->pool + v->off, t->pool + b->off, b->size)) break;
    }
    if (kt == t->nv || !p->nv) return NULL;
    if (t->vmap[kt] == -2) {
        u32 kp = 0;
        double best = 1e30;
        for (u32 k = 0; k < p->nv; k++) {
            double d = cam_dist(t, kt, p, k);
            if (d < best) best = d, kp = k;
        }
        int ok = best < 1e30;
        for (u32 k = 0; k < t->nv && ok; k++)
            if (k != kt && cam_dist(t, k, p, kp) < best) ok = 0;
        t->vmap[kt] = ok ? (int)kp : -1;
    }
    return t->vmap[kt] >= 0 ? &p->c[p->vi[t->vmap[kt]]] : NULL;
}

/* cb_get's start: -1 = the renderer's own (all but replays) */
int kip_cb(const GpuChannel* ch, int stage, int i, u32 sz, VkBuffer* buf, u64* off) {
    u64 a = ch->cbind[stage][i];
    if (g_kip_replay) {
        KTick *t = &g_t[g_cur], *p = &g_t[g_cur ^ 1];
        u32 di = g_draw_n - 1;
        if (di >= t->nd || t->d[di].key != g_kip_key) return -1;
        const KCb* b = find_cb(t, &t->d[di], stage, i);
        if (!b || b->size < sz) return -1;
        /* the camera's buffer goes between the ticks' cameras for every draw in the world, matched or not; a draw's
           own buffers only for a draw in the world matched to one close by. The rest (the HUD, effects made anew each
           tick) show the tick's own */
        u32 fl = t->d[di].flat;
        const KCb* q = NULL;
        if (!(fl & 1)) {
            if (t->vcb != ~0u && p->vcb != ~0u && b->addr == t->va) q = cam_pair(t, p, b);
            else if ((fl & 6) == 2 && g_match[di] != ~0u) q = find_cb(p, &p->d[g_match[di]], stage, i);
        }
        if (q && q->size != b->size) q = NULL;
        if (g_kip_camdump > 0 && q && b->addr == t->va && g_alpha < .3f) {
            /* test (hfr camdump N): the camera buffer's words that differ between the two ticks, N times */
            g_kip_camdump--;
            const u32 *wa = (const u32*)(p->pool + q->off), *wb = (const u32*)(t->pool + b->off);
            char ln[256]; int o = 0, nd = 0;
            ln[0] = 0;
            for (u32 j = 0; j < b->size / 4; j++)
                if (wa[j] != wb[j]) {
                    nd++;
                    o += snprintf(ln + o, sizeof ln - o, " %u:%08x>%08x", j, wa[j], wb[j]);
                    if (o > 180) { LOG("hfr camdump (size %u):%s\n", b->size, ln); o = 0; ln[0] = 0; }
                }
            LOG("hfr camdump (size %u):%s  [%d words differ]\n", b->size, ln, nd);
        }
        if (q && !(g_kip_lerpmask & (b->addr == t->va ? 1 : 2 << stage))) q = NULL; /* test bisect */
        u32 h = (b->off * 2654435761u ^ (q ? q->off + 1 : 0)) & (LC_N - 1);
        for (u32 n = 0; n < 8; n++, h = (h + 1) & (LC_N - 1)) {
            if (g_lc[h].gen != g_lc_gen) break;
            if (g_lc[h].b == b->off && g_lc[h].a == (q ? q->off + 1 : 0)) {
                *buf = g_lc[h].buf;
                *off = g_lc[h].off;
                return 1;
            }
        }
        u8* o = vk_stage(sz, vk_stage_align(), buf, off);
        if (!o) return 0;
        const u8* bb = t->pool + b->off;
        if (g_kip_check) { static u8 chk[65536]; if (sz <= sizeof chk && b->addr) { gmem_read(b->addr, chk, sz); g_kip_stats[8]++; if (memcmp(chk, bb, sz)) g_kip_stats[9]++; } } /* test: guest memory changed under the replay */
        if (!q || g_kip_nolerp || !memcmp(bb, p->pool + q->off, sz))
            memcpy(o, bb, sz);
        else {
            const u32* wa = (const u32*)(p->pool + q->off);
            const u32* wb = (const u32*)bb;
            u32* wo = (u32*)o;
            if (g_kip_qlog > 0) { /* test (hfr qlog N): unit 4-vectors whose two ticks point opposite ways */
                const float* fa = (const float*)wa; const float* fb = (const float*)wb;
                for (u32 j = 0; j + 4 <= sz / 4; j += 4) {
                    float la = 0, lb = 0, dt = 0;
                    for (int c = 0; c < 4; c++) { la += fa[j + c] * fa[j + c]; lb += fb[j + c] * fb[j + c]; dt += fa[j + c] * fb[j + c]; }
                    if (la > .9f && la < 1.1f && lb > .9f && lb < 1.1f && dt < 0 && g_kip_qlog > 0) {
                        g_kip_qlog--;
                        LOG("hfr qlog: draw key %08x stage %d slot %d word %u: %.3f %.3f %.3f %.3f -> %.3f %.3f %.3f %.3f (dot %.2f)\n",
                            (unsigned)t->d[di].key, stage, i, j, fa[j], fa[j + 1], fa[j + 2], fa[j + 3], fb[j], fb[j + 1], fb[j + 2], fb[j + 3], dt);
                    }
                }
            }
            for (u32 j = 0; j < sz / 4; j++) {
                u32 x = wa[j], y = wb[j];
                if (x == y || !is_num(x) || !is_num(y)) wo[j] = y;
                else {
                    float fx, fy, f;
                    memcpy(&fx, &x, 4);
                    memcpy(&fy, &y, 4);
                    f = fx + (fy - fx) * g_alpha;
                    memcpy(&wo[j], &f, 4);
                    if (g_kip_qlog > 0) { /* test: lerps of words that may not be floats (huge, tiny, non-finite result) */
                        float ax = fabsf(fx), ay = fabsf(fy);
                        int odd = !isfinite(f) ? 1 : (ax > 1e18f || ay > 1e18f) ? 2 : 0;
                        if (odd) {
                            g_kip_qlog--;
                            LOG("hfr qlog: draw key %08x stage %d slot %d word %u: %08x -> %08x (%g -> %g) kind %d\n",
                                (unsigned)t->d[di].key, stage, i, j, x, y, fx, fy, odd);
                        }
                    }
                }
            }
            g_kip_stats[5]++;
        }
        if (g_lc[h].gen != g_lc_gen || 1) g_lc[h] = (typeof(g_lc[0])){q ? q->off + 1 : 0, b->off, g_lc_gen, *buf, *off};
        return 1;
    }
    if (g_kip_on && a && sz) {
        KTick* t = &g_t[g_cur];
        if (!t->nd) return -1;
        KDraw* d = &t->d[t->nd - 1];
        if (find_cb(t, d, stage, i)) return -1; /* the draw made again (render.c's retry) */
        if (!grow((void**)&t->c, &t->capc, t->nc + 1, sizeof *t->c) ||
            !grow((void**)&t->pool, &t->capp, t->np + sz + 16, 1)) {
            t->ok = 0;
            return -1;
        }
        gmem_read(a, t->pool + t->np, sz);
        t->c[t->nc++] = (KCb){(u8)stage, (u8)i, 0, sz, t->np, a};
        t->np += (sz + 15) & ~15u;
        d->ncb++;
    }
    if (g_kdf && a) {
        u32 n = sz > 4096 ? 4096 : sz;
        u32 rec[8] = {0x43425546u, g_draw_n, (u32)stage, (u32)i, (u32)a, (u32)(a >> 32), sz, n};
        fwrite(rec, 4, 8, g_kdf);
        u8 tmp[4096];
        gmem_read(a, tmp, n);
        fwrite(tmp, 1, n, g_kdf);
    }
    return -1;
}

/* the distance between two draws' constants, on the buffers they both have */
static double cb_dist(const KTick* t, const KDraw* d, const KTick* p, const KDraw* e) {
    double s = 0;
    for (u32 j = 0; j < d->ncb; j++) {
        const KCb* b = &t->c[d->cb0 + j];
        if (t->vcb != ~0u && b->addr == t->va) continue; /* the camera: the same for all */
        const KCb* a = find_cb(p, e, b->stage, b->slot);
        if (!a || a->size != b->size) continue;
        const float* fa = (const float*)(p->pool + a->off);
        const float* fb = (const float*)(t->pool + b->off);
        u32 n = b->size / 4 > 64 ? 64 : b->size / 4;
        for (u32 k = 0; k < n; k++) {
            u32 x, y;
            memcpy(&x, &fa[k], 4);
            memcpy(&y, &fb[k], 4);
            if (x != y && is_num(x) && is_num(y)) s += fabs((double)fa[k] - fb[k]);
        }
    }
    return s;
}

/* each draw of this tick to one of the last tick's: the same key, the closest constants first */
static void match_draws(void) {
    KTick *t = &g_t[g_cur], *p = &g_t[g_cur ^ 1];
    if (!grow((void**)&g_match, &g_capmatch, t->nd + 1, 4)) return;
    /* the last tick's draws by key: an open table of chains */
    static u32* head;
    static u32* next;
    static u8* used;
    static u32 caph, capn;
    u32 hn = 1;
    while (hn < p->nd * 2 + 16) hn *= 2;
    if (!grow((void**)&head, &caph, hn, 4) || !grow((void**)&next, &capn, p->nd + 1, 4)) return;
    used = realloc(used, p->nd + 1);
    if (!used) return;
    memset(used, 0, p->nd + 1);
    memset(head, 0xFF, hn * 4);
    for (u32 j = p->nd; j-- > 0;) {
        u32 h = (u32)(p->d[j].key ^ p->d[j].key >> 29) & (hn - 1);
        next[j] = head[h];
        head[h] = j;
    }
    u32 matched = 0;
    for (u32 i = 0; i < t->nd; i++) {
        u32 h = (u32)(t->d[i].key ^ t->d[i].key >> 29) & (hn - 1), best = ~0u, n = 0;
        double bd = 1e30;
        for (u32 j = head[h]; j != ~0u; j = next[j]) {
            if (p->d[j].key != t->d[i].key || used[j]) continue;
            if (best == ~0u) best = j;
            if (++n > 48) break; /* a long run: in order */
            double dd = cb_dist(t, &t->d[i], p, &p->d[j]);
            if (dd < bd) bd = dd, best = j;
            if (dd == 0) break;
        }
        g_match[i] = best;
        if (best != ~0u) {
            used[best] = 1, matched++;
            /* several alike (an effect's sprites, a group of Pikmin) and the closest still far: not the same one */
            if (n > 1 && bd > g_kip_snapd) t->d[i].flat |= 4, g_kip_stats[12]++;
        }
    }
    g_kip_stats[3] += matched;
    g_kip_stats[4] += t->nd - matched;
}

/* the tick's camera constants: the buffer the most draws share (at least 48 bytes, at least 8 draws), and which
   draws use it */
static void find_view(KTick* t) {
    enum { HN = 8192 };
    static u64 ha[HN];
    static u32 hc[HN], hi[HN];
    memset(hc, 0, sizeof hc);
    u32 best_n = 0, bi = ~0u, lim = t->nc < 6000 ? t->nc : 6000;
    for (u32 i = 0; i < lim; i++) {
        const KCb* c = &t->c[i];
        if (c->size < 48 || !c->addr) continue;
        u32 h = (u32)((c->addr >> 4) * 2654435761u) & (HN - 1);
        while (hc[h] && ha[h] != c->addr) h = (h + 1) & (HN - 1);
        if (!hc[h]) ha[h] = c->addr, hi[h] = i;
        if (++hc[h] > best_n) best_n = hc[h], bi = hi[h];
    }
    t->vcb = best_n >= 8 ? bi : ~0u;
    t->va = t->vcb != ~0u ? t->c[bi].addr : 0;
    t->nv = 0;
    if (t->vcb == ~0u) return;
    /* its versions; the camera is the one the most draws use */
    for (u32 i = 0; i < t->nc; i++) {
        const KCb* c = &t->c[i];
        if (c->addr != t->va) continue;
        u32 k = 0;
        for (; k < t->nv; k++) {
            const KCb* v = &t->c[t->vi[k]];
            if (v->size == c->size && !memcmp(t->pool + v->off, t->pool + c->off, c->size)) break;
        }
        if (k == t->nv) {
            if (t->nv == 8) continue;
            t->vi[k] = i, t->vn[k] = 0, t->vmap[k] = -2, t->nv++;
        }
        t->vn[k]++;
    }
    u32 bv = 0;
    for (u32 k = 1; k < t->nv; k++)
        if (t->vn[k] > t->vn[bv]) bv = k;
    if (t->nv) t->vcb = t->vi[bv];
    if (g_kip_camdump > 0 && t->nv > 1) {
        char ln[160]; int o = 0;
        for (u32 k = 0; k < t->nv; k++) o += snprintf(ln + o, sizeof ln - o, " %u", t->vn[k]);
        LOG("hfr camdump: %u camera versions at %llx, draws each:%s (the camera: %u)\n", t->nv, (unsigned long long)t->va, ln, bv);
    }
    for (u32 d = 0; d < t->nd; d++)
        for (u32 j = 0; j < t->d[d].ncb; j++)
            if (t->c[t->d[d].cb0 + j].addr == t->va) { t->d[d].flat |= 2; break; }
}

/* the view matrix (the camera's constants, as 3x4): a cut when it turns or moves more than a camera does */
static int camera_cut(void) {
    KTick *t = &g_t[g_cur], *p = &g_t[g_cur ^ 1];
    if (t->vcb == ~0u || p->vcb == ~0u) return 0;
    const KCb *b = &t->c[t->vcb], *a = &p->c[p->vcb];
    if (a->size != b->size) return 1;
    const float* fa = (const float*)(p->pool + a->off);
    const float* fb = (const float*)(t->pool + b->off);
    float rot = 0, mov = 0;
    for (int k = 0; k < 12; k++)
        if ((k & 3) != 3) {
            float dd = fabsf(fa[k] - fb[k]);
            rot = dd > rot ? dd : rot;
        }
    /* the camera's position, -R^T t (the matrix's translation alone changes a lot when the camera turns far from the
       world's origin) */
    for (int j = 0; j < 3; j++) {
        float ea = 0, eb = 0;
        for (int i = 0; i < 3; i++) ea -= fa[i * 4 + j] * fa[i * 4 + 3], eb -= fb[i * 4 + j] * fb[i * 4 + 3];
        float dd = fabsf(ea - eb);
        mov = dd > mov ? dd : mov;
    }
    int cut = rot > 0.3f || mov > 150.0f || rot != rot || mov != mov;
    static int nlog;
    if (cut && nlog < 40) {
        nlog++;
        LOG("hfr: cut: view %llx (%u bytes, %u draws) was %llx (%u); turned %.3f moved %.1f; m0 %.3f %.3f %.3f %.1f -> %.3f %.3f %.3f %.1f\n",
            (unsigned long long)t->va, b->size, t->nd, (unsigned long long)p->va, a->size, rot, mov, fa[0], fa[1], fa[2], fa[3],
            fb[0], fb[1], fb[2], fb[3]);
    }
    return cut;
}

/* the performance overlay (runtime/perf_koppile.c): the graphics card's own memory, its largest device-local heap */
u64 kip_vram_total(void) {
    if (!g_vk.phys) return 0;
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(g_vk.phys, &mp);
    u64 b = 0;
    for (u32 i = 0; i < mp.memoryHeapCount; i++)
        if ((mp.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && mp.memoryHeaps[i].size > b) b = mp.memoryHeaps[i].size;
    return b;
}

/* ---------------------------------------------------------------- the frames shown */
typedef struct { Surf s; int made; } KImg;
#define KQ 4   /* ticks in flight to the presenter */
#define KIMG 8 /* frames a tick at most: 240 a second */
static struct {
    volatile u32 seq;    /* the tick these hold, once done */
    u32 n;               /* images: the in-betweens, then the game's frame (when one lands on the tick) */
    KImg img[KIMG];
} g_out[KQ];
static PMutex g_out_lk = PMUTEX_INIT;
static PCond g_out_cv;
static int g_out_cv_init;

static int img_ready(KImg* k, const Surf* src) {
    if (k->made && k->s.sw == src->sw && k->s.sh == src->sh && k->s.f.vk == src->f.vk) return 1;
    if (k->made) {
        vk_finish();
        vmaDestroyImage(g_vk.vma, k->s.img, k->s.mem);
        k->made = 0;
    }
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                            .imageType = VK_IMAGE_TYPE_2D,
                            .format = src->f.vk,
                            .extent = {src->sw, src->sh, 1},
                            .mipLevels = 1,
                            .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                     VK_IMAGE_USAGE_SAMPLED_BIT,
                            .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VmaAllocationCreateInfo aci = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    memset(&k->s, 0, sizeof k->s);
    if (!VK_OK(vmaCreateImage(g_vk.vma, &ii, &aci, &k->s.img, &k->s.mem, NULL))) return 0;
    k->s.w = src->w;
    k->s.h = src->h;
    k->s.sw = src->sw;
    k->s.sh = src->sh;
    k->s.layers = k->s.levels = 1;
    k->s.f = src->f;
    k->s.type = VK_IMAGE_VIEW_TYPE_2D;
    k->s.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    k->made = 1;
    return 1;
}
static void img_copy(KImg* k, Surf* src) {
    VkCommandBuffer cb = vk_cmd();
    vk_render_end();
    vk_surf_use(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT);
    vk_surf_use(cb, &k->s, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy c = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                     .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                     .extent = {src->sw, src->sh, 1}};
    rec_CmdCopyImage(cb, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, k->s.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     1, &c);
}

/* ---------------------------------------------------------------- what carries over from tick to tick
   Some of the game's passes read a render target drawn in the tick before: its light adaptation (1x1), a ping-pong
   simulation (256x256), its afterimage of the scene. A replay runs those passes too, so the next tick read a replay's
   picture of them: on the title screen the light went green and the scene got a see-through second copy, at every rate
   above 30. Such targets (seen when the game's own frame samples one a replay drew last) are copied before the replays
   and put back after, so the next tick reads what the game itself drew */
#define KHIST 24
static struct {
    u64 gva;
    u32 w, h;
    KImg save;
    int saved;
} g_hist[KHIST];
static int g_nhist;
int g_kip_hist = 1; /* test (hfr hist 0): off */
void kip_rt_sampled(Surf* rt) {
    if (!g_kip_on || g_kip_replay || !g_kip_hist || !rt || rt->f.depth || rt->layers != 1) return;
    if (!(rt->kip_wtag & 15) || (rt->kip_wtag >> 4) == (g_kip_tag >> 4)) return; /* not a replay's, from a tick before */
    for (int i = 0; i < g_nhist; i++)
        if (g_hist[i].gva == rt->gva && g_hist[i].w == rt->w && g_hist[i].h == rt->h) return;
    if (g_nhist >= KHIST) return;
    g_hist[g_nhist].gva = rt->gva;
    g_hist[g_nhist].w = rt->w;
    g_hist[g_nhist].h = rt->h;
    g_nhist++;
    LOG("hfr: the render target at %llx (%ux%u) carries over from tick to tick: replays leave it as the game drew it\n",
        (unsigned long long)rt->gva, rt->w, rt->h);
}
static Surf* hist_rt(int i) {
    Surf* rt = vk_rt_find(g_hist[i].gva);
    if (!rt || rt->w != g_hist[i].w || rt->h != g_hist[i].h || rt->f.depth || rt->layers != 1 ||
        rt->layout == VK_IMAGE_LAYOUT_UNDEFINED)
        return NULL;
    return rt;
}
static void hist_save(void) {
    for (int i = 0; i < g_nhist; i++) {
        Surf* rt = hist_rt(i);
        g_hist[i].saved = rt && img_ready(&g_hist[i].save, rt);
        if (g_hist[i].saved) img_copy(&g_hist[i].save, rt);
    }
}
static void hist_restore(void) {
    for (int i = 0; i < g_nhist; i++) {
        Surf* rt = g_hist[i].saved ? hist_rt(i) : NULL;
        KImg* k = &g_hist[i].save;
        if (!rt || k->s.sw != rt->sw || k->s.sh != rt->sh || k->s.f.vk != rt->f.vk) continue;
        VkCommandBuffer cb = vk_cmd();
        vk_render_end();
        vk_surf_use(cb, &k->s, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                    VK_ACCESS_2_TRANSFER_READ_BIT);
        vk_surf_use(cb, rt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageCopy c = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                         .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                         .extent = {rt->sw, rt->sh, 1}};
        rec_CmdCopyImage(cb, k->s.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         1, &c);
        vk_surf_wrote(rt); /* its copies are out of date; tagged as the game's own again */
        g_hist[i].saved = 0;
    }
}

/* the presenter: the images of tick seq, once its frame mark has run (0 = not there: show the game's buffer) */
int kip_images(u32 seq, Surf** out, int max, u64 timeout_ns) {
    u64 end = plat_ns() + timeout_ns;
    pm_lock(&g_out_lk);
    for (;;) {
        for (int q = 0; q < KQ; q++)
            if (g_out[q].seq == seq) {
                int n = 0;
                for (u32 i = 0; i < g_out[q].n && n < max; i++) out[n++] = &g_out[q].img[i].s;
                pm_unlock(&g_out_lk);
                return n;
            }
        int newer = 0; /* the ring has moved past it (the presenter fell KQ ticks behind): not coming */
        for (int q = 0; q < KQ; q++) newer += g_out[q].seq && (i32)(g_out[q].seq - seq) > 0;
        if (newer >= KQ - 1) break;
        u64 now = plat_ns();
        if (now >= end) break;
        pc_wait(&g_out_cv, &g_out_lk, (i64)(end - now));
    }
    pm_unlock(&g_out_lk);
    return 0;
}

static void restore_channel(GpuChannel* ch, const GpuChannel* from) {
    u32* ii = ch->inline_indices;
    u32 in = ch->inline_n, ic = ch->inline_cap;
    GpuI2m i2m = ch->i2m;
    memcpy(ch, from, sizeof *ch);
    ch->inline_indices = ii;
    ch->inline_n = in;
    ch->inline_cap = ic;
    ch->i2m = i2m;
    ch->r3d_dirty = ~0u;
}

static void tick_reset(KTick* t) {
    t->nd = t->nc = t->np = 0;
    t->ok = 1;
    t->vcb = ~0u;
    t->va = 0;
}

/* frames a tick, as many as the GPU thread has time for. The game must keep its 30 ticks a second: when the ticks come
   further apart than that (the GPU thread is the one holding them up: the game's own work plus the replays), one
   in-between fewer; when they're on time again, one more is tried now and then (less often each time it didn't hold) */
static float adapt_r(u64 now) {
    static float eff, want, bad; /* bad: a level that was tried and didn't hold (0 none) */
    static int probing, nt, lnt;
    static u32 bad_wait = 150, since;
    static u64 last, sum, lsum;
    float r = g_kip_r;
    if (r < 1) r = 1;
    if (r > KIMG) r = KIMG;
    if (r != want) want = r, eff = r, bad = 0, bad_wait = 150, probing = 0, since = 0, nt = 0, sum = 0;
    if (since == 0) lsum = 0, lnt = 0; /* a new rate, or the frames a tick just changed */
    if (last && now - last < 100000000ull) sum += now - last, nt++, lsum += now - last, lnt++; /* a pause or a load isn't a slow tick */
    last = now;
    since++;
    if (nt == 30) {
        double avg = sum / 30.0 / 1e6;
        /* and over 5 s: a little slow for long (29.3 ticks a second) is slow too */
        int slow_long = lnt >= 150 && lsum / (double)lnt / 1e6 > 33.75;
        if (lnt >= 150) lsum = 0, lnt = 0;
        float up = floorf(eff) + 1 > want ? want : floorf(eff) + 1;
        if ((avg > 34.3 || slow_long) && eff > 1) {
            /* a level that was being tried: tried again less and less often (the Story areas' load changes as you
               walk, and one that held a few seconds, then slowed the game, every 20 s cost it 7% of its speed at 144
               on the test PC). Other drops (loading, a busy moment) don't slow the climb back */
            if (probing) bad = eff, bad_wait = bad_wait * 2 > 3600 ? 3600 : bad_wait * 2;
            eff = ceilf(eff) - 1; /* whole frames a tick from here down: 4.8 -> 4 -> 3 */
            if (eff < 1) eff = 1;
            probing = 0;
            since = 0;
            LOG("hfr: the GPU thread is behind (a tick every %.1f ms): %.1f frames a tick for now\n", avg, eff);
        } else if (avg < 33.8 && eff < want && since >= (up == bad ? bad_wait : 90u)) {
            eff = up;
            probing = 1;
            since = 0;
        } else if (probing && since >= 900) { /* held for 30 s */
            probing = 0;
            if (bad && eff >= bad) bad = 0, bad_wait = 150;
        }
        nt = 0;
        sum = 0;
    }
    g_kip_stats[14] = (u64)(eff * 100 + .5f);
    g_kip_reff = eff;
    return eff;
}

/* the frame mark: the GPU thread has run every command of the tick (gpu_call from the runtime's QueueBuffer). addr,
   w, h: the buffer the game presents it from */
void kip_frame(u32 seq, u64 addr, u32 w, u32 h) {
    if (g_kdf) {
        u32 rec[4] = {0x4652414Du, seq, g_draw_n, 0};
        fwrite(rec, 4, 4, g_kdf);
        if (--g_kip_dump <= 0) {
            fclose(g_kdf);
            g_kdf = NULL;
            LOG("hfr: dump written\n");
        }
    } else if (g_kip_dump > 0) {
        g_kdf = fopen("kipdump.bin", "wb");
        if (!g_kdf) g_kip_dump = 0;
    }
    if (!g_kip_on) {
        g_draw_n = 0;
        kip_flush_incr(); /* frame_mode changed with some held */
        return;
    }
    if (!g_out_cv_init) {
        pc_init(&g_out_cv);
        g_out_cv_init = 1;
    }
    u64 t0 = plat_ns();
    GpuChannel* ch = g_kch;
    if (ch) {
        r3d_const_flush(ch); /* a draw held for merging belongs to this tick */
        r3d_pending_flush();
    }
    KTick *t = &g_t[g_cur], *p = &g_t[g_cur ^ 1];
    /* where this tick's frames fall between the last tick (0) and this one (1): 1/r apart, carried across ticks so the
       spacing stays even when r isn't whole (4.8 at 144: 5, 5, 5, 5, 4 frames a tick, each at its own point). The one
       that lands on 1 is the game's own frame; the others are replays at their alpha */
    float r = adapt_r(t0);
    int q = seq % KQ, n = 0;
    static double next_a = 1; /* the next frame's alpha */
    double d = 1.0 / r;
    if (next_a > d + 1e-6 || next_a <= 1e-6) next_a = d;
    float al[KIMG];
    int na = 0;
    for (double a = next_a; a <= 1 + 1e-4 && na < KIMG; a += d) al[na++] = a > 1 - 1e-4 ? 1.0f : (float)a;
    int own = na && al[na - 1] == 1.0f, nrep = own ? na - 1 : na, lerped = 0;
    g_kip_stats[0]++;
    pm_lock(&g_out_lk);
    g_out[q].seq = 0;
    pm_unlock(&g_out_lk);
    if (!g_snap_start) g_snap_start = malloc(sizeof(GpuChannel));
    if (!g_snap_end) g_snap_end = malloc(sizeof(GpuChannel));
    /* vk_lock only around the copies: the presenter shows the last tick's images while this one's replays run */
    vk_lock();
    Surf* src = w && h ? vk_rt_for_cpu(addr, w, h) : NULL;
    if (src && src->gva != g_shown_gva[0] && src->gva != g_shown_gva[1] && src->gva != g_shown_gva[2] &&
        src->gva != g_shown_gva[3]) {
        memmove(g_shown_gva + 1, g_shown_gva, 3 * sizeof *g_shown_gva);
        g_shown_gva[0] = src->gva;
    }
    if (t->ok) find_view(t);
    int can = !g_kip_norep && nrep > 0 && ch && src && g_have_start && g_log_ok && t->ok && p->ok && t->nd && p->nd &&
              g_snap_start && g_snap_end;
    if (can) match_draws();
    if (can && camera_cut()) {
        g_kip_stats[2]++;
        can = 0;
    }
    if (can) {
        for (int k = 0; k < nrep; k++)
            if (!img_ready(&g_out[q].img[k], src)) can = 0;
    }
    int oslot = can ? na - 1 : 0;
    int have = src && img_ready(&g_out[q].img[oslot], src);
    if (have && (!can || own)) img_copy(&g_out[q].img[oslot], src); /* the game's own frame, shown last */
    vk_unlock();
    u64 tp[6] = {plat_ns(), 0, 0, 0, 0, 0}; /* test: where a long tick goes */
    if (have) {
        if (can) {
            memcpy(g_snap_end, ch, sizeof *ch);
            vk_lock();
            hist_save();
            vk_unlock();
            for (int k = 0; k < nrep; k++) {
                restore_channel(ch, g_snap_start);
                g_alpha = al[k];
                g_lc_gen++;
                g_kip_replay = 1;
                g_kip_tag = g_kip_tickno * 16 + k + 1;
                g_draw_n = 0;
                for (u32 i = 0; i < g_nlog; i++)
                    kip_method_call(ch, (g_log[i].a >> 12) & 7, g_log[i].a & 0xFFF, g_log[i].v, (g_log[i].a >> 15) & 1);
                r3d_const_flush(ch);
                r3d_pending_flush();
                g_kip_replay = 0;
                g_kip_tag = g_kip_tickno * 16;
                u64 tr = plat_ns();
                vk_lock();
                src = vk_rt_for_cpu(addr, w, h); /* the same target, looked up again (nothing held it) */
                if (src && img_ready(&g_out[q].img[k], src)) img_copy(&g_out[q].img[k], src);
                vk_unlock();
                if (k < 3) tp[k + 1] = (plat_ns() - tr) << 32 | ((tr - tp[0]) / 1000 & 0xFFFFFFFF);
                g_kip_stats[1]++;
            }
            restore_channel(ch, g_snap_end);
            vk_lock();
            hist_restore();
            vk_unlock();
            n = na;
            lerped = 1;
        } else
            n = 1;
    } else
        g_kip_stats[6]++;
    /* the next tick's first alpha: on from this tick's last frame, or from the tick itself when this one was shown plain */
    next_a = lerped ? (own ? d : al[na - 1] + d - 1) : d;
    kip_flush_incr(); /* the tick's fences, after its replays read its memory */
    pm_lock(&g_out_lk);
    g_out[q].n = (u32)n;
    g_out[q].seq = seq;
    pc_broadcast(&g_out_cv);
    pm_unlock(&g_out_lk);
    /* the next tick starts here: its channel state, a new log, this tick's draws become the last tick's */
    if (!++g_kip_tickno) g_kip_tickno = 1;
    g_kip_tag = g_kip_tickno * 16;
    if (g_kip_rtlog > 0) g_kip_rtlog--;
    if (ch && g_snap_start) {
        memcpy(g_snap_start, ch, sizeof *ch);
        g_have_start = 1;
    }
    g_nlog = 0;
    g_log_ok = 1;
    g_cur ^= 1;
    tick_reset(&g_t[g_cur]);
    g_draw_n = 0;
    u64 us = (plat_ns() - t0) / 1000;
    g_kip_stats[7] += us;
    if (us > g_kip_stats[13]) g_kip_stats[13] = us; /* the longest, since the runtime's last stats line */
    if (us > 60000)
        LOG("hfr: long tick %.1f ms: before the replays %.1f, replays end at %.1f %.1f %.1f ms (their copies' lock %.1f %.1f %.1f)\n",
            us / 1000.0, (tp[0] - t0) / 1e6, (u32)tp[1] / 1000.0, (u32)tp[2] / 1000.0, (u32)tp[3] / 1000.0,
            (tp[1] >> 32) / 1e6, (tp[2] >> 32) / 1e6, (tp[3] >> 32) / 1e6);
}
