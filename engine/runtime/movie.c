// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the design (runtime/hle/movie.c: movie:: objects answered by the
// host, input / output slots, a pending queue, backpressure, events cleared on Stop).
// Copyright (c) 2026 Koppile contributors (MIT): the 32-bit layouts, the H.264 decode on Media Foundation.
//
// The game plays its movies through the SDK's movie:: library (subsdk0), whose video decoder submits jobs to
// /dev/nvhost-nvdec, which we don't emulate. So the video Decoder is ours: movie::Decoder's constructor is replaced,
// and for an AVC decoder the object gets our vtable (the game only calls it through the vtable). Everything else (the
// Extractor's demuxing, the AAC decoder, MediaData, Buffer) stays the game's own code. Decoding: Windows' H.264
// decoder MFT (part of Windows; on "N" editions without the Media Feature Pack it is missing: logged once, and the
// game keeps its "Movie" stand-in).
//
// Read from subsdk0 (1.1.3): movie::Decoder = {vtable, DecoderImpl*} (8 bytes). Slots: 0 D2, 1 D0, 2 Configure(md),
// 3 RegisterClientEvents(EventType *ev[4]: input, output, format changed, error), 4 GetOutputFormat(md), 5 Start,
// 6 Stop, 7 Reset, 8 Flush, 9 AcquireInputBufferIndex(int *idx, int *left), 10 GetInputBuffer(i, Buffer*),
// 11 SendInputBufferForDecode(i, off, size, s64 time_us, u32 flags), 12 AcquireOutputBufferIndex(int *idx,
// s64 *time, u32 *flags, int *left), 13 GetOutputBuffer(i, Buffer*), 14 GetOutputBufferSize(int*, int*),
// 15 ReleaseOutputBufferIndex(i), 16 GetLastError, 17 GetOutputBuffer(i, Buffer*, md), 18 GetOutputBufferFormat(i, md).
// Results: 0 ok, 0x100b a null argument, 0x100e no output ready, 0x1011 no input free. movie::Buffer (0x2C bytes):
// +0 offset, +4 size, +0x14 capacity, +0x20 data. CPU output (mode 1, format 4) is NV12 with stride = width and the
// UV plane at width * height (DecoderImpl::GetOutputFormat's keys).
#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <stdlib.h>
#include <string.h>
#include "kernel.h"

uint32_t nvn_guest_call(Cpu *c, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);   // nvn/abi.c

static const GUID CLSID_H264Dec = {0x62CE7E72, 0x4C71, 0x4d20, {0xB1, 0x5D, 0x45, 0x28, 0x31, 0xA8, 0x7D, 0x9D}};
static const GUID LowLatency = {0x9c27891a, 0xed7a, 0x40e1, {0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee}};

#define EOS_FLAG 4u
#define NIN 4
#define NOUT 6
#define NPEND 16
#define IN_CAP (2u << 20)
#define OUT_CAP (1920u * 1088u * 3u / 2u)    // the largest frame a slot takes (the game's movies are 1280x720)
#define MAXDEC 4

static inline uint32_t g32(uint32_t a) { uint32_t v; memcpy(&v, rt_mem + a, 4); return v; }
static inline void s32(uint32_t a, uint32_t v) { memcpy(rt_mem + a, &v, 4); }

typedef struct { uint8_t *nv12; uint32_t size; int64_t time; uint32_t flags; } Frame;

typedef struct {
    int used;
    CRITICAL_SECTION lock;
    IMFTransform *mft;
    int ok;                                      // the MFT is set up
    uint32_t events;                             // guest EventType *[4]
    uint32_t in_mem[NIN], out_mem[NOUT];         // guest buffers (kept for this slot between movies)
    uint8_t in_busy[NIN], out_busy[NOUT];
    uint32_t out_size[NOUT];
    struct { int idx; int64_t time; uint32_t flags; } ready[NOUT];
    int nready;
    Frame pend[NPEND];
    int npend;
    uint8_t *csd; uint32_t ncsd;                 // SPS / PPS (Annex B) to put before the first input
    int fed;
    int w, h, fw, fh, stride, cx, cy;            // shown size, decoder frame size, its stride, crop origin
    int stopped;
    uint64_t nin, nout;
} Dec;

static Dec g_dec[MAXDEC];
static uint32_t g_vtable, g_orig_ctor, g_orig_d2, g_orig_d0;
static uint32_t g_signal_event, g_clear_event, g_md_find_int32, g_md_set_int32, g_md_set_rect;
static GuestFn g_ctor_fn;
static int g_mf_ok = -1;

