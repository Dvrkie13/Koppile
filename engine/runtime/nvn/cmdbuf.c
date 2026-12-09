// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): adapted from LAS runtime/nvn/cmdbuf.c (records in the game's command
// memory, the record shapes of each command).
// Copyright (c) 2026 Koppile contributors (MIT): the 32-bit guest (signatures, 4-byte pointer arrays, guest calls).
//
// NVN command buffers. Each command takes an 8-byte token in the game's own command memory (so its memory management
// and out-of-memory callback work as designed; the game sizes that memory for NVN's compact commands, which LAS
// Recomp's whole records in guest memory outgrew here) and its CmdRec lives on the host, found by the token's guest
// address (nvn_rec_at). A command handle is the guest address of a list's first token.
#include <stdlib.h>
#include <windows.h>
#include "nvn.h"

int nvn_cmdbuf_linked;

#define TOKEN 8u
#define TOKEN_MAGIC 0x444D434Bu                                 // "KCMD"
#define JUMP_RESERVE TOKEN
static NvnCmdBuf *cb_of(uint64_t guest) { return HOST(NvnCmdBuf, guest); }

// guest token address -> host record: a slot per 8-byte token, in 64 KB pages made on first use. No lock: a token is
// written by the one thread recording into that memory, and read only after its list is submitted (as on the console,
// command memory isn't rewritten while the GPU may still read it). A token written again reuses the record it held.
// Each page also has a slab of fixed-size record slots, one per token, so a list's records lie in order in host
// memory, as its tokens do in the game's (one calloc per record scattered them: about a cache miss per command,
// `rec` 11% of the game's thread at legacy 120). Records larger than a slot are heap records, as before.
#define SLOT 128u
typedef struct { CmdRec *at[0x10000 / TOKEN]; _Alignas(64) uint8_t slab[0x10000 / TOKEN][SLOT]; } RecPage;
static RecPage *g_rec_pages[1u << 16];
static CmdRec **rec_slot(uint32_t at, int make, uint8_t **slab) {
    RecPage *pg = g_rec_pages[at >> 16];
    if (!pg && make) {
        RecPage *n = VirtualAlloc(NULL, sizeof *n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);   // (zeroed; touched lazily)
        if (!n) FATAL("[nvn] out of host memory for command records\n");
        pg = InterlockedCompareExchangePointer((void **)&g_rec_pages[at >> 16], n, NULL);
        if (pg) VirtualFree(n, 0, MEM_RELEASE);
        else {
            static volatile LONG made;
            LONG m = InterlockedIncrement(&made);
            if (!(m & (m - 1))) LOG("[nvn] %ld pages of command records (%.0f MB of host memory)\n", m, m * (sizeof *n / 1048576.0));
            pg = n;
        }
    }
    if (!pg) return NULL;
    if (slab) *slab = pg->slab[(at & 0xFFFF) / TOKEN];
    return &pg->at[(at & 0xFFFF) / TOKEN];
}
const CmdRec *nvn_rec_at(uint32_t at) {
    if (G(uint32_t, at, 0) != TOKEN_MAGIC) return NULL;
    CmdRec **s = rec_slot(at, 0, NULL);
    return s ? *s : NULL;
}

NVN(nvnCommandBufferInitialize, "ii") {
    NvnCmdBuf *cb = calloc(1, sizeof *cb);
    cb->guest = (uint32_t)A(0);
    SET_HOST(A(0), cb);
    RET(1);
}
NVN(nvnCommandBufferFinalize, "i") { (void)c; free(cb_of(A(0))); SET_HOST(A(0), 0); }
NVN(nvnCommandBufferSetDebugLabel, "ii") { (void)c; (void)a; }

