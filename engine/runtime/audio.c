// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the RequestUpdate reply layout (runtime/services/audio.c), itself
// modelled on Ryujinx's AudioRenderer. Copyright (c) Ryujinx Team and Contributors (MIT).
// Copyright (c) 2026 Koppile contributors (MIT): a silent renderer for the engine.
//
// audren:u, the audio renderer. For now it plays nothing: it takes the game's updates, answers them in the layout
// the SDK checks (memory pools attached, voices, effects and sinks acknowledged), and signals the renderer's event
// once per audio frame in real time, so the game's audio thread runs as it would on the console. Voices move through
// their wave buffers at their own rate (played samples and buffers consumed are reported; the voice walk is LAS
// Recomp's, without decoding), since the game waits on that to stream (Mission mode's start does). Mixing the voices
// and output to the PC's speakers is later work (LAS Recomp's mixer is the model). Command numbers and the parameter
// layout are the public Horizon interfaces (switchbrew-level facts).
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "ipc.h"

// A voice's place in its wave buffers (LAS Recomp's VoiceUpdateState and its walk, without decoding the samples):
// the game streams music and voice by waiting for buffers to be consumed, so they are, at the voice's own rate.
#define WB_COUNT 4
typedef struct {
    uint32_t start, end, loop_start, loop_end;
    int32_t loop_count;
    uint8_t loop, eos, sent;                                 // sent: already handed to the renderer
} WaveBuf;
typedef struct {
    uint8_t in_use, is_new, play_state;                      // play_state: 0 started, 1 stopped, 2 stopping, 3 paused
    uint32_t rate, flush;
    float pitch;
    uint16_t behaviour;
    WaveBuf wb[WB_COUNT];
    uint8_t valid[WB_COUNT];
    uint32_t wb_index, consumed;
    uint64_t played;
    int32_t offset, loop_count;
    double fraction;
} Voice;

typedef struct {
    uint32_t sample_rate, sample_count, mix_buffers, submixes, voices, sinks, effects, splitters, revision;
    volatile LONG state;                                     // 0 started, 1 stopped
    volatile LONG64 elapsed_frames;
    KObj *event;
    uint32_t event_r;
    SRWLOCK lock;                                            // the voices: the game's updates and the frame clock
    Voice *voice;
} Renderer;

static void mark_end(Voice *v, WaveBuf *wb, uint32_t *idx) {
    v->valid[*idx] = 0;
    *idx = (*idx + 1) % WB_COUNT;
    v->loop_count = 0;
    v->consumed++;
    if (wb->eos) v->played = 0;
}

// one audio frame of a voice: take its new buffers, then move `need` samples through them
static void voice_frame(Renderer *r, Voice *v) {
    if (v->is_new) {
        memset(v->valid, 0, sizeof v->valid);
        v->wb_index = v->consumed = 0; v->played = 0; v->offset = v->loop_count = 0; v->fraction = 0;
        v->is_new = 0;
    }
    for (; v->flush; v->flush--) {                           // buffers the game dropped
        v->valid[v->wb_index] = 0;
        v->wb[v->wb_index].sent = 1;
        v->wb_index = (v->wb_index + 1) % WB_COUNT;
        v->consumed++;
    }
    if (v->play_state == 2) {                                // stopping: everything queued is dropped
        for (int i = 0; i < WB_COUNT; i++) {
            v->wb[i].sent = 1;
            if (v->valid[i]) { v->wb_index = (v->wb_index + 1) % WB_COUNT; v->consumed++; }
            v->valid[i] = 0;
        }
        v->offset = 0; v->played = 0; v->fraction = 0; v->loop_count = 0;
        v->play_state = 1;
        return;
    }
    if (v->play_state != 0) return;
    for (int i = 0; i < WB_COUNT; i++)
        if (!v->wb[i].sent) { v->valid[i] = 1; v->wb[i].sent = 1; }
    double ratio = (double)v->rate / r->sample_rate * v->pitch;
    if (!(ratio > 0) || ratio > 8) ratio = 1;
    int need = (int)(v->fraction + ratio * r->sample_count);
    v->fraction = v->fraction + ratio * r->sample_count - need;
    uint32_t idx = v->wb_index;
    for (int y = 0; y < need && v->valid[idx];) {
        WaveBuf *wb = &v->wb[idx];
        uint32_t start = wb->start, end = wb->end;
        if (v->loop_count > 0 && wb->loop_start && wb->loop_end && wb->loop_start <= wb->loop_end) {
            start = wb->loop_start;
            end = wb->loop_end;
        }
        int avail = (int)end - (int)start - v->offset;
        if (avail < 0) avail = 0;
        int n = need - y < avail ? need - y : avail;
        y += n;
        v->offset += n;
        v->played += (uint64_t)n;
        if (v->offset >= (int)end - (int)start || n == 0) {
            v->offset = 0;
            if (wb->loop) {
                v->loop_count++;
                if (wb->loop_count >= 0 && (n == 0 || v->loop_count > wb->loop_count)) mark_end(v, wb, &idx);
                if (n == 0) break;
                if (v->behaviour & 1) v->played = 0;         // PlayedSampleCountResetWhenLooping
            } else {
                mark_end(v, wb, &idx);
            }
        }
    }
    v->wb_index = idx;
}

