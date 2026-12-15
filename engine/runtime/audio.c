// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the mixer and the RequestUpdate layout (runtime/services/audio.c),
// itself modelled on Ryujinx's AudioRenderer. Copyright (c) Ryujinx Team and Contributors (MIT).
// Copyright (c) 2026 Koppile contributors (MIT): 32-bit guest addresses, Windows timing, the output split.
//
// audren:u, the audio renderer. A CPU mixer: voices decode their PCM16 / DSP ADPCM / float wave buffers, resample
// to the renderer's rate (4-point Hermite), run their two biquad filters and mix into their destination mix's buffers
// with ramped volumes; sub mixes route into their destination, deepest first; the final mix feeds the device sink,
// downmixed to stereo and played through runtime/gfx/audio_out.c (SDL3). The game's audio thread is paced by the
// renderer's event, signalled once per audio frame (240 samples at 48 kHz, 5 ms) as the device takes the samples.
// Command numbers and the parameter layout are the public Horizon interfaces (switchbrew-level facts).
// Effects: Aux (type 2) hands a mix's buffers to the game through rings in guest memory and mixes back what the game
// returns (Pikmin 3 runs its own reverb that way); other types are logged and passed through. Splitters: not done.
// KOPPILE_AUDIO_WAV=<file> writes what is played (float stereo WAV); KOPPILE_NO_AUDIO=1 plays nothing.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "ipc.h"

#define WB_COUNT 4
#define MIXBUF_MAX 24
#define HIST 4
#define MAX_N 4096

// The output (runtime/gfx/audio_out.c, linked into the engine only): test hosts get silence and a clock.
__attribute__((weak)) void *audio_out_open(uint32_t rate, int channels) { (void)rate; (void)channels; return NULL; }
__attribute__((weak)) int audio_out_queued(void *st) { (void)st; return 0; }
__attribute__((weak)) void audio_out_put(void *st, const float *s, int bytes) { (void)st; (void)s; (void)bytes; }
__attribute__((weak)) int audio_out_period(void *st, uint32_t rate) { (void)st; (void)rate; return 0; }

typedef struct {
    uint32_t addr, size, ctx;                                // guest addresses, checked mapped when received (0: none)
    uint32_t start, end, loop_start, loop_end;
    int32_t loop_count;
    uint8_t loop, eos, sent;                                 // sent: already handed to the renderer
} WaveBuf;

typedef struct {                                             // per channel resource ("VoiceUpdateState")
    uint8_t valid[WB_COUNT];
    uint32_t wb_index, consumed;
    uint64_t played;
    int32_t offset, loop_count;
    float fraction;
    int16_t hist[HIST];
    int16_t h0, h1;                                          // ADPCM history
    float bq[2][2];                                          // biquad state per voice filter
} ChanState;

typedef struct {
    float mix[MIXBUF_MAX], prev[MIXBUF_MAX];
    uint8_t used;
} ChanRes;

typedef struct {
    uint8_t in_use, is_new, play_state;                      // play_state: 0 started, 1 stopped, 2 stopping, 3 paused
    uint8_t fmt, chans, drop;
    uint32_t rate, wb_count, flush;
    float pitch, volume, prev_volume;
    int32_t mix_id;
    uint32_t splitter_id;
    uint32_t chan_ids[6];
    uint32_t ds_addr;                                        // ADPCM coefficients (16 x s16), 0 if none
    uint16_t behaviour;
    uint8_t bq_on[2], bq_reset[2];
    float bq[2][5];                                          // a0 a1 a2 b1 b2
    WaveBuf wb[WB_COUNT];
} Voice;

typedef struct {
    uint8_t used;
    float volume;
    uint32_t bufs;
    int32_t dest;
    float vol[MIXBUF_MAX * MIXBUF_MAX];
    float *buf;                                              // MIXBUF_MAX * sample_count
} Mix;

typedef struct {
    uint32_t sample_rate, sample_count, mix_buffers, submixes, voices, sinks, effects, splitters, revision;
    volatile LONG state;                                     // 0 started, 1 stopped
    volatile LONG64 elapsed_frames;
    KObj *event;
    uint32_t event_r;
    SRWLOCK lock;                                            // everything below: the game's updates and the mixer
    Voice *voice;
    ChanRes *chres;
    ChanState *chst;
    Mix *mix;
    uint32_t nmix;
    uint8_t sink_used, sink_inputs, sink_input[6];
    uint8_t (*fx)[0xC0];                                     // each effect slot's last EffectInParameter
    void *out;                                               // audio_out stream, NULL: none (paced by the clock)
    FILE *wav;
    uint32_t wav_bytes;
} Renderer;

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// Squeaky voices (F1 > Silly): a voice playing wave data in one of these guest ranges (lo, hi pairs: the game's voice
// waves, found by gameopts.c) is pitched up k times. Written by the options thread; a stale read only lasts a frame.
static uint32_t g_sq[2 * 64];
static volatile LONG g_nsq;
static volatile float g_sqk = 1;
volatile long g_sq_frames;   // (voice frames pitched up: the gameopts report)
void audio_squeaky(const uint32_t *ranges, int n, float k) {
    if (n > 64) n = 64;
    if (n < 0) n = 0;
    g_nsq = 0;
    MemoryBarrier();
    if (n > 0) memcpy(g_sq, ranges, sizeof *ranges * 2 * (size_t)n);
    g_sqk = k;
    MemoryBarrier();
    g_nsq = n;
}