// a record of `size` bytes (header included) for the token at `at`
static CmdRec *raw_rec(uint32_t at, uint32_t op, uint32_t size) {
    uint8_t *slab;
    CmdRec **s = rec_slot(at, 1, &slab), *r = *s;
    if (!r && size <= SLOT) r = *s = (CmdRec *)slab, r->size = SLOT;   // (first use of this token: its slot)
    if (r && r->size >= size) {                                // the same commands come back each frame: reuse
        uint32_t cap = r->size;
        memset(r, 0, size);
        r->size = cap;
    } else {
        // the old record isn't freed: the render thread (exec.c) may still be drawing the list it belongs to.
        // shortcut: it is kept for good (a token's record only grows, so this stops once each has its largest size);
        // free them a frame later if the log ever shows memory climbing.
        r = *s = calloc(1, size);
        r->size = size;
    }
    r->op = op;
    G(uint32_t, at, 0) = TOKEN_MAGIC;
    G(uint32_t, at, 4) = op;
    return r;
}

NVN(nvnCommandBufferAddCommandMemory, "iiii") {               // (cmd, memory pool, offset, size)
    (void)c;
    NvnCmdBuf *cb = cb_of(A(0));
    NvnPool *p = HOST(NvnPool, A(1));
    uint32_t mem = (p ? p->storage : 0) + (uint32_t)A(2), size = (uint32_t)A(3);
    static int logmem = -1;
    if (logmem < 0) logmem = getenv("KOPPILE_NVN_LOG_MEM") != NULL;
    if (logmem) LOG("[nvn] cmd %08x AddCommandMemory %08x + %u (was used %u of %u, recording %d)\n", cb->guest, mem, size,
                    cb->used, cb->size, cb->recording);
    if (cb->recording && cb->mem) {                            // chain the list being recorded into the new chunk
        CmdRec *j = raw_rec(cb->mem + cb->used, CMD_JUMP, sizeof(CmdRec));
        j->x[0] = mem;
    }
    cb->mem = mem;
    cb->size = size;
    cb->used = 0;
}
NVN(nvnCommandBufferAddControlMemory, "iii") {               // (cmd, memory, size)
    (void)c;
    NvnCmdBuf *cb = cb_of(A(0));
    cb->ctrl_size = (uint32_t)A(2);
    cb->ctrl_used = 0;
}
NVN(nvnCommandBufferGetCommandMemorySize, "i") { RET(cb_of(A(0))->size); }
NVN(nvnCommandBufferGetCommandMemoryUsed, "i") { RET(cb_of(A(0))->used); }
NVN(nvnCommandBufferGetCommandMemoryFree, "i") {
    NvnCmdBuf *cb = cb_of(A(0));
    RET(cb->size > cb->used + JUMP_RESERVE ? cb->size - cb->used - JUMP_RESERVE : 0);
}
// Real NVN puts a few bytes of control memory in every list, and the game skips a list whose control memory used is 0
// (its worker lists, 08899970). So a recorded list uses CTRL_PER_LIST bytes of it.
#define CTRL_PER_LIST 32u
NVN(nvnCommandBufferGetControlMemorySize, "i") { RET(cb_of(A(0))->ctrl_size); }
NVN(nvnCommandBufferGetControlMemoryUsed, "i") { RET(cb_of(A(0))->ctrl_used); }
NVN(nvnCommandBufferGetControlMemoryFree, "i") {
    NvnCmdBuf *cb = cb_of(A(0));
    RET(cb->ctrl_size > cb->ctrl_used ? cb->ctrl_size - cb->ctrl_used : 0);
}
NVN(nvnCommandBufferSetMemoryCallback, "ii") { (void)c; cb_of(A(0))->callback = (uint32_t)A(1); }
NVN(nvnCommandBufferSetMemoryCallbackData, "ii") { (void)c; cb_of(A(0))->callback_data = (uint32_t)A(1); }
NVN(nvnCommandBufferSetCommandMemoryCallbackEnabled, "ii") { (void)c; (void)a; }

