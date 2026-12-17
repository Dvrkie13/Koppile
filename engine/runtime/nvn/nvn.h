// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): host object types and the command record format from
// LAS runtime/nvn/nvn.h.
// Copyright (c) 2026 Koppile contributors (MIT): the 32-bit guest (arguments, guest addresses), the procedure table.
//
// NVN implemented on the host. Guest NVN objects hold a pointer to a host object in their first 8 bytes; builders and
// small state objects keep their fields in guest memory. Guest addresses are 32-bit offsets into rt_mem.
//
// Arguments: the game calls NVN with the 32-bit Arm procedure call standard, hard-float (AAPCS-VFP). Each procedure is
// declared with a signature string, and its arguments are decoded into x[] (every non-float argument, in order,
// widened to 64 bits) and f[] (the float arguments, in order): the same shape as LAS Recomp's AArch64 x / v
// registers, so its procedure bodies carry over.
//   i  32-bit integer, pointer, enum, bool, size_t / ptrdiff_t (32-bit here)
//   L  64-bit integer (NVNbufferAddress, NVNtextureHandle, NVNcommandHandle, timeouts): an even register pair or
//      8-aligned stack
//   f  float
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "../kernel.h"
#include "tegra.h"

typedef struct { uint64_t x[16]; float f[8]; } NvnArgs;
void nvn_decode(Cpu *c, const char *sig, NvnArgs *a);

typedef void (*NvnImpl)(Cpu *c, NvnArgs *a);
typedef struct { const char *name, *sig; NvnImpl fn; } NvnProc;

// A procedure: NVN(nvnDeviceGetInteger, "iii") { ... } with A(i), AF(i), AP(i), RET(v), RETF(f).
// Each one goes into a table section the loader (nvn_stub.c) searches by name.
#define NVN(name, sig)                                                                         \
    static void impl_##name(Cpu *c, NvnArgs *a);                                               \
    __attribute__((used, section("nvnp$b"))) static const NvnProc proc_##name = {#name, sig, impl_##name}; \
    static void impl_##name(Cpu *c, NvnArgs *a)
const NvnProc *nvn_find_proc(const char *name);

#define A(i) (a->x[(i)])
#define AF(i) (a->f[(i)])
#define AP(i) ((void *)(rt_mem + (uint32_t)a->x[(i)]))
#define RET(v) do { uint64_t v_ = (uint64_t)(v); c->r[0] = (uint32_t)v_; c->r[1] = (uint32_t)(v_ >> 32); } while (0)
#define RETF(v) (c->s[0] = (v))
#define GADDR(g) ((void *)(rt_mem + (uint32_t)(g)))
#define HOST(T, guest) ((T *)(uintptr_t)(*(uint64_t *)GADDR(guest)))
#define SET_HOST(guest, p) (*(uint64_t *)GADDR(guest) = (uint64_t)(uintptr_t)(p))
#define G(T, base, off) (*(T *)((uint8_t *)GADDR(base) + (off)))

// call a guest function from a procedure (the command memory callback); returns r0
uint32_t nvn_guest_call(Cpu *c, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);

typedef struct NvnPool {
    uint32_t storage, size;     // guest address and size of the pool's memory (GPU address == guest address)
    uint32_t flags;
} NvnPool;

typedef struct NvnTexture {
    TexLayout layout;
    uint32_t target, format, flags, width, height, depth, levels, samples, ds_mode;
    uint8_t swizzle[4];
    uint64_t stride;
    uint32_t addr;              // guest address of the texel storage
    NvnPool *pool;
    uint64_t pool_offset;
    void *backend;
    uint64_t debug_id;
    uint32_t pool_refs;
    uint8_t finalized;          // the game finalized it; texture pool slots that name it still sample it
    char label[64];
} NvnTexture;

typedef struct {
    uint32_t min_filter, mag_filter, wrap[3], compare_mode, compare_func, reduction;
    float lod_min, lod_max, lod_bias, max_aniso;
    float border[4];
    void *backend;
} NvnSamplerDesc;

typedef struct {
    uint32_t setmask;           // which fields are set
    uint16_t base_level, num_levels, min_layer, num_layers;
    uint32_t format, target, ds_mode;
    uint8_t swizzle[4];
} NvnTextureView;               // our layout of the guest NVNtextureView (0x28 bytes)

typedef struct {
    NvnTexture *tex;
    NvnTextureView view;
    bool has_view;
    uint32_t dead_format;
} NvnTexEntry;

typedef struct NvnDescPool {
    uint32_t addr;
    int count;
    void *entries;              // NvnTexEntry[] or NvnSamplerDesc[]
} NvnDescPool;

typedef struct NvnShaderStage {
    uint32_t stage;
    uint32_t code_addr;         // GPU (== guest) address of the code
    uint32_t control;           // guest address of the control section
    uint32_t const_offset, const_size;
    void *backend;
} NvnShaderStage;

typedef struct NvnProgram {
    NvnShaderStage stages[6];
    uint32_t stage_mask;
    void *backend;
} NvnProgram;

typedef struct NvnWindow {
    uint32_t textures[8];       // guest NVNtexture*
    int num, active, interval, next;
    int crop[4];
} NvnWindow;

typedef struct NvnSync {
    volatile uint64_t seq;      // signalled once the render queue has done this many items (exec.c)
} NvnSync;