// a guest range is mapped (so the mixer can read it from its own thread without faulting)
static int guest_ok(uint64_t a, uint64_t n) {
    if (!a || a + n > 0x100000000ull) return 0;
    for (uint64_t p = a; p < a + n;) {
        MemRegion m;
        kmem_query((uint32_t)p, &m);
        if (m.state == MS_FREE || m.state == MS_INACCESSIBLE || !m.size) return 0;
        p = (uint64_t)m.addr + m.size;
    }
    return 1;
}

// One sample of DSP ADPCM at absolute sample index s (frames of 8 bytes: header + 14 nibbles).
static int16_t adpcm_next(const uint8_t *data, uint32_t size, uint32_t s, const int16_t *coefs, ChanState *cs) {
    uint32_t frame = s / 14, n = s % 14;
    uint64_t hdr = (uint64_t)frame * 8;
    if (hdr + 1 + n / 2 >= size) return 0;
    uint8_t ps = data[hdr];
    int scale = ps & 15, ci = (ps >> 4) & 7;
    uint8_t b = data[hdr + 1 + n / 2];
    int nib = (n & 1) ? (int8_t)(b << 4) >> 4 : (int8_t)b >> 4;
    int pred = coefs[ci * 2] * cs->h0 + coefs[ci * 2 + 1] * cs->h1;
    int v = ((nib * (2048 << scale)) + pred + 1024) >> 11;
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    cs->h1 = cs->h0;
    cs->h0 = (int16_t)v;
    return (int16_t)v;
}

static void mark_end(ChanState *cs, WaveBuf *wb, uint32_t *idx) {
    cs->valid[*idx] = 0;
    *idx = (*idx + 1) % WB_COUNT;
    cs->loop_count = 0;
    cs->consumed++;
    if (wb->eos) cs->played = 0;
}

// Decode up to `need` samples of channel `ch` into out; returns how many were produced.
static int decode_voice(Voice *v, int ch, ChanState *cs, int16_t *out, int need) {
    int y = 0;
    uint32_t idx = cs->wb_index;
    const int16_t *coefs = v->ds_addr ? (const int16_t *)(rt_mem + v->ds_addr) : NULL;
    while (y < need) {
        if (!cs->valid[idx]) break;                          // starving
        WaveBuf *wb = &v->wb[idx];
        if (cs->offset == 0 && v->fmt == 6 && wb->ctx) {
            const int16_t *c = (const int16_t *)(rt_mem + wb->ctx);
            cs->h0 = c[1]; cs->h1 = c[2];
        }
        uint32_t start = wb->start, end = wb->end;
        if (cs->loop_count > 0 && wb->loop_start && wb->loop_end && wb->loop_start <= wb->loop_end) {
            start = wb->loop_start;
            end = wb->loop_end;
        }
        int total = (int)end - (int)start, n = 0;
        int avail = total - cs->offset;
        if (avail < 0) avail = 0;
        int want = need - y < avail ? need - y : avail;
        const uint8_t *data = wb->addr ? rt_mem + wb->addr : NULL;
        if (data && wb->size) {
            if (v->fmt == 2) {                               // PCM16, interleaved
                const int16_t *pcm = (const int16_t *)data;
                uint64_t nsamp = wb->size / 2 / v->chans;
                for (; n < want; n++) {
                    uint64_t s = (uint64_t)start + cs->offset + n;
                    if (s >= nsamp) break;
                    out[y + n] = pcm[s * v->chans + ch];
                }
            } else if (v->fmt == 6 && coefs) {               // DSP ADPCM, mono
                for (; n < want; n++) out[y + n] = adpcm_next(data, wb->size, start + cs->offset + n, coefs, cs);
            } else if (v->fmt == 3) {                        // PCM float, interleaved
                const float *pcm = (const float *)data;
                uint64_t nsamp = wb->size / 4 / v->chans;
                for (; n < want; n++) {
                    uint64_t s = (uint64_t)start + cs->offset + n;
                    if (s >= nsamp) break;
                    out[y + n] = (int16_t)clampf(pcm[s * v->chans + ch] * 32767.f, -32768.f, 32767.f);
                }
            }
        }
        y += n;
        cs->offset += n;
        cs->played += n;
        if (cs->offset >= total || n == 0) {
            cs->offset = 0;
            if (wb->loop) {
                cs->loop_count++;
                if (wb->loop_count >= 0 && (n == 0 || cs->loop_count > wb->loop_count)) mark_end(cs, wb, &idx);
                if (n == 0) break;
                if (v->behaviour & 1) cs->played = 0;        // PlayedSampleCountResetWhenLooping
            } else {
                mark_end(cs, wb, &idx);
            }
        }
    }
    cs->wb_index = idx;
    return y;
}

static ChanState *chst(Renderer *r, Voice *v, int c) { return &r->chst[v->chan_ids[c] % r->voices]; }