// Reserve a record. May call the game back for more memory (its callback calls AddCommandMemory), so the arguments
// are decoded before.
static CmdRec *rec(Cpu *c, NvnCmdBuf *cb, uint32_t op, uint32_t extra) {
    uint32_t size = (uint32_t)((sizeof(CmdRec) + extra + 7) & ~7u);
    for (int tries = 0; !cb->mem || cb->used + TOKEN + JUMP_RESERVE > cb->size; tries++) {
        if (!cb->callback || tries == 2)
            FATAL("[nvn] command buffer %08x out of command memory (chunk %08x size %u used %u, callback %08x)\n",
                  cb->guest, cb->mem, cb->size, cb->used, cb->callback);
        // callback(cmd, NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_COMMAND_MEMORY, minSize, data)
        nvn_guest_call(c, cb->callback, cb->guest, 0, TOKEN + JUMP_RESERVE, cb->callback_data);
    }
    CmdRec *r = raw_rec(cb->mem + cb->used, op, size);
    cb->used += TOKEN;
    return r;
}

NVN(nvnCommandBufferBeginRecording, "i") {
    NvnCmdBuf *cb = cb_of(A(0));
    cb->recording = true;
    if (!cb->ctrl_size || cb->ctrl_used + CTRL_PER_LIST <= cb->ctrl_size) cb->ctrl_used += CTRL_PER_LIST;
    rec(c, cb, CMD_BARRIER, 0);                               // makes sure memory exists; the list starts here
    cb->start = cb->mem + cb->used - TOKEN;
}
NVN(nvnCommandBufferEndRecording, "i") {
    NvnCmdBuf *cb = cb_of(A(0));
    rec(c, cb, CMD_END, 0);
    cb->recording = false;
    static int logn = -1;                                      // KOPPILE_NVN_LOG_LISTS=n: the first n lists recorded
    if (logn < 0) logn = getenv("KOPPILE_NVN_LOG_LISTS") ? atoi(getenv("KOPPILE_NVN_LOG_LISTS")) : 0;
    if (logn > 0) { logn--; LOG("[nvn] list %08x recorded by %08x (lr %08x)\n", cb->start, cb->guest, c->r[14]); }
    RET(cb->start);                                            // NVNcommandHandle (64-bit: r0:r1)
}
NVN(nvnCommandBufferIsRecording, "i") { RET(cb_of(A(0))->recording); }

// ---- generic recorders: arguments 1.. go into x[0..6], the floats into f[]
static CmdRec *record(Cpu *c, uint32_t op, uint32_t extra, const NvnArgs *s) {
    CmdRec *r = rec(c, cb_of(s->x[0]), op, extra);
    memcpy(r->x, s->x + 1, sizeof r->x);
    memcpy(r->f, s->f, sizeof r->f);
    return r;
}
// with a copy of `len` bytes from the guest pointer in argument `arg`
static CmdRec *record_copy(Cpu *c, NvnArgs *a, uint32_t op, int arg, uint32_t len) {
    CmdRec *r = record(c, op, len, a);
    if (a->x[arg] && len) memcpy(r->extra, AP(arg), len);
    return r;
}
#define PLAIN(name, sig, op) NVN(name, sig) { record(c, op, 0, a); }