// ---------------------------------------------------------------- guest calls with strings and stack arguments
// Strings and out values go below the caller's sp, so the callee's own frame lands under them.
typedef struct { Cpu *c; uint32_t sp; } Scratch;
static uint32_t scratch_put(Scratch *s, const void *p, uint32_t n) {
    s->sp = (s->sp - n) & ~7u;
    memcpy(rt_mem + s->sp, p, n);
    return s->sp;
}
static uint32_t gcall6(Scratch *s, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4,
                       uint32_t a5) {
    uint32_t saved = s->c->r[13];
    uint32_t sp = (s->sp - 16) & ~7u;
    s32(sp, a4);
    s32(sp + 4, a5);
    s->c->r[13] = sp;
    uint32_t r = nvn_guest_call(s->c, fn, a0, a1, a2, a3);
    s->c->r[13] = saved;
    return r;
}
static uint32_t gcall(Scratch *s, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    return gcall6(s, fn, a0, a1, a2, a3, 0, 0);
}
static void md_set_int(Cpu *c, uint32_t md, const char *k, int v) {
    Scratch s = {c, c->r[13] - 0x40};                 // (below anything the caller keeps at sp)
    uint32_t key = scratch_put(&s, k, (uint32_t)strlen(k) + 1);
    gcall(&s, g_md_set_int32, md, key, (uint32_t)v, 0);
}

// ---------------------------------------------------------------- guest memory for the buffers
static uint32_t guest_alloc(uint32_t size) {
    static SRWLOCK lock = SRWLOCK_INIT;
    size = (size + 0xFFF) & ~0xFFFu;
    AcquireSRWLockExclusive(&lock);
    // (the upper half of the kernel region: the TLS pages take theirs from the bottom)
    uint32_t a = kmem_find_free(KERNEL_BASE + KERNEL_SIZE / 2, KERNEL_BASE + KERNEL_SIZE, size);
    if (a && kmem_map(a, size, MS_NORMAL, PERM_RW)) a = 0;
    ReleaseSRWLockExclusive(&lock);
    if (!a) LOG("[movie] no guest memory for %u bytes\n", size);
    return a;
}

// ---------------------------------------------------------------- Media Foundation
static void com_thread(void) {
    static __thread int done;
    if (!done) { done = 1; CoInitializeEx(NULL, COINIT_MULTITHREADED); }
}

static int mf_init(void) {
    if (g_mf_ok >= 0) return g_mf_ok;
    com_thread();
    g_mf_ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET));
    if (!g_mf_ok) LOG("[movie] Media Foundation is not available (a Windows N edition?): movies stay blank\n");
    return g_mf_ok;
}

// Pick NV12 among the decoder's output types; reads the frame size, stride and crop.
static int set_output_type(Dec *d) {
    for (DWORD i = 0;; i++) {
        IMFMediaType *t;
        if (FAILED(IMFTransform_GetOutputAvailableType(d->mft, 0, i, &t))) return 0;
        GUID sub;
        if (SUCCEEDED(IMFMediaType_GetGUID(t, &MF_MT_SUBTYPE, &sub)) && IsEqualGUID(&sub, &MFVideoFormat_NV12)) {
            HRESULT hr = IMFTransform_SetOutputType(d->mft, 0, t, 0);
            UINT64 fs = 0;
            IMFMediaType_GetUINT64(t, &MF_MT_FRAME_SIZE, &fs);
            d->fw = (int)(fs >> 32), d->fh = (int)(uint32_t)fs;
            UINT32 st = 0;
            d->stride = SUCCEEDED(IMFMediaType_GetUINT32(t, &MF_MT_DEFAULT_STRIDE, &st)) && (int)st > 0 ? (int)st : d->fw;
            MFVideoArea a;
            if (SUCCEEDED(IMFMediaType_GetBlob(t, &MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&a, sizeof a, NULL))) {
                d->cx = a.OffsetX.value, d->cy = a.OffsetY.value, d->w = (int)a.Area.cx, d->h = (int)a.Area.cy;
            } else {
                d->cx = d->cy = 0, d->w = d->fw, d->h = d->fh;
            }
            IMFMediaType_Release(t);
            LOG("[movie] decoder output NV12 %dx%d (frame %dx%d, stride %d)\n", d->w, d->h, d->fw, d->fh, d->stride);
            return SUCCEEDED(hr);
        }
        IMFMediaType_Release(t);
    }
}

static int mft_open(Dec *d) {
    if (!mf_init()) return 0;
    if (FAILED(CoCreateInstance(&CLSID_H264Dec, NULL, CLSCTX_INPROC_SERVER, &IID_IMFTransform, (void **)&d->mft))) {
        LOG("[movie] no H.264 decoder in Media Foundation: movies stay blank\n");
        d->mft = NULL;
        return 0;
    }
    IMFAttributes *at;
    if (SUCCEEDED(IMFTransform_GetAttributes(d->mft, &at))) {
        IMFAttributes_SetUINT32(at, &LowLatency, TRUE);
        IMFAttributes_Release(at);
    }
    IMFMediaType *t;
    MFCreateMediaType(&t);
    IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
    if (d->w > 0 && d->h > 0) IMFMediaType_SetUINT64(t, &MF_MT_FRAME_SIZE, ((UINT64)d->w << 32) | (UINT32)d->h);
    HRESULT hr = IMFTransform_SetInputType(d->mft, 0, t, 0);
    IMFMediaType_Release(t);
    if (FAILED(hr) || !set_output_type(d)) { LOG("[movie] H.264 decoder setup failed (%08lx)\n", hr); return 0; }
    IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return 1;
}