// UpdateParametersForCommandGeneration: returns whether the voice plays this frame.
static int voice_prepare(Renderer *r, Voice *v) {
    int nch = v->chans > 6 ? 6 : v->chans;
    if (v->is_new) {
        for (int c = 0; c < nch; c++) memset(chst(r, v, c), 0, sizeof(ChanState));
        v->prev_volume = v->volume;
        v->is_new = 0;
    }
    if (v->flush) {                                          // buffers the game dropped
        uint32_t wi = 0;
        for (uint32_t i = 0; i < v->flush; i++) {
            for (int c = 0; c < nch; c++) {
                ChanState *cs = chst(r, v, c);
                if (i == 0) wi = cs->wb_index;
                cs->valid[(wi + i) % WB_COUNT] = 0;
                cs->wb_index = (cs->wb_index + 1) % WB_COUNT;
                cs->consumed++;
            }
            v->wb[(wi + i) % WB_COUNT].sent = 1;
        }
        v->flush = 0;
    }
    if (v->play_state == 0) {
        for (int i = 0; i < WB_COUNT; i++) {
            if (v->wb[i].sent) continue;
            for (int c = 0; c < nch; c++) chst(r, v, c)->valid[i] = 1;
            v->wb[i].sent = 1;
        }
        ChanState *p = chst(r, v, 0);
        for (int i = 0; i < WB_COUNT; i++) if (p->valid[i]) return 1;
        return 0;
    }
    if (v->play_state == 2) {                                // stopping: everything queued is dropped
        for (int i = 0; i < WB_COUNT; i++) {
            v->wb[i].sent = 1;
            for (int c = 0; c < nch; c++) {
                ChanState *cs = chst(r, v, c);
                if (cs->valid[i]) { cs->wb_index = (cs->wb_index + 1) % WB_COUNT; cs->consumed++; }
                cs->valid[i] = 0;
            }
        }
        for (int c = 0; c < nch; c++) {
            ChanState *cs = chst(r, v, c);
            cs->offset = 0; cs->played = 0; cs->fraction = 0; cs->loop_count = 0;
            memset(cs->hist, 0, sizeof cs->hist);
            cs->h0 = cs->h1 = 0;
        }
        v->play_state = 1;
    }
    return 0;
}

static Mix *find_mix(Renderer *r, int32_t id) {
    return id >= 0 && (uint32_t)id < r->nmix && r->mix[id].used ? &r->mix[id] : NULL;
}

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

// Aux: the mix's input buffers go to the game through the send ring, and the return ring's samples replace the
// output buffers. Parameters (after the 0x20-byte effect header): input[24], output[24] buffer indices, channel count
// at 0x30, ring size in samples at 0x38, send / return ring addresses at 0x40 / 0x50. A ring is a header for the game
// and one for the renderer (0x40 bytes each: read offset, write offset, ...), then int32 samples (PCM16 amplitude),
// a frame's samples planar by channel. The renderer moves only its own send write and return read offsets.
static void aux_effect(Renderer *r, const uint8_t *e, Mix *m) {
    uint32_t N = r->sample_count;
    const uint8_t *v = e + 0x20;
    uint32_t ch = rd32(v + 0x30), cap = rd32(v + 0x38);
    uint64_t send = rd64(v + 0x40), ret = rd64(v + 0x50);
    if (!ch || ch > 6) return;
    float in[6][MAX_N];
    for (uint32_t c = 0; c < ch; c++)
        for (uint32_t i = 0; i < N; i++) in[c][i] = v[c] < m->bufs ? m->buf[v[c] * N + i] : 0;
    int ok = cap >= ch * N && cap <= (1u << 24) && guest_ok(send, 0x80 + (uint64_t)cap * 4) &&
             guest_ok(ret, 0x80 + (uint64_t)cap * 4);
    static uint32_t said;                                    // slots logged
    uint32_t slot = (uint32_t)((e - r->fx[0]) / 0xC0);
    if (slot < 32 && !(said & (1u << slot)) && (said |= 1u << slot))
        LOG("[audren] aux slot %u: %u channels (in %u %u, out %u %u), ring %u samples, send %llx (storage %llx), "
            "return %llx (storage %llx)%s\n", slot, ch, v[0], v[1], v[24], v[25], cap, (unsigned long long)send,
            (unsigned long long)rd64(v + 0x48), (unsigned long long)ret, (unsigned long long)rd64(v + 0x58),
            ok ? "" : ": not usable, the dry signal passes");
    if (!ok || !e[2]) {                                      // disabled (or unusable): the input passes through
        if (ok) { memset(rt_mem + send + 0x40, 0, 12); memset(rt_mem + ret + 0x40, 0, 12); }
        for (uint32_t c = 0; c < ch; c++)
            if (v[24 + c] < m->bufs) memcpy(m->buf + v[24 + c] * N, in[c], N * sizeof(float));
        return;
    }
    uint8_t *sh = rt_mem + send + 0x40, *rh = rt_mem + ret + 0x40;
    uint32_t w = rd32(sh + 4), rd = rd32(rh);
    if (w >= cap || rd >= cap) return;
    int32_t *sd = (int32_t *)(rt_mem + send + 0x80);
    const int32_t *rdat = (const int32_t *)(rt_mem + ret + 0x80);
    float peak_in = 0, peak_ret = 0;
    for (uint32_t c = 0; c < ch; c++)
        for (uint32_t i = 0; i < N; i++) {
            uint32_t k = c * N + i;
            float x = (float)rdat[(rd + k) % cap];
            sd[(w + k) % cap] = (int32_t)clampf(in[c][i], -2147483520.f, 2147483520.f);
            if (v[24 + c] < m->bufs) m->buf[v[24 + c] * N + i] = x;
            if (fabsf(in[c][i]) > peak_in) peak_in = fabsf(in[c][i]);
            if (fabsf(x) > peak_ret) peak_ret = fabsf(x);
        }
    if (r->elapsed_frames % 6000 == 3000)                   // every 30 s: is the game running its side?
        LOG("[audren] aux slot %u at frame %lld: game send read %u write %u, return read %u write %u; peak sent "
            "%.0f, returned %.0f\n", slot, (long long)r->elapsed_frames, rd32(rt_mem + send), rd32(rt_mem + send + 4),
            rd32(rt_mem + ret), rd32(rt_mem + ret + 4), peak_in, peak_ret);
    w = (w + ch * N) % cap;
    rd = (rd + ch * N) % cap;
    MemoryBarrier();                                         // the samples before the offsets the game reads
    memcpy(sh + 4, &w, 4);
    memcpy(rh, &rd, 4);
}