// ---- state
NVN(nvnCommandBufferBindProgram, "iii") {                    // (cmd, program, stage bits)
    CmdRec *r = record(c, CMD_BIND_PROGRAM, 0, a);
    r->x[0] = A(1) ? (uint64_t)(uintptr_t)HOST(NvnProgram, A(1)) : 0;
}
NVN(nvnCommandBufferBindBlendState, "ii") { record_copy(c, a, CMD_BIND_BLEND, 1, 8); }
NVN(nvnCommandBufferBindChannelMaskState, "ii") { record_copy(c, a, CMD_BIND_CHANNEL_MASK, 1, 4); }
NVN(nvnCommandBufferBindColorState, "ii") { record_copy(c, a, CMD_BIND_COLOR, 1, 4); }
NVN(nvnCommandBufferBindDepthStencilState, "ii") { record_copy(c, a, CMD_BIND_DEPTH_STENCIL, 1, 8); }
NVN(nvnCommandBufferBindMultisampleState, "ii") { record_copy(c, a, CMD_BIND_MULTISAMPLE, 1, 0x18); }
NVN(nvnCommandBufferBindPolygonState, "ii") { record_copy(c, a, CMD_BIND_POLYGON, 1, 4); }
NVN(nvnCommandBufferBindVertexAttribState, "iii") { record_copy(c, a, CMD_BIND_VERTEX_ATTRIB, 2, (uint32_t)A(1) * 4); }
NVN(nvnCommandBufferBindVertexStreamState, "iii") { record_copy(c, a, CMD_BIND_VERTEX_STREAM, 2, (uint32_t)A(1) * 8); }

// (cmd, first, count, const NVNbufferRange *) and the single forms; NVNbufferRange = {u64 address, u64 size}
NVN(nvnCommandBufferBindVertexBuffers, "iiii") { record_copy(c, a, CMD_BIND_VERTEX_BUFFERS, 3, (uint32_t)A(2) * 16); }
NVN(nvnCommandBufferBindVertexBuffer, "iiLi") {               // (cmd, index, address, size); NVNsizeiptr is 32-bit here
    CmdRec *r = record(c, CMD_BIND_VERTEX_BUFFERS, 16, a);
    r->x[0] = A(1); r->x[1] = 1;
    memcpy(r->extra, &a->x[2], 16);
}
NVN(nvnCommandBufferBindUniformBuffers, "iiiii") { record_copy(c, a, CMD_BIND_UNIFORM_BUFFERS, 4, (uint32_t)A(3) * 16); }
NVN(nvnCommandBufferBindUniformBuffer, "iiiLi") {             // (cmd, stage, index, address, size)
    CmdRec *r = record(c, CMD_BIND_UNIFORM_BUFFERS, 16, a);
    r->x[0] = A(1); r->x[1] = A(2); r->x[2] = 1;
    memcpy(r->extra, &a->x[3], 16);
}
NVN(nvnCommandBufferBindStorageBuffers, "iiiii") { record_copy(c, a, CMD_BIND_STORAGE_BUFFERS, 4, (uint32_t)A(3) * 16); }
NVN(nvnCommandBufferBindStorageBuffer, "iiiLi") {
    CmdRec *r = record(c, CMD_BIND_STORAGE_BUFFERS, 16, a);
    r->x[0] = A(1); r->x[1] = A(2); r->x[2] = 1;
    memcpy(r->extra, &a->x[3], 16);
}
// (cmd, stage, first, count, const NVNtextureHandle *): 8 bytes each
NVN(nvnCommandBufferBindTextures, "iiiii") { record_copy(c, a, CMD_BIND_TEXTURES, 4, (uint32_t)A(3) * 8); }
NVN(nvnCommandBufferBindTexture, "iiiL") {                    // (cmd, stage, index, handle)
    CmdRec *r = record(c, CMD_BIND_TEXTURES, 8, a);
    r->x[0] = A(1); r->x[1] = A(2); r->x[2] = 1;
    memcpy(r->extra, &a->x[3], 8);
}
NVN(nvnCommandBufferBindImages, "iiiii") { record_copy(c, a, CMD_BIND_IMAGES, 4, (uint32_t)A(3) * 8); }
NVN(nvnCommandBufferBindImage, "iiiL") {
    CmdRec *r = record(c, CMD_BIND_IMAGES, 8, a);
    r->x[0] = A(1); r->x[1] = A(2); r->x[2] = 1;
    memcpy(r->extra, &a->x[3], 8);
}
NVN(nvnCommandBufferSetTexturePool, "ii") {
    CmdRec *r = record(c, CMD_SET_TEXTURE_POOL, 0, a);
    r->x[0] = A(1) ? (uint64_t)(uintptr_t)HOST(NvnDescPool, A(1)) : 0;
}
NVN(nvnCommandBufferSetSamplerPool, "ii") {
    CmdRec *r = record(c, CMD_SET_SAMPLER_POOL, 0, a);
    r->x[0] = A(1) ? (uint64_t)(uintptr_t)HOST(NvnDescPool, A(1)) : 0;
}