static void mft_close(Dec *d) {
    if (d->mft) IMFTransform_Release(d->mft);
    d->mft = NULL;
    d->ok = 0;
}

// The decoded picture as the game expects it: NV12, stride = width, UV right after the Y plane.
static void pack_nv12(Dec *d, const uint8_t *src, uint8_t *dst) {
    int w = d->w, h = d->h;
    for (int y = 0; y < h; y++) memcpy(dst + y * w, src + (size_t)(d->cy + y) * d->stride + d->cx, w);
    const uint8_t *uv = src + (size_t)d->stride * d->fh;
    for (int y = 0; y < h / 2; y++)
        memcpy(dst + w * h + y * w, uv + (size_t)(d->cy / 2 + y) * d->stride + (d->cx & ~1), w);
    static int test = -1;                              // KOPPILE_MOVIE_TEST=gray: neutral chroma (a debugging aid)
    if (test < 0) test = getenv("KOPPILE_MOVIE_TEST") != NULL;
    if (test) memset(dst + w * h, 128, (size_t)w * h / 2);
}

// Collect what the decoder has ready into pending host frames. Caller holds the lock.
static void mft_drain(Dec *d) {
    for (;;) {
        MFT_OUTPUT_STREAM_INFO si = {0};
        IMFTransform_GetOutputStreamInfo(d->mft, 0, &si);
        MFT_OUTPUT_DATA_BUFFER ob = {0};
        IMFMediaBuffer *mb = NULL;
        if (!(si.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
            MFCreateSample(&ob.pSample);
            MFCreateMemoryBuffer(si.cbSize, &mb);
            IMFSample_AddBuffer(ob.pSample, mb);
        }
        DWORD st = 0;
        HRESULT hr = IMFTransform_ProcessOutput(d->mft, 0, 1, &ob, &st);
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            if (ob.pSample) IMFSample_Release(ob.pSample);
            if (mb) IMFMediaBuffer_Release(mb);
            if (!set_output_type(d)) { d->ok = 0; return; }
            continue;
        }
        if (FAILED(hr)) {
            if (hr != MF_E_TRANSFORM_NEED_MORE_INPUT) LOG("[movie] ProcessOutput %08lx\n", hr);
            if (ob.pSample) IMFSample_Release(ob.pSample);
            if (mb) IMFMediaBuffer_Release(mb);
            return;
        }
        if (ob.pEvents) IMFCollection_Release(ob.pEvents);
        IMFMediaBuffer *cb;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(ob.pSample, &cb))) {
            BYTE *p;
            DWORD len;
            LONGLONG t = 0;
            IMFSample_GetSampleTime(ob.pSample, &t);
            uint32_t size = (uint32_t)(d->w * d->h * 3 / 2);
            if (SUCCEEDED(IMFMediaBuffer_Lock(cb, &p, NULL, &len))) {
                if (len >= (DWORD)(d->stride * d->fh * 3 / 2) && size <= OUT_CAP && d->npend < NPEND) {
                    Frame *f = &d->pend[d->npend++];
                    f->nv12 = malloc(size);
                    f->size = size;
                    f->time = t / 10;
                    f->flags = 0;
                    pack_nv12(d, p, f->nv12);
                    d->nout++;
                } else {
                    LOG("[movie] frame dropped (len %lu, pending %d)\n", len, d->npend);
                }
                IMFMediaBuffer_Unlock(cb);
            }
            IMFMediaBuffer_Release(cb);
        }
        IMFSample_Release(ob.pSample);
        if (mb) IMFMediaBuffer_Release(mb);
    }
}

// Pending frames (and an end-of-stream marker) into free output slots. Caller holds the lock. Returns how many.
static int flush_pending(Dec *d) {
    int n = 0;
    while (d->npend) {
        int slot = -1;
        for (int i = 0; i < NOUT; i++) if (!d->out_busy[i]) { slot = i; break; }
        if (slot < 0) break;
        Frame *f = &d->pend[0];
        if (f->size) memcpy(rt_mem + d->out_mem[slot], f->nv12, f->size);
        free(f->nv12);
        d->out_busy[slot] = 1;
        d->out_size[slot] = f->size;
        d->ready[d->nready].idx = slot, d->ready[d->nready].time = f->time, d->ready[d->nready].flags = f->flags;
        d->nready++;
        memmove(d->pend, d->pend + 1, --d->npend * sizeof *d->pend);
        n++;
    }
    return n;
}

static void drop_all(Dec *d) {
    for (int i = 0; i < d->npend; i++) free(d->pend[i].nv12);
    d->npend = d->nready = 0;
    memset(d->in_busy, 0, sizeof d->in_busy);
    memset(d->out_busy, 0, sizeof d->out_busy);
}