typedef struct {
    uint32_t mem, size, used;   // current command memory chunk (guest address), its size, bytes used
    uint32_t start;             // first record of the list being recorded
    uint32_t callback, callback_data;
    uint32_t ctrl_size, ctrl_used;  // control memory: nothing is written there, but the game reads how much is used
    bool recording;
    uint32_t guest;             // the guest NVNcommandBuffer*
} NvnCmdBuf;

// One recorded command (on the host; an 8-byte token in guest memory names it): header, the call's integer and float
// arguments, copied data.
typedef struct {
    uint32_t op, size;          // bytes allocated, header included (at least what the command needs; cmdbuf.c reuses)
    uint64_t x[7];              // arguments 1..7 (after the command buffer)
    float f[4];
    uint8_t extra[];
} CmdRec;

enum {
    CMD_END = 0, CMD_JUMP, CMD_CALL,
    CMD_BIND_PROGRAM, CMD_BIND_BLEND, CMD_BIND_CHANNEL_MASK, CMD_BIND_COLOR, CMD_BIND_DEPTH_STENCIL,
    CMD_BIND_MULTISAMPLE, CMD_BIND_POLYGON, CMD_BIND_VERTEX_ATTRIB, CMD_BIND_VERTEX_STREAM,
    CMD_BIND_VERTEX_BUFFERS, CMD_BIND_UNIFORM_BUFFERS, CMD_BIND_STORAGE_BUFFERS, CMD_BIND_TEXTURES,
    CMD_BIND_IMAGES, CMD_SET_TEXTURE_POOL, CMD_SET_SAMPLER_POOL, CMD_SET_RENDER_TARGETS,
    CMD_SET_VIEWPORTS, CMD_SET_SCISSORS, CMD_SET_DEPTH_RANGES, CMD_SET_BLEND_COLOR, CMD_SET_STENCIL,
    CMD_SET_PRIMITIVE_RESTART, CMD_SET_ALPHA_REF, CMD_SET_DEPTH_BOUNDS, CMD_SET_POLYGON_OFFSET,
    CMD_SET_LINE_WIDTH, CMD_SET_POINT_SIZE, CMD_SET_SAMPLE_MASK, CMD_SET_RENDER_ENABLE,
    CMD_CLEAR_COLOR, CMD_CLEAR_DEPTH_STENCIL, CMD_CLEAR_TEXTURE, CMD_CLEAR_BUFFER,
    CMD_DRAW_ARRAYS, CMD_DRAW_ELEMENTS, CMD_DRAW_ARRAYS_INDIRECT, CMD_DRAW_ELEMENTS_INDIRECT,
    CMD_DISPATCH, CMD_DISPATCH_INDIRECT,
    CMD_COPY_BUFFER_TO_BUFFER, CMD_COPY_BUFFER_TO_TEXTURE, CMD_COPY_TEXTURE_TO_BUFFER,
    CMD_COPY_TEXTURE_TO_TEXTURE, CMD_DOWNSAMPLE, CMD_UPDATE_UNIFORM_BUFFER, CMD_FENCE_SYNC, CMD_WAIT_SYNC,
    CMD_BARRIER, CMD_SIGNAL_EVENT, CMD_WAIT_EVENT, CMD_REPORT_COUNTER, CMD_DISCARD_COLOR,
    CMD_DISCARD_DEPTH_STENCIL, CMD_SET_COPY_STRIDES, CMD_DRAW_TEXTURE, CMD_RESOLVE_DEPTH,
    CMD_COUNT
};

// the record behind a command token (cmdbuf.c); NULL if there is none at that guest address
const CmdRec *nvn_rec_at(uint32_t at);

// the backend: exec.c (counters, stats, pacing) hands each submitted list and present to the renderer (vk.c)
void backend_execute(uint64_t handle);
void backend_present(NvnTexture *tex, uint32_t guest_tex, int interval);   // interval: in 60 Hz frames (pacing)
uint64_t backend_seq(void);                    // the render queue position now (a fence placed now)
int backend_wait(uint64_t seq, uint64_t timeout_ns);   // until that position is drawn: 0 already, 1 waited, 2 timed out
void render_execute(uint32_t handle);
void render_present(NvnTexture *tex);
void render_geo_next(void);   // (render thread) after a game frame and its in-betweens: the next frame's geometry ring
struct InterpShot;
// frame interpolation: n in-betweens of the frame in tex, each into a held copy (slots); own: its own image, held first
int render_interp(NvnTexture *tex, int own, const struct InterpShot *shots, int n, int *slots);
int render_tape_ok(void);                     // the in-betweens can be made from the frame's tape (vk.c)
int render_hold(NvnTexture *tex);             // tex's image into a held copy (-1: none), shown later by render_show
void render_show(int slot);
void render_flush(void);   // (render thread) the work recorded so far to the GPU now (a held image due soon)
double render_wait_ms(void);                  // the render thread's waits for the GPU and the window so far
void render_texture_written(NvnTexture *tex);   // the CPU wrote its texels (WriteTexels): upload again
void render_range_written(uint32_t addr, uint32_t size);   // the CPU wrote guest memory (FlushMappedRange): textures there upload again
uint32_t nvn_window_origin(void);               // 0 lower left, 1 upper left (objects.c)
uint32_t nvn_depth_mode(void);                  // 0 near is -w, 1 near is 0