// SetRenderTargets(cmd, n, const NVNtexture *const *colors, const NVNtextureView *const *views, depth, depthView):
// the arrays hold 4-byte guest pointers
typedef struct {
    uint64_t tex[8];
    NvnTextureView views[8];
    uint8_t has_view[8];
    uint64_t depth;
    NvnTextureView dview;
    uint8_t has_dview;
} RtRec;
NVN(nvnCommandBufferSetRenderTargets, "iiiiii") {
    int n = (int)A(1);
    if (n > 8) n = 8;
    if (n < 0) n = 0;
    RtRec rt = {0};
    const uint32_t *colors = A(2) ? AP(2) : NULL, *views = A(3) ? AP(3) : NULL;
    for (int i = 0; i < n; i++) {
        rt.tex[i] = colors && colors[i] ? (uint64_t)(uintptr_t)HOST(NvnTexture, colors[i]) : 0;
        if (views && views[i]) { rt.has_view[i] = 1; memcpy(&rt.views[i], GADDR(views[i]), sizeof(NvnTextureView)); }
    }
    rt.depth = A(4) ? (uint64_t)(uintptr_t)HOST(NvnTexture, A(4)) : 0;
    if (A(5)) { rt.has_dview = 1; memcpy(&rt.dview, AP(5), sizeof(NvnTextureView)); }
    CmdRec *r = record(c, CMD_SET_RENDER_TARGETS, sizeof rt, a);
    r->x[0] = (uint64_t)n;
    memcpy(r->extra, &rt, sizeof rt);
}

NVN(nvnCommandBufferSetViewports, "iiii") { record_copy(c, a, CMD_SET_VIEWPORTS, 3, (uint32_t)A(2) * 16); }
NVN(nvnCommandBufferSetViewport, "iiiii") {                   // (cmd, x, y, w, h)
    float v[4] = {(float)(int32_t)A(1), (float)(int32_t)A(2), (float)(int32_t)A(3), (float)(int32_t)A(4)};
    CmdRec *r = record(c, CMD_SET_VIEWPORTS, 16, a);
    r->x[0] = 0; r->x[1] = 1;
    memcpy(r->extra, v, 16);
}
NVN(nvnCommandBufferSetScissors, "iiii") { record_copy(c, a, CMD_SET_SCISSORS, 3, (uint32_t)A(2) * 16); }
NVN(nvnCommandBufferSetScissor, "iiiii") {
    int32_t v[4] = {(int32_t)A(1), (int32_t)A(2), (int32_t)A(3), (int32_t)A(4)};
    CmdRec *r = record(c, CMD_SET_SCISSORS, 16, a);
    r->x[0] = 0; r->x[1] = 1;
    memcpy(r->extra, v, 16);
}
NVN(nvnCommandBufferSetDepthRanges, "iiii") { record_copy(c, a, CMD_SET_DEPTH_RANGES, 3, (uint32_t)A(2) * 8); }
NVN(nvnCommandBufferSetDepthRange, "iff") {
    CmdRec *r = record(c, CMD_SET_DEPTH_RANGES, 8, a);
    r->x[0] = 0; r->x[1] = 1;
    memcpy(r->extra, a->f, 8);
}
NVN(nvnCommandBufferSetBlendColor, "ii") { record_copy(c, a, CMD_SET_BLEND_COLOR, 1, 16); }
NVN(nvnCommandBufferSetStencilRef, "iii") { CmdRec *r = record(c, CMD_SET_STENCIL, 0, a); r->x[6] = 0; }
NVN(nvnCommandBufferSetStencilMask, "iii") { CmdRec *r = record(c, CMD_SET_STENCIL, 0, a); r->x[6] = 1; }
NVN(nvnCommandBufferSetStencilValueMask, "iii") { CmdRec *r = record(c, CMD_SET_STENCIL, 0, a); r->x[6] = 2; }
PLAIN(nvnCommandBufferSetPrimitiveRestart, "iii", CMD_SET_PRIMITIVE_RESTART)
PLAIN(nvnCommandBufferSetAlphaRef, "if", CMD_SET_ALPHA_REF)
PLAIN(nvnCommandBufferSetDepthBounds, "iiff", CMD_SET_DEPTH_BOUNDS)
PLAIN(nvnCommandBufferSetPolygonOffsetClamp, "ifff", CMD_SET_POLYGON_OFFSET)
PLAIN(nvnCommandBufferSetLineWidth, "if", CMD_SET_LINE_WIDTH)
PLAIN(nvnCommandBufferSetPointSize, "if", CMD_SET_POINT_SIZE)
PLAIN(nvnCommandBufferSetSampleMask, "ii", CMD_SET_SAMPLE_MASK)
PLAIN(nvnCommandBufferSetRenderEnable, "ii", CMD_SET_RENDER_ENABLE)
NVN(nvnCommandBufferSetDepthClamp, "ii") { (void)c; (void)a; }
NVN(nvnCommandBufferSetRasterizerDiscard, "ii") { (void)c; (void)a; }
NVN(nvnCommandBufferSetShaderScratchMemory, "iiii") { (void)c; (void)a; }