// ---------------------------------------------------------------- events
static void signal(Cpu *c, Dec *d, int i) {
    if (d->stopped || !d->events) return;
    uint32_t ev = g32(d->events + 4 * i);
    if (ev) nvn_guest_call(c, g_signal_event, ev, 0, 0, 0);
}

// ---------------------------------------------------------------- the vtable
static Dec *self(Cpu *c) {
    uint32_t h = g32(c->r[0] + 4);
    return h >= 1 && h <= MAXDEC ? &g_dec[h - 1] : NULL;
}
#define SELF Dec *d = self(c); if (!d) { c->r[0] = 0x100b; return; }

// Annex B input: start codes as they are; 4-byte lengths (an avcC stream) become start codes.
static uint8_t *to_annexb(const uint8_t *p, uint32_t n, uint32_t *out_n) {
    uint8_t *o = malloc(n + 64);
    if (n >= 4 && ((p[0] == 0 && p[1] == 0 && p[2] == 1) || (p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 1))) {
        memcpy(o, p, n);
        *out_n = n;
        return o;
    }
    uint32_t i = 0, k = 0;
    while (i + 4 <= n) {
        uint32_t len = (uint32_t)p[i] << 24 | p[i + 1] << 16 | p[i + 2] << 8 | p[i + 3];
        i += 4;
        if (len > n - i) break;
        o = realloc(o, k + 4 + len + 64);
        o[k] = o[k + 1] = o[k + 2] = 0, o[k + 3] = 1;
        memcpy(o + k + 4, p + i, len);
        k += 4 + len, i += len;
    }
    *out_n = k;
    return o;
}

// avcC record -> SPS and PPS with start codes (Annex B). Returns the bytes written.
static uint32_t avcc_to_annexb(const uint8_t *p, uint32_t n, uint8_t *out, uint32_t cap) {
    uint32_t m = 0, i = 5;
    if (n < 7 || p[0] != 1) return 0;
    for (int pass = 0; pass < 2 && i < n; pass++) {
        int cnt = pass ? p[i++] : p[i++] & 31;
        for (int j = 0; j < cnt && i + 2 <= n; j++) {
            uint32_t len = p[i] << 8 | p[i + 1];
            i += 2;
            if (len > n - i || m + 4 + len > cap) return m;
            out[m] = out[m + 1] = out[m + 2] = 0, out[m + 3] = 1;
            memcpy(out + m + 4, p + i, len);
            m += 4 + len, i += len;
        }
    }
    return m;
}

// The codec config isn't in the track's MediaData as anything we can read (its 11 entries hold no csd-0 / avcc
// buffer, pointer, string or int64), and the stream has no SPS / PPS of its own (access units are AUD, SEI, slices).
// So it comes from the MP4's avcC box: the Extractor's SetDataSource is watched for the file (a path into the RomFS,
// or the movie in guest memory), and the newest one is used by the next Configure.
// shortcut: the newest source, not the one feeding this decoder; enough while one movie opens at a time.
static SRWLOCK g_src_lock = SRWLOCK_INIT;
static uint8_t g_src_csd[512];
static uint32_t g_src_ncsd;
static GuestFn g_sds_path, g_sds_reader, g_sds_mem;
extern const char *g_romfs_dir;                     // fs.c

// Finds the avcC record inside the moov box of an MP4 (in memory).
static uint32_t find_avcc(const uint8_t *p, uint32_t n, uint8_t *out, uint32_t cap) {
    for (uint32_t i = 8; i + 8 <= n; i++)
        if (!memcmp(p + i - 4, "avcC", 4)) {
            uint32_t sz = (uint32_t)p[i - 8] << 24 | p[i - 7] << 16 | p[i - 6] << 8 | p[i - 5];
            if (sz < 8 || sz - 8 > n - i) continue;
            uint32_t m = avcc_to_annexb(p + i, sz - 8, out, cap);
            if (m) return m;
        }
    return 0;
}

// The moov box of an MP4 file on the host (walks the top-level boxes; the media data isn't read).
static uint32_t file_avcc(const char *path, uint8_t *out, uint32_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint32_t m = 0;
    for (int64_t at = 0;;) {
        uint8_t h[16];
        if (_fseeki64(f, at, SEEK_SET) || fread(h, 1, 8, f) != 8) break;
        uint64_t sz = (uint32_t)h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3];
        if (sz == 1) {
            if (fread(h + 8, 1, 8, f) != 8) break;
            sz = 0;
            for (int k = 8; k < 16; k++) sz = sz << 8 | h[k];
        }
        if (sz < 8) break;
        if (!memcmp(h + 4, "moov", 4)) {
            if (sz > (64u << 20)) break;
            uint8_t *b = malloc((size_t)sz);
            _fseeki64(f, at, SEEK_SET);
            if (b && fread(b, 1, (size_t)sz, f) == sz) m = find_avcc(b, (uint32_t)sz, out, cap);
            free(b);
            break;
        }
        at += (int64_t)sz;
    }
    fclose(f);
    return m;
}