// the effects on a mix, in their order
static void apply_effects(Renderer *r, int32_t mix_id, Mix *m) {
    for (uint32_t order = 0; order < r->effects; order++)
        for (uint32_t i = 0; i < r->effects; i++) {
            const uint8_t *e = r->fx[i];
            if (e[0] == 2 && (int32_t)rd32(e + 4) == mix_id && rd32(e + 0x18) == order) aux_effect(r, e, m);
        }
}

// one audio frame into out (stereo, interleaved, -1..1)
static void render_frame(Renderer *r, float *out) {
    uint32_t N = r->sample_count;
    for (uint32_t m = 0; m < r->nmix; m++)
        if (r->mix[m].buf) memset(r->mix[m].buf, 0, sizeof(float) * MIXBUF_MAX * N);
    int16_t tmp[HIST + MAX_N];
    float smp[MAX_N];
    for (uint32_t vi = 0; vi < r->voices; vi++) {
        Voice *v = &r->voice[vi];
        if (!v->in_use) continue;
        int play = voice_prepare(r, v);
        if (!play || v->wb_count == 0 || v->drop) continue;
        Mix *dst = find_mix(r, v->mix_id);
        float ratio = (float)v->rate / r->sample_rate * v->pitch;
        if (!(ratio > 0) || ratio > 8) ratio = 1;
        for (int i = 0, n = g_nsq; n && i < WB_COUNT; i++)   // (squeaky: any of its buffers in a voice range)
            for (int q = 0; q < n && v->wb[i].addr; q++)
                if (v->wb[i].addr >= g_sq[2 * q] && v->wb[i].addr < g_sq[2 * q + 1]) { ratio *= g_sqk, i = WB_COUNT, g_sq_frames++; break; }
        int nch = v->chans > 6 ? 6 : v->chans;
        for (int c = 0; c < nch; c++) {
            uint32_t rid = v->chan_ids[c] % r->voices;
            ChanState *cs = &r->chst[rid];
            ChanRes *cr = &r->chres[rid];
            int need = (int)(cs->fraction + ratio * N);
            if (need > MAX_N - HIST) need = MAX_N - HIST;
            memcpy(tmp, cs->hist, sizeof cs->hist);
            int got = decode_voice(v, c, cs, tmp + HIST, need);
            if (got < need) memset(tmp + HIST + got, 0, (size_t)(need - got) * 2);
            float pos = cs->fraction;
            for (uint32_t i = 0; i < N; i++, pos += ratio) {
                int k = (int)pos;
                float f = pos - k;
                if (k + 3 > need + HIST - 1) k = need + HIST - 4;
                float y0 = tmp[k], y1 = tmp[k + 1], y2 = tmp[k + 2], y3 = tmp[k + 3];
                if (ratio == 1.0f && f == 0) { smp[i] = y1; continue; }
                float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2 * y2 - 0.5f * y3;   // 4-point Hermite
                float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                smp[i] = ((c3 * f + c2) * f + c1) * f + y1;
            }
            for (int fi = 0; fi < 2; fi++) {
                if (!v->bq_on[fi]) continue;
                float *st = cs->bq[fi], *k = v->bq[fi];
                if (v->bq_reset[fi]) st[0] = st[1] = 0;
                for (uint32_t i = 0; i < N; i++) {
                    float in = smp[i], o = in * k[0] + st[0];
                    st[0] = in * k[1] + o * k[3] + st[1];
                    st[1] = in * k[2] + o * k[4];
                    smp[i] = o;
                }
            }
            cs->fraction = cs->fraction + ratio * N - need;
            if (cs->fraction < 0 || cs->fraction >= 1) cs->fraction = 0;
            memcpy(cs->hist, tmp + need, sizeof cs->hist);
            if (!dst) continue;
            for (uint32_t b = 0; b < dst->bufs && b < MIXBUF_MAX; b++) {
                float g0 = v->prev_volume * cr->prev[b], g1 = v->volume * cr->mix[b];
                if (g0 == 0 && g1 == 0) continue;
                float *o = dst->buf + b * N, dg = (g1 - g0) / N;
                for (uint32_t i = 0; i < N; i++) o[i] += smp[i] * (g0 + dg * i);
            }
        }
        for (int c = 0; c < nch; c++) {
            ChanRes *cr = &r->chres[v->chan_ids[c] % r->voices];
            memcpy(cr->prev, cr->mix, sizeof cr->prev);
        }
        v->bq_reset[0] = v->bq_reset[1] = 0;
        v->prev_volume = v->volume;
    }
    // sub mixes, deepest first
    int depth[64] = {0};
    int maxd = 0;
    for (uint32_t m = 1; m < r->nmix && m < 64; m++) {
        if (!r->mix[m].used) continue;
        int d = 0;
        for (Mix *x = &r->mix[m]; x && d < 64; x = find_mix(r, x->dest)) { if (x == &r->mix[0]) break; d++; }
        depth[m] = d;
        if (d > maxd) maxd = d;
    }
    for (int d = maxd; d >= 1; d--) {
        for (uint32_t m = 1; m < r->nmix && m < 64; m++) {
            Mix *s = &r->mix[m];
            if (!s->used || depth[m] != d) continue;
            apply_effects(r, (int32_t)m, s);
            Mix *t = find_mix(r, s->dest);
            if (!t || t == s) continue;
            for (uint32_t i = 0; i < s->bufs; i++)
                for (uint32_t j = 0; j < t->bufs; j++) {
                    float g = s->volume * s->vol[i * MIXBUF_MAX + j];
                    if (g == 0) continue;
                    float *src = s->buf + i * N, *o = t->buf + j * N;
                    for (uint32_t k = 0; k < N; k++) o[k] += src[k] * g;
                }
        }
    }
    // final mix -> device sink (FL FR FC LFE BL BR) -> stereo
    Mix *f = find_mix(r, 0);
    if (f) apply_effects(r, 0, f);
    for (uint32_t i = 0; i < N; i++) {
        float ch[6] = {0};
        if (f && r->sink_used)
            for (int c = 0; c < r->sink_inputs && c < 6; c++)
                if (r->sink_input[c] < f->bufs) ch[c] = f->buf[r->sink_input[c] * N + i] * f->volume;
        float L = ch[0], R = ch[1];
        if (r->sink_inputs >= 6) {
            L += 0.707f * ch[2] + 0.251f * ch[3] + 0.707f * ch[4];
            R += 0.707f * ch[2] + 0.251f * ch[3] + 0.707f * ch[5];
        }
        out[i * 2] = clampf(L / 32768.f, -1, 1);
        out[i * 2 + 1] = clampf(R / 32768.f, -1, 1);
    }
}