// ---- clears
NVN(nvnCommandBufferClearColor, "iiii") { record_copy(c, a, CMD_CLEAR_COLOR, 2, 16); }       // (cmd, index, color, mask)
NVN(nvnCommandBufferClearColori, "iiii") { CmdRec *r = record_copy(c, a, CMD_CLEAR_COLOR, 2, 16); r->x[5] = 1; }
NVN(nvnCommandBufferClearColorui, "iiii") { CmdRec *r = record_copy(c, a, CMD_CLEAR_COLOR, 2, 16); r->x[5] = 2; }
PLAIN(nvnCommandBufferClearDepthStencil, "ifiii", CMD_CLEAR_DEPTH_STENCIL)  // (cmd, depth, depth mask, stencil, mask)
NVN(nvnCommandBufferDiscardColor, "ii") {                     // treated as a clear to 0 (as the Switch reads it back)
    CmdRec *r = record(c, CMD_CLEAR_COLOR, 16, a);
    memset(r->extra, 0, 16);
    r->x[2] = 0xF;
    r->x[5] = 0;
}
NVN(nvnCommandBufferDiscardDepthStencil, "i") { (void)c; (void)a; }
// ClearTexture(cmd, texture, view, region, color, mask)
typedef struct { uint64_t tex; NvnTextureView view; uint8_t has_view; int32_t region[6]; float color[4]; } ClearTexRec;
static void clear_texture(Cpu *c, NvnArgs *a, int kind) {
    ClearTexRec ct = {0};
    ct.tex = A(1) ? (uint64_t)(uintptr_t)HOST(NvnTexture, A(1)) : 0;
    if (A(2)) { ct.has_view = 1; memcpy(&ct.view, AP(2), sizeof ct.view); }
    if (A(3)) memcpy(ct.region, AP(3), sizeof ct.region);
    if (A(4)) memcpy(ct.color, AP(4), 16);
    CmdRec *r = record(c, CMD_CLEAR_TEXTURE, sizeof ct, a);
    r->x[6] = (uint64_t)kind;
    memcpy(r->extra, &ct, sizeof ct);
}
NVN(nvnCommandBufferClearTexture, "iiiiii") { clear_texture(c, a, 0); }
NVN(nvnCommandBufferClearTexturei, "iiiiii") { clear_texture(c, a, 1); }
NVN(nvnCommandBufferClearTextureui, "iiiiii") { clear_texture(c, a, 2); }