static void note_source(const uint8_t *csd, uint32_t n, const char *what) {
    AcquireSRWLockExclusive(&g_src_lock);
    memcpy(g_src_csd, csd, n);
    g_src_ncsd = n;
    ReleaseSRWLockExclusive(&g_src_lock);
    LOG("[movie] source %s: codec config %u bytes\n", what, n);
}

static void source_path(uint32_t gpath) {
    if (!gpath) return;
    char path[512], host[1024];
    int i = 0;
    for (; i < 511 && rt_mem[gpath + i]; i++) path[i] = (char)rt_mem[gpath + i];
    path[i] = 0;
    const char *rel = strstr(path, ":/") ? strstr(path, ":/") + 2 : path;
    snprintf(host, sizeof host, "%s/%s", g_romfs_dir ? g_romfs_dir : ".", rel);
    uint8_t csd[512];
    note_source(csd, file_avcc(host, csd, sizeof csd), path);
}

// SetDataSource(const char *path), (ClientStreamReader *, const char *path), (const void *data, int size)
static void sds_path(Cpu *c) { source_path(c->r[1]); g_sds_path(c); }
static void sds_reader(Cpu *c) { source_path(c->r[2]); g_sds_reader(c); }
static void sds_mem(Cpu *c) {
    uint8_t csd[512];
    uint32_t n = (int)c->r[2] > 0 && c->r[1] && (uint64_t)c->r[1] + c->r[2] <= GUEST_SPACE
                     ? find_avcc(rt_mem + c->r[1], c->r[2], csd, sizeof csd) : 0;
    note_source(csd, n, "in memory");
    g_sds_mem(c);
}

static void read_config(Cpu *c, Dec *d, uint32_t md) {
    AcquireSRWLockShared(&g_src_lock);
    d->csd = malloc(g_src_ncsd + 1);
    memcpy(d->csd, g_src_csd, g_src_ncsd);
    d->ncsd = g_src_ncsd;
    ReleaseSRWLockShared(&g_src_lock);
    Scratch s = {c, c->r[13] - 0x40};
    uint32_t key = scratch_put(&s, "width", 6), wv = scratch_put(&s, &(uint32_t){0}, 4);
    if (gcall(&s, g_md_find_int32, md, key, wv, 0)) d->w = (int)g32(wv);
    key = scratch_put(&s, "height", 7), wv = scratch_put(&s, &(uint32_t){0}, 4);
    if (gcall(&s, g_md_find_int32, md, key, wv, 0)) d->h = (int)g32(wv);
}

static void v_configure(Cpu *c) {
    SELF
    com_thread();
    EnterCriticalSection(&d->lock);
    mft_close(d);
    drop_all(d);
    free(d->csd), d->csd = NULL, d->ncsd = 0, d->fed = 0;
    d->w = d->h = 0;
    if (c->r[1]) read_config(c, d, c->r[1]);
    for (int i = 0; i < NIN; i++) if (!d->in_mem[i]) d->in_mem[i] = guest_alloc(IN_CAP);
    for (int i = 0; i < NOUT; i++) if (!d->out_mem[i]) d->out_mem[i] = guest_alloc(OUT_CAP);
    d->ok = d->in_mem[NIN - 1] && d->out_mem[NOUT - 1] && mft_open(d);
    LOG("[movie] video decoder configured: %dx%d, codec config %u bytes%s\n", d->w, d->h, d->ncsd,
        d->ok ? "" : " (no decoder: blank)");
    LeaveCriticalSection(&d->lock);
    c->r[0] = 0;
}

static void v_register_events(Cpu *c) { SELF d->events = c->r[1]; c->r[0] = 0; }

static void v_format(Cpu *c, Dec *d, uint32_t md) {
    if (!md) return;
    int w = d->w, h = d->h;
    md_set_int(c, md, "width", w);
    md_set_int(c, md, "height", h);
    md_set_int(c, md, "stride", w);
    md_set_int(c, md, "slice-height", h);
    md_set_int(c, md, "nv12-y-stride", w);
    md_set_int(c, md, "nv12-uv-stride", w);
    md_set_int(c, md, "nv12-uv-offset", w * h);
    Scratch s = {c, c->r[13] - 0x40};
    uint32_t key = scratch_put(&s, "crop", 5);
    gcall6(&s, g_md_set_rect, md, key, 0, 0, (uint32_t)(w - 1), (uint32_t)(h - 1));
}
static void v_get_output_format(Cpu *c) { SELF v_format(c, d, c->r[1]); c->r[0] = 0; }

static void v_start(Cpu *c) {
    SELF
    d->stopped = 0;
    signal(c, d, 0);
    c->r[0] = 0;
}