static void wav_header(FILE *f, uint32_t bytes) {
    uint32_t h[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 0x00020003, 48000, 48000 * 8, 0x00200008,
                      0x61746164, bytes};
    fseek(f, 0, SEEK_SET);
    fwrite(h, 4, 11, f);
    fseek(f, 0, SEEK_END);
}

static void wait_100ns(HANDLE timer, int64_t t) {
    LARGE_INTEGER d;
    d.QuadPart = -t;                                         // relative, in 100 ns units
    SetWaitableTimer(timer, &d, 0, NULL, NULL, FALSE);
    WaitForSingleObject(timer, INFINITE);
}

// One audio frame at a time: with a device, whenever its queue drops below the target (so the device's clock paces
// the game's audio); without one, in real time.
static DWORD WINAPI renderer_tick(void *arg) {
    Renderer *r = arg;
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,
                                          TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    uint32_t N = r->sample_count;
    int frame_bytes = (int)(N * 2 * sizeof(float));
    int target = 4 * frame_bytes;                            // >= 2 device periods and a frame
    if (r->out) {
        int t = (2 * audio_out_period(r->out, r->sample_rate) + (int)N) * 2 * (int)sizeof(float);
        if (t > target) target = t;
        LOG("[audren] output queue target %d samples\n", target / 8);
    }
    uint64_t period = (uint64_t)N * 10000000ull / r->sample_rate;
    LARGE_INTEGER freq, start, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    float *out = calloc((size_t)N * 2, sizeof(float));
    for (uint64_t n = 1;; n++) {
        if (r->out) {
            while (audio_out_queued(r->out) >= target) wait_100ns(timer, 10000);
        } else {
            QueryPerformanceCounter(&now);
            int64_t due = (int64_t)(n * period) - (int64_t)((now.QuadPart - start.QuadPart) * 10000000 / freq.QuadPart);
            if (due > 0) wait_100ns(timer, due);
        }
        int on = r->state == 0;
        AcquireSRWLockExclusive(&r->lock);
        if (on) render_frame(r, out);
        ReleaseSRWLockExclusive(&r->lock);
        if (!on) memset(out, 0, (size_t)frame_bytes);
        if (r->out) audio_out_put(r->out, out, frame_bytes);
        if (r->wav && on) {
            fwrite(out, 1, (size_t)frame_bytes, r->wav);
            r->wav_bytes += (uint32_t)frame_bytes;
            if ((n & 255) == 0) { wav_header(r->wav, r->wav_bytes); fflush(r->wav); }
        }
        if (on) InterlockedIncrement64(&r->elapsed_frames);
        kernel_lock();
        kevent_signal(r->event);
        kernel_unlock();
    }
    return 0;
}

static IpcBuf *in_buf(IpcCtx *x) {
    if (x->na && x->a[0].size) return &x->a[0];
    if (x->nx && x->x[0].size) return &x->x[0];
    return NULL;
}
static IpcBuf *out_buf(IpcCtx *x) {
    if (x->nb && x->b[0].size) return &x->b[0];
    if (x->nc && x->cbuf[0].size) return &x->cbuf[0];
    return NULL;
}

// a guest address from the parameters (u64 fields), 0 unless the range is mapped
static uint32_t gaddr(const uint8_t *p, uint64_t size) {
    uint64_t a;
    memcpy(&a, p, 8);
    return guest_ok(a, size) ? (uint32_t)a : 0;
}