// ---- draws: (cmd, mode, first, count) / (cmd, mode, type, count, index buffer, base vertex, base instance, instances)
NVN(nvnCommandBufferDrawArrays, "iiii") { CmdRec *r = record(c, CMD_DRAW_ARRAYS, 0, a); r->x[3] = 0; r->x[4] = 1; }
NVN(nvnCommandBufferDrawArraysInstanced, "iiiiii") { record(c, CMD_DRAW_ARRAYS, 0, a); }
// KOPPILE_NVN_DRAW_STACK=<index count>: for the first 64 indexed draws of that count, log who recorded them: lr and
// the stack words that look like return addresses (just after a BL/BLX in a module's code). A debugging aid.
static void draw_stack(Cpu *c, NvnArgs *a) {
    static long want = -1, max;                               // KOPPILE_NVN_DRAW_STACK_MAX: draws logged (64)
    if (want < 0) {
        const char *e = getenv("KOPPILE_NVN_DRAW_STACK"), *m = getenv("KOPPILE_NVN_DRAW_STACK_MAX");
        want = e ? atol(e) : 0;
        max = m ? atol(m) : 64;
    }
    if (!want || (uint32_t)A(3) != (uint32_t)want) return;
    static volatile LONG n;
    if (InterlockedIncrement(&n) > max) return;
    MemRegion st;
    kmem_query(c->r[13], &st);
    char buf[640];
    int len = snprintf(buf, sizeof buf, "[nvn] draw count %u cmd %08x lr %08x, stack:", (uint32_t)A(3), (uint32_t)A(0),
                       c->r[14]);
    for (uint32_t p = c->r[13], k = 0; p + 4 <= st.addr + st.size && p < c->r[13] + 0x1000 && k < 24; p += 4) {
        uint32_t w = G(uint32_t, p, 0) & ~1u;
        for (int i = 0; i < koppile_module_count; i++) {
            const GameModule *m = koppile_modules[i];
            if (w < m->text_lo + 4 || w >= m->text_hi) continue;
            uint32_t ins = G(uint32_t, w - 4, 0);
            if ((ins & 0x0F000000u) == 0x0B000000u || (ins & 0x0FFFFFF0u) == 0x012FFF30u || (ins >> 25) == 0x7D) {
                len += snprintf(buf + len, sizeof buf - len, " %08x", w);
                k++;
            }
        }
    }
    LOG("%s\n", buf);
}
NVN(nvnCommandBufferDrawElements, "iiiiL") {
    draw_stack(c, a);
    CmdRec *r = record(c, CMD_DRAW_ELEMENTS, 0, a);
    r->x[4] = 0; r->x[5] = 0; r->x[6] = 1;                     // base vertex, base instance, instances
}
NVN(nvnCommandBufferDrawElementsBaseVertex, "iiiiLi") {
    draw_stack(c, a);
    CmdRec *r = record(c, CMD_DRAW_ELEMENTS, 0, a);
    r->x[5] = 0; r->x[6] = 1;
}
NVN(nvnCommandBufferDrawElementsInstanced, "iiiiLiii") { draw_stack(c, a); record(c, CMD_DRAW_ELEMENTS, 0, a); }
PLAIN(nvnCommandBufferDrawArraysIndirect, "iiL", CMD_DRAW_ARRAYS_INDIRECT)
PLAIN(nvnCommandBufferDrawElementsIndirect, "iiiLL", CMD_DRAW_ELEMENTS_INDIRECT)
PLAIN(nvnCommandBufferDispatchCompute, "iiii", CMD_DISPATCH)