// Stop: no more events, and the ones still set are cleared (LAS Recomp found the game's decoder thread woken by a
// leftover event after its player deleted the decoder).
static void v_stop(Cpu *c) {
    SELF
    EnterCriticalSection(&d->lock);
    if (!d->stopped && d->events)
        for (int i = 0; i < 4; i++) {
            uint32_t ev = g32(d->events + 4 * i);
            if (ev) nvn_guest_call(c, g_clear_event, ev, 0, 0, 0);
        }
    d->stopped = 1;
    LeaveCriticalSection(&d->lock);
    LOG("[movie] video decoder stopped: %llu inputs, %llu frames\n", (unsigned long long)d->nin,
        (unsigned long long)d->nout);
    c->r[0] = 0;
}

static void v_flush(Cpu *c) {
    SELF
    EnterCriticalSection(&d->lock);
    drop_all(d);
    if (d->mft) IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_COMMAND_FLUSH, 0);
    d->fed = 0;
    LeaveCriticalSection(&d->lock);
    c->r[0] = 0;
}

static void v_acquire_input(Cpu *c) {
    SELF
    if (!c->r[1] || !c->r[2]) { c->r[0] = 0x100b; return; }
    s32(c->r[1], 0xFFFFFFFFu);
    s32(c->r[2], 0);
    EnterCriticalSection(&d->lock);
    int out_free = 0, idx = -1, left = 0;
    for (int i = 0; i < NOUT; i++) out_free += !d->out_busy[i];
    if (out_free >= 2 && !d->npend)                  // backpressure: frames wait for the game to show them
        for (int i = 0; i < NIN; i++)
            if (!d->in_busy[i]) { if (idx < 0) idx = i; else left++; }
    if (idx >= 0) d->in_busy[idx] = 1;
    LeaveCriticalSection(&d->lock);
    if (idx < 0) { c->r[0] = 0x1011; return; }
    s32(c->r[1], (uint32_t)idx);
    s32(c->r[2], (uint32_t)left);
    c->r[0] = 0;
}

static void set_buffer(uint32_t b, uint32_t base, uint32_t cap, uint32_t size) {
    s32(b, 0);
    s32(b + 4, size);
    s32(b + 0x14, cap);
    s32(b + 0x20, base);
}

static void v_get_input_buffer(Cpu *c) {
    SELF
    int i = (int)c->r[1];
    if (!c->r[2]) { c->r[0] = 0x100b; return; }
    if (i < 0 || i >= NIN || !d->in_mem[i]) { set_buffer(c->r[2], 0, 0, 0); c->r[0] = 0x80000000u; return; }
    set_buffer(c->r[2], d->in_mem[i], IN_CAP, 0);
    c->r[0] = 0;
}

static void v_send_input(Cpu *c) {
    SELF
    com_thread();
    int i = (int)c->r[1];
    uint32_t off = c->r[2], size = c->r[3];
    int64_t time;
    memcpy(&time, rt_mem + c->r[13], 8);
    uint32_t flags = g32(c->r[13] + 8);
    EnterCriticalSection(&d->lock);
    d->nin++;
    if (d->nin <= 3) {
        const uint8_t *p = i >= 0 && i < NIN ? rt_mem + d->in_mem[i] + off : NULL;
        LOG("[movie] input %llu: %u bytes at %lld us, flags %x, starts %02x %02x %02x %02x %02x\n",
            (unsigned long long)d->nin, size, (long long)time, flags, p ? p[0] : 0, p ? p[1] : 0, p ? p[2] : 0,
            p ? p[3] : 0, p ? p[4] : 0);
        char nals[128] = {0};
        for (uint32_t k = 0, n = 0; p && k + 3 < size && n < 120; k++)
            if (p[k] == 0 && p[k + 1] == 0 && p[k + 2] == 1) n += sprintf(nals + n, " %d", p[k + 3] & 31);
        LOG("[movie]   NAL types:%s\n", nals);
    }
    if (d->ok && size && i >= 0 && i < NIN && off < IN_CAP && size <= IN_CAP - off) {
        uint32_t n;
        uint8_t *a = to_annexb(rt_mem + d->in_mem[i] + off, size, &n);
        if (!d->fed && d->ncsd) {                     // the codec config goes first
            uint8_t *b = malloc(d->ncsd + n);
            memcpy(b, d->csd, d->ncsd);
            memcpy(b + d->ncsd, a, n);
            free(a), a = b, n += d->ncsd;
        }
        d->fed = 1;
        IMFMediaBuffer *mb;
        IMFSample *s;
        if (n && SUCCEEDED(MFCreateMemoryBuffer(n, &mb))) {
            BYTE *p;
            IMFMediaBuffer_Lock(mb, &p, NULL, NULL);
            memcpy(p, a, n);
            IMFMediaBuffer_Unlock(mb);
            IMFMediaBuffer_SetCurrentLength(mb, n);
            MFCreateSample(&s);
            IMFSample_AddBuffer(s, mb);
            IMFSample_SetSampleTime(s, time * 10);
            if (flags & 1) IMFAttributes_SetUINT32((IMFAttributes *)s, &MFSampleExtension_CleanPoint, TRUE);
            HRESULT hr = IMFTransform_ProcessInput(d->mft, 0, s, 0);
            if (hr == MF_E_NOTACCEPTING) {             // (it wants its output taken first)
                mft_drain(d);
                hr = IMFTransform_ProcessInput(d->mft, 0, s, 0);
            }
            if (FAILED(hr)) LOG("[movie] ProcessInput %08lx\n", hr);
            IMFSample_Release(s);
            IMFMediaBuffer_Release(mb);
        }
        free(a);
        mft_drain(d);
    }
    if ((flags & EOS_FLAG) && d->npend < NPEND) {
        if (d->ok) {
            IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            IMFTransform_ProcessMessage(d->mft, MFT_MESSAGE_COMMAND_DRAIN, 0);
            mft_drain(d);
        }
        if (d->npend < NPEND) d->pend[d->npend++] = (Frame){NULL, 0, time, EOS_FLAG};
    }
    int produced = flush_pending(d);
    if (i >= 0 && i < NIN) d->in_busy[i] = 0;
    LeaveCriticalSection(&d->lock);
    signal(c, d, 0);
    if (produced) signal(c, d, 1);
    c->r[0] = 0;
}