// VoiceInParameter (0x170 bytes) in, VoiceOutStatus (0x10: played samples, buffers consumed, dropped) out
static void voice_update(Renderer *r, Voice *v, const uint8_t *p, uint8_t *out) {
    uint8_t is_new = p[8];
    if (is_new) {
        memset(v, 0, sizeof *v);
        v->play_state = 1;
        v->mix_id = -1;
        v->splitter_id = 0xFFFFFFFF;
        for (int i = 0; i < WB_COUNT; i++) v->wb[i].sent = 1;
        v->is_new = 1;
    }
    v->in_use = 1;
    uint8_t ps = p[10];
    if (ps == 0) v->play_state = 0;
    else if (ps == 1) { if (v->play_state != 1) v->play_state = 2; }
    else if (ps == 2) v->play_state = 3;
    v->fmt = p[11];
    memcpy(&v->rate, p + 12, 4);
    uint32_t ch;
    memcpy(&ch, p + 24, 4);
    v->chans = ch > 6 ? 6 : (uint8_t)ch;
    if (!v->chans) v->chans = 1;
    memcpy(&v->pitch, p + 28, 4);
    memcpy(&v->volume, p + 32, 4);
    memcpy(&v->wb_count, p + 60, 4);
    v->ds_addr = gaddr(p + 72, 32);
    memcpy(&v->mix_id, p + 88, 4);
    memcpy(&v->splitter_id, p + 92, 4);
    memcpy(v->chan_ids, p + 320, 24);
    v->flush += p[345];
    memcpy(&v->behaviour, p + 348, 2);
    if (p[344]) v->drop = 0;
    for (int f = 0; f < 2; f++) {      // BiquadFilterParameter: enable, reserved, s16 numerator[3], denominator[2] (Q14)
        const uint8_t *b = p + 36 + f * 12;
        if (b[0] && !v->bq_on[f]) v->bq_reset[f] = 1;
        v->bq_on[f] = b[0];
        int16_t c[5];
        memcpy(c, b + 2, 10);
        for (int k = 0; k < 5; k++) v->bq[f][k] = c[k] / 16384.0f;
    }
    if (v->splitter_id != 0xFFFFFFFF && v->mix_id < 0) {
        static int warned;
        if (!warned++) LOG("[audren] splitter destinations not implemented (voice %d)\n", (int)(v - r->voice));
    }
    ChanState *cs0 = chst(r, v, 0);
    if (is_new)
        for (int c = 0; c < v->chans; c++) memset(chst(r, v, c)->valid, 0, WB_COUNT);
    for (int i = 0; i < WB_COUNT; i++) {
        const uint8_t *w = p + 96 + i * 0x38;
        WaveBuf *wb = &v->wb[i];
        if (!cs0->valid[i] && wb->sent) wb->addr = 0;
        if (w[26]) continue;                                 // SentToServer: not new
        uint64_t size;
        memcpy(&size, w + 8, 8);
        wb->size = size > 0xFFFFFFFFull ? 0 : (uint32_t)size;
        wb->addr = gaddr(w, wb->size);
        if (!wb->addr) wb->size = 0;
        memcpy(&wb->start, w + 16, 4);
        memcpy(&wb->end, w + 20, 4);
        wb->loop = w[24];
        wb->eos = w[25];
        memcpy(&wb->loop_count, w + 28, 4);
        wb->ctx = gaddr(w + 32, 6);
        memcpy(&wb->loop_start, w + 48, 4);
        memcpy(&wb->loop_end, w + 52, 4);
        if ((int)(r->revision >> 24) - '0' < 8) {            // WaveBuffer version 1: loop forever over [start, end)
            wb->loop_count = -1;
            wb->loop_start = wb->loop_end = 0;
        }
        wb->sent = 0;
    }
    if (is_new || v->is_new) { memset(out, 0, 0x10); return; }
    memcpy(out, &cs0->played, 8);
    memcpy(out + 8, &cs0->consumed, 4);
    out[12] = v->drop;
}

// MixParameter (0x930 bytes)
static void mix_update(Renderer *r, const uint8_t *p, int32_t id) {
    if (id < 0 || (uint32_t)id >= r->nmix) return;
    Mix *m = &r->mix[id];
    memcpy(&m->volume, p, 4);
    memcpy(&m->bufs, p + 8, 4);
    if (m->bufs > MIXBUF_MAX) m->bufs = MIXBUF_MAX;
    m->used = p[12];
    memcpy(&m->dest, p + 0x924, 4);
    memcpy(m->vol, p + 0x24, sizeof m->vol);
    if (!m->buf) m->buf = calloc((size_t)MIXBUF_MAX * r->sample_count, sizeof(float));
}