// ---- copies
typedef struct { uint64_t tex; NvnTextureView view; uint8_t has_view; int32_t region[6]; } TexRef;
static void tex_ref(TexRef *t, uint32_t tex, uint32_t view, uint32_t region) {
    t->tex = tex ? (uint64_t)(uintptr_t)HOST(NvnTexture, tex) : 0;
    if (view) { t->has_view = 1; memcpy(&t->view, GADDR(view), sizeof t->view); }
    if (region) memcpy(t->region, GADDR(region), sizeof t->region);
}
NVN(nvnCommandBufferCopyBufferToTexture, "iLiiii") {          // (cmd, src address, dst, dstView, dstRegion, flags)
    TexRef t = {0};
    tex_ref(&t, (uint32_t)A(2), (uint32_t)A(3), (uint32_t)A(4));
    CmdRec *r = record(c, CMD_COPY_BUFFER_TO_TEXTURE, sizeof t, a);
    memcpy(r->extra, &t, sizeof t);
}
NVN(nvnCommandBufferCopyTextureToBuffer, "iiiiLi") {          // (cmd, src, srcView, srcRegion, dst address, flags)
    TexRef t = {0};
    tex_ref(&t, (uint32_t)A(1), (uint32_t)A(2), (uint32_t)A(3));
    CmdRec *r = record(c, CMD_COPY_TEXTURE_TO_BUFFER, sizeof t, a);
    memcpy(r->extra, &t, sizeof t);
}
NVN(nvnCommandBufferCopyTextureToTexture, "iiiiiiii") {       // (cmd, src, srcView, srcRegion, dst, dstView, dstRegion, flags)
    TexRef t[2] = {{0}};
    tex_ref(&t[0], (uint32_t)A(1), (uint32_t)A(2), (uint32_t)A(3));
    tex_ref(&t[1], (uint32_t)A(4), (uint32_t)A(5), (uint32_t)A(6));
    CmdRec *r = record(c, CMD_COPY_TEXTURE_TO_TEXTURE, sizeof t, a);
    memcpy(r->extra, t, sizeof t);
}
PLAIN(nvnCommandBufferCopyBufferToBuffer, "iLLii", CMD_COPY_BUFFER_TO_BUFFER)   // (cmd, src, dst, size, flags)
NVN(nvnCommandBufferDownsample, "iii") {
    TexRef t[2] = {{0}};
    tex_ref(&t[0], (uint32_t)A(1), 0, 0);
    tex_ref(&t[1], (uint32_t)A(2), 0, 0);
    CmdRec *r = record(c, CMD_DOWNSAMPLE, sizeof t, a);
    memcpy(r->extra, t, sizeof t);
}
// UpdateUniformBuffer(cmd, buffer address, buffer size, offset, data size, data)
NVN(nvnCommandBufferUpdateUniformBuffer, "iLiiii") { record_copy(c, a, CMD_UPDATE_UNIFORM_BUFFER, 5, (uint32_t)A(4)); }

// ---- synchronisation and the rest
NVN(nvnCommandBufferFenceSync, "iiii") { record(c, CMD_FENCE_SYNC, 0, a); }
PLAIN(nvnCommandBufferWaitSync, "ii", CMD_WAIT_SYNC)
PLAIN(nvnCommandBufferBarrier, "ii", CMD_BARRIER)
PLAIN(nvnCommandBufferReportCounter, "iiL", CMD_REPORT_COUNTER)                    // (cmd, counter, buffer address)
NVN(nvnCommandBufferCallCommands, "iii") { record_copy(c, a, CMD_CALL, 2, (uint32_t)A(1) * 8); }
NVN(nvnCommandBufferCopyCommands, "iii") { record_copy(c, a, CMD_CALL, 2, (uint32_t)A(1) * 8); }
NVN(nvnCommandBufferInsertDebugMarker, "ii") { (void)c; (void)a; }
NVN(nvnCommandBufferPushDebugGroup, "ii") { (void)c; (void)a; }
NVN(nvnCommandBufferPopDebugGroup, "i") { (void)c; (void)a; }