static void v_acquire_output(Cpu *c) {
    SELF
    uint32_t pidx = c->r[1], ptime = c->r[2], pflags = c->r[3], pleft = g32(c->r[13]);
    if (!pidx || !ptime || !pflags || !pleft) { c->r[0] = 0x100b; return; }
    s32(pidx, 0xFFFFFFFFu);
    EnterCriticalSection(&d->lock);
    if (!d->nready) { LeaveCriticalSection(&d->lock); s32(pleft, 0); c->r[0] = 0x100e; return; }
    int idx = d->ready[0].idx;
    int64_t t = d->ready[0].time;
    uint32_t fl = d->ready[0].flags;
    memmove(d->ready, d->ready + 1, --d->nready * sizeof d->ready[0]);
    int left = d->nready;
    LeaveCriticalSection(&d->lock);
    s32(pidx, (uint32_t)idx);
    memcpy(rt_mem + ptime, &t, 8);
    s32(pflags, fl);
    s32(pleft, (uint32_t)left);
    c->r[0] = 0;
}

static void v_get_output_buffer(Cpu *c) {
    SELF
    int i = (int)c->r[1];
    if (!c->r[2]) { c->r[0] = 0x100b; return; }
    if (i < 0 || i >= NOUT) { set_buffer(c->r[2], 0, 0, 0); c->r[0] = 0x80000000u; return; }
    // The game hands in its own buffer (capacity width * height * 1.5): the frame is copied into it, as
    // DecoderImpl does; with none, the buffer gets ours.
    uint32_t b = c->r[2], data = g32(b + 0x20), cap = g32(b + 0x14), size = d->out_size[i];
    MemRegion r;
    kmem_query(data, &r);
    if (data && size <= cap && r.state != MS_FREE && (uint64_t)data + size <= (uint64_t)r.addr + r.size) {
        memcpy(rt_mem + data, rt_mem + d->out_mem[i], size);
        s32(b, 0);
        s32(b + 4, size);
    } else {
        if (data) LOG("[movie] the game's output buffer %08x (%u bytes) can't take %u bytes\n", data, cap, size);
        set_buffer(b, d->out_mem[i], OUT_CAP, size);
    }
    c->r[0] = 0;
}

static void v_get_output_buffer_size(Cpu *c) {
    SELF
    if (c->r[1]) s32(c->r[1], (uint32_t)(d->w * d->h * 3 / 2));
    if (c->r[2]) s32(c->r[2], NOUT);
    c->r[0] = 0;
}

static void v_release_output(Cpu *c) {
    SELF
    int i = (int)c->r[1];
    EnterCriticalSection(&d->lock);
    if (i >= 0 && i < NOUT) d->out_busy[i] = 0;
    int produced = flush_pending(d);
    LeaveCriticalSection(&d->lock);
    signal(c, d, 0);                                   // (input may be taken again)
    if (produced) signal(c, d, 1);
    c->r[0] = 0;
}

static void v_ok(Cpu *c) { c->r[0] = 0; }
static void v_get_output_buffer_md(Cpu *c) {
    uint32_t md = g32(c->r[13]);
    v_get_output_buffer(c);
    Dec *d = self(c);
    if (d && md) v_format(c, d, md);
}
static void v_get_output_buffer_format(Cpu *c) { SELF v_format(c, d, c->r[2]); c->r[0] = 0; }