// RequestUpdate: the input is an UpdateDataHeader (0x40 bytes: revision, then the size of each section, the total at
// 0x3C) and its sections; the reply is a header and a status per memory pool, voice, effect and sink, then the
// performance, behaviour (error info) and render info sections.
static void request_update(Renderer *r, IpcCtx *x) {
    IpcBuf *in = in_buf(x), *out = out_buf(x);
    if (!in || !out || in->size < 0x40 || out->size < 0x40) return;
    const uint8_t *ip = rt_mem + in->addr;
    uint8_t *op = rt_mem + out->addr;
    uint32_t h[16];
    memcpy(h, ip, sizeof h);
    uint32_t behavior_sz = h[1], pools_sz = h[2], voices_sz = h[3], chans_sz = h[4], effects_sz = h[5];
    uint32_t mixes_sz = h[6], sinks_sz = h[7], perf_sz = h[8];
    uint64_t sections = 0x40ull + behavior_sz + pools_sz + chans_sz + voices_sz + effects_sz + mixes_sz + sinks_sz +
                        perf_sz;
    if (sections > in->size || h[15] > in->size || h[15] < sinks_sz + perf_sz + mixes_sz) {
        static int warned;
        if (!warned++) LOG("[audren] update sections (%llu bytes) don't fit the input (%u)\n",
                           (unsigned long long)sections, in->size);
        return;
    }
    uint32_t npools = pools_sz / 0x20, nvoices = voices_sz / 0x170, neffects = effects_sz / 0xC0;
    uint32_t nchans = chans_sz / 0x70, nsinks = sinks_sz / 0x140;
    if (nvoices > r->voices) nvoices = r->voices;
    if (nchans > r->voices) nchans = r->voices;
    memset(op, 0, out->size);
    uint32_t oh[16] = {0};
    oh[0] = h[0];
    uint32_t o = 0x40;
    // memory pools: attach and detach requests are acknowledged (RequestAttach 2 -> Attached 3, RequestDetach 4 ->
    // Detached 5)
    const uint8_t *pin = ip + 0x40 + behavior_sz;
    oh[2] = npools * 0x10;
    for (uint32_t i = 0; i < npools && o + 0x10 <= out->size; i++, o += 0x10) {
        uint32_t st;
        memcpy(&st, pin + i * 0x20 + 0x10, 4);
        st = st == 4 ? 5 : st == 2 ? 3 : st;
        memcpy(op + o, &st, 4);
    }
    AcquireSRWLockExclusive(&r->lock);
    // voice channel resources: each channel's volume into each mix buffer
    const uint8_t *cin = pin + pools_sz;
    for (uint32_t i = 0; i < nchans; i++) {
        const uint8_t *c = cin + i * 0x70;
        uint32_t id;
        memcpy(&id, c, 4);
        if (id >= r->voices) continue;
        r->chres[id].used = c[0x64];
        if (c[0x64]) memcpy(r->chres[id].mix, c + 4, sizeof r->chres[id].mix);
    }
    // voices
    const uint8_t *vin = cin + chans_sz;
    oh[3] = r->voices * 0x10;
    for (uint32_t i = 0; i < r->voices; i++) r->voice[i].in_use = 0;
    for (uint32_t i = 0; i < nvoices && o + 0x10 <= out->size; i++, o += 0x10)
        if (vin[i * 0x170 + 9]) voice_update(r, &r->voice[i], vin + i * 0x170, op + o);
    o = 0x40 + oh[2] + oh[3];
    // effects: kept for the mixer (Aux only); reported enabled (3) or disabled (4) as asked
    const uint8_t *ein = vin + voices_sz;
    oh[5] = neffects * 0x10;
    for (uint32_t i = 0; i < neffects && o + 0x10 <= out->size; i++, o += 0x10) {
        const uint8_t *e = ein + i * 0xC0;
        op[o] = e[2] ? 3 : 4;
        if (i < r->effects) memcpy(r->fx[i], e, 0xC0);
        static uint32_t seen;
        if (e[0] && e[0] < 32 && !(seen & (1u << e[0]))) {
            seen |= 1u << e[0];
            int32_t mix;
            memcpy(&mix, e + 4, 4);
            LOG("[audren] effect type %u used%s: slot %u, mix %d, enabled %u\n", e[0],
                e[0] == 2 ? "" : " (not implemented)", i, mix, e[2]);
        }
    }
    // mixes: the section ends right before the sinks
    const uint8_t *sin = ip + h[15] - perf_sz - sinks_sz;
    const uint8_t *min = sin - mixes_sz;
    uint32_t magic = 0, n = 0;
    if (mixes_sz >= 0x20) { memcpy(&magic, min, 4); memcpy(&n, min + 4, 4); }
    if ((int)(r->revision >> 24) - '0' >= 7 && magic == 0xCAFEBABE) {   // REV7+: a header and the changed mixes
        for (uint32_t i = 0; i < n && 0x20 + (i + 1) * 0x930ull <= mixes_sz; i++) {
            const uint8_t *m = min + 0x20 + i * 0x930;
            int32_t id;
            memcpy(&id, m + 16, 4);
            mix_update(r, m, id);
        }
    } else {
        for (uint32_t i = 0; i < mixes_sz / 0x930; i++) mix_update(r, min + i * 0x930, (int32_t)i);
    }
    // sinks: the device sink's inputs (which final mix buffers are FL FR FC LFE BL BR)
    oh[7] = nsinks * 0x20;
    for (uint32_t i = 0; i < nsinks; i++) {
        const uint8_t *s = sin + i * 0x140;
        if (s[0] != 1) continue;
        r->sink_used = s[1];
        uint32_t k;
        memcpy(&k, s + 0x120, 4);
        r->sink_inputs = k > 6 ? 6 : (uint8_t)k;
        memcpy(r->sink_input, s + 0x124, 6);
    }
    ReleaseSRWLockExclusive(&r->lock);
    o = 0x40 + oh[2] + oh[3] + oh[5] + oh[7];
    oh[8] = perf_sz ? 0x10 : 0;
    o += oh[8];
    oh[1] = 0xB0;                                            // behaviour: error info, none
    o += 0xB0;
    oh[10] = 0x10;                                           // render info: the elapsed frame count
    if (o + 0x10 <= out->size) { uint64_t e = (uint64_t)r->elapsed_frames; memcpy(op + o, &e, 8); }
    o += 0x10;
    oh[15] = o;
    memcpy(op, oh, sizeof oh);
}

