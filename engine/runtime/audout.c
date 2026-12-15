// Copyright (c) 2026 Koppile contributors (MIT).
// audout:u, the plain PCM output the game's movies use for their sound (the opening movie of a new game). Without it
// the game stopped on a Break right after asking for it. Buffers (PCM16, interleaved) go to an SDL stream like the
// audio renderer's (gfx/audio_out.c); a buffer is handed back once SDL has played it (or after its length, when there
// is no audio device), and the buffer event is signalled. Written from the service's public interface (switchbrew).
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "ipc.h"

void *audio_out_open(uint32_t rate, int channels);
int audio_out_queued(void *st);
void audio_out_put(void *st, const float *samples, int bytes);

#define MAXQ 64
typedef struct {
    SRWLOCK lock;
    void *out;
    uint32_t rate, channels, state;         // state: 0 started, 1 stopped
    KObj *event; uint32_t event_r;
    struct { uint64_t tag, end; } q[MAXQ];  // appended, in order; end = bytes put to SDL (or a time) when it's done
    int nq;
    uint64_t released[MAXQ]; int nrel;
    uint64_t put_bytes, played_samples;
    ULONGLONG t_next;                       // no device: when the queue's next buffer is done (ms)
} Out;

static DWORD WINAPI out_tick(void *arg) {
    Out *o = arg;
    for (;;) {
        Sleep(5);
        int any = 0;
        AcquireSRWLockExclusive(&o->lock);
        uint64_t done = o->out ? o->put_bytes - (uint64_t)audio_out_queued(o->out) : GetTickCount64();
        while (o->nq && o->q[0].end <= done && o->nrel < MAXQ) {
            o->released[o->nrel++] = o->q[0].tag;
            memmove(o->q, o->q + 1, sizeof o->q[0] * (size_t)--o->nq);
            any = 1;
        }
        ReleaseSRWLockExclusive(&o->lock);
        if (any) { kernel_lock(); kevent_signal(o->event); kernel_unlock(); }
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

static void append(Out *o, IpcCtx *x) {
    uint64_t tag = ipc_in64(x, 0);
    IpcBuf *b = in_buf(x);
    if (!b || b->size < 40) return;
    uint64_t f[5];                                           // next, sample buffer, capacity, data size, data offset
    memcpy(f, rt_mem + b->addr, sizeof f);
    uint64_t addr = f[1] + f[4], size = f[3];
    if (addr + size > 0x100000000ull) size = 0;
    uint32_t n = (uint32_t)(size / 2);
    float *s = malloc((size_t)n * sizeof *s + 1);
    const int16_t *pcm = (const int16_t *)(rt_mem + (uint32_t)addr);
    for (uint32_t i = 0; i < n; i++) s[i] = pcm[i] / 32768.0f;
    AcquireSRWLockExclusive(&o->lock);
    if (o->out && n) audio_out_put(o->out, s, (int)(n * sizeof *s));
    o->put_bytes += (uint64_t)n * sizeof *s;
    o->played_samples += n / (o->channels ? o->channels : 2);
    uint64_t ms = (uint64_t)n * 1000 / ((o->channels ? o->channels : 2) * (uint64_t)(o->rate ? o->rate : 48000));
    ULONGLONG now = GetTickCount64();
    if (o->t_next < now) o->t_next = now;
    o->t_next += ms;
    if (o->nq < MAXQ) o->q[o->nq].tag = tag, o->q[o->nq++].end = o->out ? o->put_bytes : o->t_next;
    ReleaseSRWLockExclusive(&o->lock);
    free(s);
}

static void out_dispatch(IpcCtx *x) {
    Out *o = x->state;
    switch (x->cmd) {
    case 0: ipc_out32(x, o->state); return;                  // GetAudioOutState
    case 1: o->state = 0; return;                            // Start
    case 2: o->state = 1; return;                            // Stop
    case 3: case 7: append(o, x); return;                    // AppendAudioOutBuffer(Auto)
    case 4: ipc_out_copy(x, o->event_r); return;             // RegisterBufferEvent
    case 5: case 8: {                                        // GetReleasedAudioOutBuffers(Auto) -> count
        IpcBuf *b = out_buf(x);
        uint32_t cap = b ? b->size / 8 : 0, n = 0;
        if (b) memset(rt_mem + b->addr, 0, b->size);         // (the SDK takes entry 0 without the count: 0 = none)
        AcquireSRWLockExclusive(&o->lock);
        while (n < cap && n < (uint32_t)o->nrel) { memcpy(rt_mem + b->addr + n * 8, &o->released[n], 8); n++; }
        memmove(o->released, o->released + n, sizeof o->released[0] * (size_t)(o->nrel - (int)n));
        o->nrel -= (int)n;
        ReleaseSRWLockExclusive(&o->lock);
        ipc_out32(x, n);
        return;
    }
    case 6: {                                                // ContainsAudioOutBuffer(tag) -> bool
        uint64_t tag = ipc_in64(x, 0); int has = 0;
        AcquireSRWLockExclusive(&o->lock);
        for (int i = 0; i < o->nq; i++) has |= o->q[i].tag == tag;
        ReleaseSRWLockExclusive(&o->lock);
        ipc_out32(x, (uint32_t)has);
        return;
    }
    case 9: ipc_out32(x, (uint32_t)o->nq); return;           // GetAudioOutBufferCount
    case 10: ipc_out64(x, o->played_samples); return;        // GetAudioOutPlayedSampleCount
    case 11: ipc_out32(x, 0); return;                        // FlushAudioOutBuffers -> none flushed
    case 12: return;                                         // SetAudioOutVolume
    case 13: { float v = 1.0f; uint32_t w; memcpy(&w, &v, 4); ipc_out32(x, w); return; }   // GetAudioOutVolume
    default: x->unhandled = 1;
    }
}
static const Interface out_iface = {"audout IAudioOut", out_dispatch};

static void name_out(IpcCtx *x) {
    IpcBuf *b = out_buf(x);
    if (b && b->size >= 12) memcpy(rt_mem + b->addr, "DeviceOut\0\0", 12);
}

static void audout_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: case 2: name_out(x); ipc_out32(x, 1); return;    // ListAudioOuts(Auto) -> count
    case 1: case 3: {                                        // OpenAudioOut(Auto)(u32 rate, u16 channels, ...)
        Out *o = calloc(1, sizeof *o);
        uint32_t rate = ipc_in32(x, 0), ch = ipc_in32(x, 4) & 0xffff;
        o->rate = rate ? rate : 48000, o->channels = ch == 6 ? 6 : 2, o->state = 1;
        InitializeSRWLock(&o->lock);
        uint32_t w;
        kernel_lock();
        o->event = kevent_create(&o->event_r, &w);
        kernel_unlock();
        o->out = audio_out_open(o->rate, (int)o->channels);
        LOG("[audout] opened: %u Hz, %u channels, output %s\n", o->rate, o->channels, o->out ? "on" : "none (paced)");
        HANDLE t = CreateThread(NULL, 64 * 1024, out_tick, o, 0, NULL);
        if (t) CloseHandle(t);
        name_out(x);
        ipc_out32(x, o->rate), ipc_out32(x, o->channels), ipc_out32(x, 2), ipc_out32(x, o->state);   // PCM16, stopped
        ipc_out_object(x, &out_iface, o);
        return;
    }
    default: x->unhandled = 1;
    }
}
const Interface audout_iface = {"audout:u", audout_dispatch};
