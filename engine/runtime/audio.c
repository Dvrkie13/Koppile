// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the RequestUpdate reply layout (runtime/services/audio.c), itself
// modelled on Ryujinx's AudioRenderer. Copyright (c) Ryujinx Team and Contributors (MIT).
// Copyright (c) 2026 Koppile contributors (MIT): a silent renderer for the engine.
//
// audren:u, the audio renderer. For now it plays nothing: it takes the game's updates, answers them in the layout
// the SDK checks (memory pools attached, voices, effects and sinks acknowledged), and signals the renderer's event
// once per audio frame in real time, so the game's audio thread runs as it would on the console. Mixing the voices
// and output to the PC's speakers is later work (LAS Recomp's mixer is the model). Command numbers and the parameter
// layout are the public Horizon interfaces (switchbrew-level facts).
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "ipc.h"

typedef struct {
    uint32_t sample_rate, sample_count, mix_buffers, submixes, voices, sinks, effects, splitters, revision;
    volatile LONG state;                                     // 0 started, 1 stopped
    volatile LONG64 elapsed_frames;
    KObj *event;
    uint32_t event_r;
} Renderer;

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
        if (r->state == 0) InterlockedIncrement64(&r->elapsed_frames);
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
    // voices: nothing played yet (played samples, wave buffers consumed and drops all 0)
    oh[3] = r->voices * 0x10;
    o += nvoices * 0x10;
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