// VoiceInParameter (0x170 bytes) in, VoiceOutStatus (0x10: played samples, buffers consumed, dropped) out
static void voice_update(Renderer *r, Voice *v, const uint8_t *p, uint8_t *out) {
    if (p[8]) {                                              // is_new
        memset(v, 0, sizeof *v);
        v->play_state = 1;
        for (int i = 0; i < WB_COUNT; i++) v->wb[i].sent = 1;
        v->is_new = 1;
    }
    v->in_use = 1;
    uint8_t ps = p[10];
    if (ps == 0) v->play_state = 0;
    else if (ps == 1) { if (v->play_state != 1) v->play_state = 2; }
    else if (ps == 2) v->play_state = 3;
    memcpy(&v->rate, p + 12, 4);
    memcpy(&v->pitch, p + 28, 4);
    v->flush += p[345];
    memcpy(&v->behaviour, p + 348, 2);
    for (int i = 0; i < WB_COUNT; i++) {
        const uint8_t *w = p + 96 + i * 0x38;
        WaveBuf *wb = &v->wb[i];
        if (w[26]) continue;                                 // SentToServer: not new
        memcpy(&wb->start, w + 16, 4);
        memcpy(&wb->end, w + 20, 4);
        wb->loop = w[24];
        wb->eos = w[25];
        memcpy(&wb->loop_count, w + 28, 4);
        memcpy(&wb->loop_start, w + 48, 4);
        memcpy(&wb->loop_end, w + 52, 4);
        if ((int)(r->revision >> 24) - '0' < 8) {            // WaveBuffer version 1: loop forever over [start, end)
            wb->loop_count = -1;
            wb->loop_start = wb->loop_end = 0;
        }
        wb->sent = 0;
    }
    if (v->is_new) { memset(out, 0, 0x10); return; }
    memcpy(out, &v->played, 8);
    memcpy(out + 8, &v->consumed, 4);
}

// one audio frame (sample_count / sample_rate: 5 ms at 240 samples and 48 kHz) at a time, in real time
static DWORD WINAPI renderer_tick(void *arg) {
    Renderer *r = arg;
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,
                                          TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    uint64_t period = (uint64_t)r->sample_count * 10000000ull / (r->sample_rate ? r->sample_rate : 48000);
    if (!period) period = 50000;
    LARGE_INTEGER freq, start, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    for (uint64_t n = 1;; n++) {
        QueryPerformanceCounter(&now);
        int64_t due = (int64_t)(n * period) - (int64_t)((now.QuadPart - start.QuadPart) * 10000000 / freq.QuadPart);
        if (due > 0) {
            LARGE_INTEGER t;
            t.QuadPart = -due;                               // relative, in 100 ns units
            SetWaitableTimer(timer, &t, 0, NULL, NULL, FALSE);
            WaitForSingleObject(timer, INFINITE);
        }
        if (r->state == 0) {
            AcquireSRWLockExclusive(&r->lock);
            for (uint32_t i = 0; i < r->voices; i++)
                if (r->voice[i].in_use) voice_frame(r, &r->voice[i]);
            ReleaseSRWLockExclusive(&r->lock);
            InterlockedIncrement64(&r->elapsed_frames);
        }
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
    uint32_t behavior_sz = h[1], pools_sz = h[2], voices_sz = h[3], effects_sz = h[5], sinks_sz = h[7], perf_sz = h[8];
    uint32_t npools = pools_sz / 0x20, nvoices = voices_sz / 0x170, neffects = effects_sz / 0xC0;
    uint32_t nsinks = sinks_sz / 0x140;
    if (nvoices > r->voices) nvoices = r->voices;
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
    // voices (after the voice channel resources): where each is in its wave buffers
    const uint8_t *vin = pin + pools_sz + h[4];
    if (0x40ull + behavior_sz + pools_sz + h[4] + (uint64_t)nvoices * 0x170 > in->size) nvoices = 0;
    oh[3] = r->voices * 0x10;
    AcquireSRWLockExclusive(&r->lock);
    for (uint32_t i = 0; i < r->voices; i++) r->voice[i].in_use = 0;
    for (uint32_t i = 0; i < nvoices && o + 0x10 <= out->size; i++, o += 0x10)
        if (vin[i * 0x170 + 9]) voice_update(r, &r->voice[i], vin + i * 0x170, op + o);
    ReleaseSRWLockExclusive(&r->lock);
    // effects: reported enabled (3) or disabled (4) as asked
    const uint8_t *ein = pin + pools_sz + h[4] + voices_sz;
    oh[5] = neffects * 0x10;
    for (uint32_t i = 0; i < neffects && o + 0x10 <= out->size; i++, o += 0x10) op[o] = ein[i * 0xC0 + 2] ? 3 : 4;
    // sinks
    oh[7] = nsinks * 0x20;
    o += nsinks * 0x20;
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
        r->sample_rate = p[0]; r->sample_count = p[1]; r->mix_buffers = p[2]; r->submixes = p[3];
        r->voices = p[4]; r->sinks = p[5]; r->effects = p[6]; r->splitters = p[9]; r->revision = p[12];
        r->state = 1;
        InitializeSRWLock(&r->lock);
        r->voice = calloc(r->voices ? r->voices : 1, sizeof *r->voice);
        uint32_t w;
        kernel_lock();
        r->event = kevent_create(&r->event_r, &w);
        kernel_unlock();
        LOG("[audren] renderer: %u Hz, %u samples a frame, %u voices, %u sub mixes, %u mix buffers, %u effects, "
            "%u sinks, revision %.4s (silent for now)\n", r->sample_rate, r->sample_count, r->voices, r->submixes,
            r->mix_buffers, r->effects, r->sinks, (const char *)&r->revision);
        HANDLE t = CreateThread(NULL, 64 * 1024, renderer_tick, r, 0, NULL);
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