static void renderer_dispatch(IpcCtx *x) {
    Renderer *r = x->state;
    switch (x->cmd) {
    case 0: ipc_out32(x, r->sample_rate); return;            // GetSampleRate
    case 1: ipc_out32(x, r->sample_count); return;           // GetSampleCount
    case 2: ipc_out32(x, r->mix_buffers); return;            // GetMixBufferCount
    case 3: ipc_out32(x, (uint32_t)r->state); return;        // GetState
    case 4: case 10: request_update(r, x); return;           // RequestUpdate(Auto)
    case 5: InterlockedExchange(&r->state, 0); return;       // Start
    case 6: InterlockedExchange(&r->state, 1); return;       // Stop
    case 7: ipc_out_copy(x, r->event_r); return;             // QuerySystemEvent
    case 8: return;                                          // SetRenderingTimeLimit
    case 9: ipc_out32(x, 100); return;                       // GetRenderingTimeLimit
    default: x->unhandled = 1;
    }
}
static const Interface renderer_iface = {"audren IAudioRenderer", renderer_dispatch};

// IAudioDevice: one output, the TV
static void out_name(IpcCtx *x) {
    IpcBuf *b = out_buf(x);
    if (b && b->addr) {
        memset(rt_mem + b->addr, 0, b->size);
        strncpy((char *)rt_mem + b->addr, "AudioTvOutput", b->size - 1);
    }
}
static void device_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: case 6: out_name(x); ipc_out32(x, 1); return;    // ListAudioDeviceName(Auto) -> count
    case 1: case 7: return;                                  // SetAudioDeviceOutputVolume(Auto)
    case 2: case 8: {                                        // GetAudioDeviceOutputVolume(Auto) -> 1.0
        float v = 1.0f;
        uint32_t w;
        memcpy(&w, &v, 4);
        ipc_out32(x, w);
        return;
    }
    case 3: case 10: out_name(x); return;                    // GetActiveAudioDeviceName(Auto)
    case 4: case 11: case 12: {                              // QueryAudioDeviceSystemEvent / Input / Output events
        uint32_t r, w;
        kevent_create(&r, &w);
        ipc_out_copy(x, r);
        return;
    }
    case 5: ipc_out32(x, 2); return;                         // GetActiveChannelCount: stereo
    default: x->unhandled = 1;
    }
}
static const Interface device_iface = {"audren IAudioDevice", device_dispatch};

static void audren_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: {                                                // OpenAudioRenderer(parameters, work size, aruid, ...)
        Renderer *r = calloc(1, sizeof *r);
        uint32_t p[13];
        for (int i = 0; i < 13; i++) p[i] = ipc_in32(x, (uint32_t)i * 4);
        r->sample_rate = p[0] ? p[0] : 48000; r->sample_count = p[1]; r->mix_buffers = p[2]; r->submixes = p[3];
        r->voices = p[4]; r->sinks = p[5]; r->effects = p[6]; r->splitters = p[9]; r->revision = p[12];
        if (!r->sample_count || r->sample_count > MAX_N - HIST) r->sample_count = 240;
        if (!r->voices) r->voices = 1;
        r->state = 1;
        InitializeSRWLock(&r->lock);
        r->voice = calloc(r->voices, sizeof *r->voice);
        r->chres = calloc(r->voices, sizeof *r->chres);
        r->chst = calloc(r->voices, sizeof *r->chst);
        r->nmix = r->submixes + 1;                           // the final mix is 0
        r->mix = calloc(r->nmix, sizeof *r->mix);
        r->fx = calloc(r->effects ? r->effects : 1, sizeof *r->fx);
        uint32_t w;
        kernel_lock();
        r->event = kevent_create(&r->event_r, &w);
        kernel_unlock();
        r->out = audio_out_open(r->sample_rate, 2);
        const char *wav = getenv("KOPPILE_AUDIO_WAV");
        if (wav && (r->wav = fopen(wav, "wb"))) wav_header(r->wav, 0);
        LOG("[audren] renderer: %u Hz, %u samples a frame, %u voices, %u sub mixes, %u mix buffers, %u effects, "
            "%u sinks, %u splitters, revision %.4s, output %s\n", r->sample_rate, r->sample_count, r->voices,
            r->submixes, r->mix_buffers, r->effects, r->sinks, r->splitters, (const char *)&r->revision,
            r->out ? "on" : "none");
        HANDLE t = CreateThread(NULL, 256 * 1024, renderer_tick, r, 0, NULL);
        if (t) { SetThreadPriority(t, THREAD_PRIORITY_TIME_CRITICAL); CloseHandle(t); }
        ipc_out_object(x, &renderer_iface, r);
        return;
    }
    case 1: ipc_out64(x, 0x1000000); return;                 // GetWorkBufferSize: 16 MB (ample)
    case 2: case 4: ipc_out_object(x, &device_iface, NULL); return;   // GetAudioDeviceService(WithRevisionInfo)
    default: x->unhandled = 1;
    }
}
const Interface audren_iface = {"audren:u", audren_dispatch};