// Destructors: our state goes, then the game's own (with no DecoderImpl it only resets the vtable; D0 also frees).
static void release(Cpu *c) {
    Dec *d = self(c);
    if (!d) return;
    EnterCriticalSection(&d->lock);
    d->stopped = 1;
    mft_close(d);
    drop_all(d);
    free(d->csd), d->csd = NULL, d->ncsd = 0;
    d->events = 0;
    d->used = 0;                                       // (the slot's guest buffers stay for the next movie)
    LeaveCriticalSection(&d->lock);
    s32(c->r[0] + 4, 0);
}
static void v_d2(Cpu *c) { release(c); c->pc = g_orig_d2; rt_dispatch(c); }
static void v_d0(Cpu *c) { release(c); c->pc = g_orig_d0; rt_dispatch(c); }

// movie::Decoder::Decoder(DecoderType, DecoderOutputFormat, DecoderMode, int): AVC (type 1) is ours.
static void decoder_ctor(Cpu *c) {
    LOG("[movie] Decoder(type %u, format %u, mode %u) from %08x\n", c->r[1], c->r[2], c->r[3], c->r[14]);
    if (c->r[1] == 1 && mf_init()) {
        static SRWLOCK lock = SRWLOCK_INIT;
        AcquireSRWLockExclusive(&lock);
        int h = 0;
        for (int i = 0; i < MAXDEC && !h; i++)
            if (!g_dec[i].used) {
                Dec *d = &g_dec[i];
                d->used = 1, d->stopped = 0, d->events = 0, d->nin = d->nout = 0;
                h = i + 1;
            }
        ReleaseSRWLockExclusive(&lock);
        if (h) {
            LOG("[movie] video decoder %d (format %u, mode %u) is Koppile's\n", h, c->r[2], c->r[3]);
            s32(c->r[0], g_vtable);
            s32(c->r[0] + 4, (uint32_t)h);
            return;                                    // (r0 = this, as the constructor returns it)
        }
        LOG("[movie] too many video decoders: this one is the game's own\n");
    }
    g_ctor_fn(c);
}

void movie_init(void) {
#define SYM(var, mod, name) if (!(var = loader_find_symbol(mod, name))) { LOG("[movie] %s not found: movies left as they are\n", name); return; }
    SYM(g_orig_ctor, "subsdk0", "_ZN5movie7DecoderC1ENS_11DecoderTypeENS_19DecoderOutputFormatENS_11DecoderModeEi")
    SYM(g_orig_d2, "subsdk0", "_ZN5movie7DecoderD2Ev")
    SYM(g_orig_d0, "subsdk0", "_ZN5movie7DecoderD0Ev")
    SYM(g_md_find_int32, "subsdk0", "_ZNK5movie9MediaData9FindInt32EPKcPi")
    SYM(g_md_set_int32, "subsdk0", "_ZN5movie9MediaData8SetInt32EPKci")
    SYM(g_md_set_rect, "subsdk0", "_ZN5movie9MediaData7SetRectEPKciiii")
    SYM(g_signal_event, "sdk", "_ZN2nn2os11SignalEventEPNS0_9EventTypeE")
    SYM(g_clear_event, "sdk", "_ZN2nn2os10ClearEventEPNS0_9EventTypeE")
#undef SYM
    static const GuestFn slots[19] = {v_d2, v_d0, v_configure, v_register_events, v_get_output_format, v_start,
                                      v_stop, v_flush, v_flush, v_acquire_input, v_get_input_buffer, v_send_input,
                                      v_acquire_output, v_get_output_buffer, v_get_output_buffer_size,
                                      v_release_output, v_ok, v_get_output_buffer_md, v_get_output_buffer_format};
    for (int i = 0; i < MAXDEC; i++) InitializeCriticalSection(&g_dec[i].lock);
    uint32_t vt = guest_alloc(0x1000);
    if (!vt) return;
    for (int i = 0; i < 19; i++) s32(vt + 8 + 4 * i, dispatch_host_fn(slots[i]));
    g_vtable = vt + 8;                                 // (offset-to-top and typeinfo before it, both 0)
    g_ctor_fn = dispatch_override(g_orig_ctor, decoder_ctor);
    g_sds_path = dispatch_override(loader_find_symbol("subsdk0", "_ZN5movie9Extractor13SetDataSourceEPKc"), sds_path);
    g_sds_reader = dispatch_override(
        loader_find_symbol("subsdk0", "_ZN5movie9Extractor13SetDataSourceEPNS_18ClientStreamReaderEPKc"), sds_reader);
    g_sds_mem = dispatch_override(loader_find_symbol("subsdk0", "_ZN5movie9Extractor13SetDataSourceEPKvi"), sds_mem);
    if (!g_sds_path || !g_sds_reader || !g_sds_mem) LOG("[movie] Extractor::SetDataSource not hooked: no codec config\n");
    if (!g_ctor_fn) LOG("[movie] movie::Decoder has no recompiled function: movies left as they are\n");
    else LOG("[movie] movie::Decoder at %08x: AVC decoders are Koppile's (Media Foundation)\n", g_orig_ctor);
}
