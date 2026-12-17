// Copyright (c) 2026 Peiikai (LAS Recomp, MIT): adapted from LAS runtime/nvn/objects.c (builder field layouts,
// device values, descriptor pools, programs, window, state objects).
// Copyright (c) 2026 Koppile contributors (MIT): the 32-bit guest (signatures, 32-bit pointer arrays and guest
// addresses), the procedures this game uses.
//
// NVN objects, builders and state objects: everything except command recording (cmdbuf.c).
#include <stdlib.h>
#include <windows.h>
#include "nvn.h"
#include "interp.h"   // (frees wait for a running replay: it may use the object)

int nvn_objects_linked;
static volatile LONG64 next_debug_id = 1;

// ================================================================== device
static uint32_t device_integer(uint32_t which) {           // NVNdeviceInfo -> value (LAS Recomp's table)
    static const uint32_t v[] = {
        [0] = 53, [1] = 312,           // API version (this game asks for 53.312 or later)
        [2] = 14, [3] = 65536, [4] = 256, [5] = 8, [6] = 16, [7] = 4, [8] = 16, [9] = 32,
        [10] = 16, [11] = 4, [12] = 4, [13] = 4, [14] = 16, [15] = 32, [16] = 32,
        [17] = 256, [18] = 256,        // reserved texture / sampler descriptors
        [19] = 4, [20] = 8, [21] = 0x10000, [22] = 0x1000,
        [23] = 256, [24] = 256, [25] = 4096, [26] = 0x20000, [27] = 16,
        [28] = 1536, [29] = 1024, [30] = 64, [31] = 1536,
        [32] = 0x7FFFFFFF, [33] = 65535, [34] = 65535,
        [35] = 8, [36] = 1048576, [37] = 4096, [38] = 16, [39] = 0x10000,
        [40] = 1, [41] = 1, [42] = 1,
        [43] = 0x40000, [44] = 15, [45] = 2048,
        [46] = 1, [47] = 5, [48] = 1, [49] = 15,
        [50] = 256, [51] = 1, [52] = 0, [53] = 0, [54] = 0, [55] = 256, [56] = 1, [57] = 0x1000,
        [58] = 1, [59] = 1, [60] = 1, [61] = 1, [62] = 1, [63] = 1, [64] = 1,
    };
    return which < sizeof v / sizeof *v ? v[which] : 0;
}

NVN(nvnDeviceBuilderSetDefaults, "i") { G(uint32_t, A(0), 0) = 0; }
NVN(nvnDeviceBuilderSetFlags, "ii") { G(uint32_t, A(0), 0) = (uint32_t)A(1); }
NVN(nvnDeviceInitialize, "ii") { LOG("[nvn] device initialized\n"); RET(1); }
NVN(nvnDeviceFinalize, "i") { (void)c; (void)a; }
NVN(nvnDeviceSetDebugLabel, "ii") { (void)c; (void)a; }
NVN(nvnDeviceGetInteger, "iii") { if (A(2)) *(int32_t *)AP(2) = (int32_t)device_integer((uint32_t)A(1)); }
NVN(nvnDeviceGetCurrentTimestampInNanoseconds, "i") {
    RET(rt_cntvct() * 625 / 12);                           // (19.2 MHz counter -> ns)
}
NVN(nvnDeviceGetTimestampInNanoseconds, "ii") {           // counter.timestamp: GPU ticks (614.4 MHz)
    RET((uint64_t)((unsigned __int128)G(uint64_t, A(1), 8) * 625 / 384));
}
NVN(nvnDeviceGetTextureHandle, "iii") { RET((A(1) & 0xFFFFF) | ((A(2) & 0xFFF) << 20)); }
NVN(nvnDeviceGetTexelFetchHandle, "ii") { RET(A(1) & 0xFFFFF); }
NVN(nvnDeviceGetImageHandle, "ii") { RET(A(1) & 0xFFFFF); }
NVN(nvnDeviceGetSeparateTextureHandle, "ii") { RET(A(1) & 0xFFFFF); }
NVN(nvnDeviceGetSeparateSamplerHandle, "ii") { RET((A(1) & 0xFFF) << 20); }
static uint32_t window_origin, depth_mode;
NVN(nvnDeviceSetWindowOriginMode, "ii") { window_origin = (uint32_t)A(1); LOG("[nvn] window origin mode %u\n", window_origin); }
NVN(nvnDeviceGetWindowOriginMode, "i") { RET(window_origin); }
NVN(nvnDeviceSetDepthMode, "ii") { depth_mode = (uint32_t)A(1); LOG("[nvn] depth mode %u\n", depth_mode); }
NVN(nvnDeviceGetDepthMode, "i") { RET(depth_mode); }
uint32_t nvn_window_origin(void) { return window_origin; }
uint32_t nvn_depth_mode(void) { return depth_mode; }
NVN(nvnDeviceRegisterFastClearColor, "iii") { (void)a; RET(1); }
NVN(nvnDeviceRegisterFastClearColori, "iii") { (void)a; RET(1); }
NVN(nvnDeviceRegisterFastClearColorui, "iii") { (void)a; RET(1); }
NVN(nvnDeviceRegisterFastClearDepth, "if") { (void)a; RET(1); }
NVN(nvnDeviceApplyDeferredFinalizes, "ii") { (void)c; (void)a; }
NVN(nvnDeviceInstallDebugCallback, "iiii") { (void)c; (void)a; }

// ================================================================== queue
// QueueBuilder: device@0 flags@8 cmd@0xC compute@0x10 control@0x14 mem@0x18 memsize@0x20 flush@0x28 priority@0x2C
NVN(nvnQueueBuilderSetDevice, "ii") { G(uint64_t, A(0), 0) = A(1); }
NVN(nvnQueueBuilderSetDefaults, "i") {
    memset(AP(0), 0, 0x30);
    G(uint32_t, A(0), 0x0C) = 0x10000;
    G(uint32_t, A(0), 0x10) = 0x40000;
    G(uint32_t, A(0), 0x14) = 0x4000;
    G(uint32_t, A(0), 0x28) = 0x8000;
    G(uint32_t, A(0), 0x2C) = 1;
}
NVN(nvnQueueBuilderSetFlags, "ii") { G(uint32_t, A(0), 8) = (uint32_t)A(1); }
NVN(nvnQueueBuilderSetCommandMemorySize, "ii") { G(uint32_t, A(0), 0x0C) = (uint32_t)A(1); }
NVN(nvnQueueBuilderSetComputeMemorySize, "ii") { G(uint32_t, A(0), 0x10) = (uint32_t)A(1); }
NVN(nvnQueueBuilderSetControlMemorySize, "ii") { G(uint32_t, A(0), 0x14) = (uint32_t)A(1); }
NVN(nvnQueueBuilderSetQueueMemory, "iii") { G(uint64_t, A(0), 0x18) = A(1); G(uint64_t, A(0), 0x20) = A(2); }
NVN(nvnQueueBuilderSetCommandFlushThreshold, "ii") { G(uint32_t, A(0), 0x28) = (uint32_t)A(1); }
NVN(nvnQueueBuilderSetQueuePriority, "ii") { G(uint32_t, A(0), 0x2C) = (uint32_t)A(1); }
NVN(nvnQueueBuilderGetMemorySize, "i") { (void)a; RET(0x10000); }
NVN(nvnQueueBuilderGetQueueMemorySize, "i") { RET(G(uint64_t, A(0), 0x20)); }

NVN(nvnQueueInitialize, "ii") { (void)a; RET(1); }
NVN(nvnQueueFinalize, "i") { (void)c; (void)a; }
NVN(nvnQueueSetDebugLabel, "ii") { (void)c; (void)a; }
NVN(nvnQueueGetError, "ii") { (void)a; RET(0); }
NVN(nvnQueueSubmitCommands, "iii") {
    int n = (int)A(1);
    uint64_t h[64];
    if (n > 64) n = 64;
    memcpy(h, AP(2), (size_t)n * 8);                           // NVNcommandHandle[n]: 8 bytes each
    static int logn = -1;                                      // KOPPILE_NVN_LOG_LISTS=n: the first n submits too
    if (logn < 0) logn = getenv("KOPPILE_NVN_LOG_LISTS") ? atoi(getenv("KOPPILE_NVN_LOG_LISTS")) : 0;
    if (logn > 0) { logn--; LOG("[nvn] submit %d lists: %08llx %08llx %08llx (queue %08x)\n", n, (unsigned long long)h[0],
                                n > 1 ? (unsigned long long)h[1] : 0ull, n > 2 ? (unsigned long long)h[2] : 0ull, (uint32_t)A(0)); }
    for (int i = 0; i < n; i++) backend_execute(h[i]);
}
NVN(nvnQueueFlush, "i") { (void)c; (void)a; }
NVN(nvnQueueFinish, "i") { (void)c; (void)a; backend_wait(backend_seq(), ~0ull); }

static NvnSync *sync_of(uint64_t guest) {
    NvnSync *s = HOST(NvnSync, guest);
    if (!s) { s = calloc(1, sizeof *s); SET_HOST(guest, s); }
    return s;
}
// A fence is the render queue's position when placed (exec.c): signalled once everything submitted before it is drawn.
NVN(nvnQueueFenceSync, "iiii") { (void)c; sync_of(A(1))->seq = backend_seq(); }
NVN(nvnQueueWaitSync, "ii") { (void)a; RET(1); }               // (the queue runs in order anyway)
NVN(nvnSyncInitialize, "ii") { SET_HOST(A(0), calloc(1, sizeof(NvnSync))); RET(1); }
NVN(nvnSyncFinalize, "i") { (void)c; free(HOST(NvnSync, A(0))); SET_HOST(A(0), 0); }
NVN(nvnSyncSetDebugLabel, "ii") { (void)c; (void)a; }
NVN(nvnSyncWait, "iL") {                                     // (sync, timeout ns) -> already / satisfied / timed out
    NvnSync *s = HOST(NvnSync, A(0));
    RET(s ? backend_wait(s->seq, A(1)) : 0);
}

// ================================================================== memory pools
// Builder: device@0 flags@8 storage@0x10 size@0x18
NVN(nvnMemoryPoolBuilderSetDevice, "ii") { G(uint64_t, A(0), 0) = A(1); }
NVN(nvnMemoryPoolBuilderSetDefaults, "i") { memset(AP(0), 0, 0x20); G(uint32_t, A(0), 8) = 0x9; }
NVN(nvnMemoryPoolBuilderSetFlags, "ii") { G(uint32_t, A(0), 8) = (uint32_t)A(1); }
NVN(nvnMemoryPoolBuilderSetStorage, "iii") { G(uint64_t, A(0), 0x10) = A(1); G(uint64_t, A(0), 0x18) = A(2); }
NVN(nvnMemoryPoolBuilderGetFlags, "i") { RET(G(uint32_t, A(0), 8)); }
NVN(nvnMemoryPoolBuilderGetMemory, "i") { RET(G(uint32_t, A(0), 0x10)); }
NVN(nvnMemoryPoolBuilderGetSize, "i") { RET(G(uint32_t, A(0), 0x18)); }

NVN(nvnMemoryPoolInitialize, "ii") {
    NvnPool *p = calloc(1, sizeof *p);
    p->storage = G(uint32_t, A(1), 0x10);
    p->size = G(uint32_t, A(1), 0x18);
    p->flags = G(uint32_t, A(1), 8);
    SET_HOST(A(0), p);
    RET(1);
}
NVN(nvnMemoryPoolFinalize, "i") { (void)c; interp_free_begin(INTERP_FREE_POOL, 0); free(HOST(NvnPool, A(0))); SET_HOST(A(0), 0); interp_free_end(); }
NVN(nvnMemoryPoolSetDebugLabel, "ii") { (void)c; (void)a; }
NVN(nvnMemoryPoolMap, "i") { NvnPool *p = HOST(NvnPool, A(0)); RET(p ? p->storage : 0); }
NVN(nvnMemoryPoolGetBufferAddress, "i") { NvnPool *p = HOST(NvnPool, A(0)); RET(p ? p->storage : 0); }
NVN(nvnMemoryPoolGetSize, "i") { NvnPool *p = HOST(NvnPool, A(0)); RET(p ? p->size : 0); }
NVN(nvnMemoryPoolGetFlags, "i") { NvnPool *p = HOST(NvnPool, A(0)); RET(p ? p->flags : 0); }
// The CPU wrote [offset, +size) of a pool (the movie planes are written this way, each frame): textures there upload again.
NVN(nvnMemoryPoolFlushMappedRange, "iii") {
    (void)c;
    NvnPool *p = HOST(NvnPool, A(0));
    if (p && p->storage) render_range_written(p->storage + (uint32_t)A(1), (uint32_t)A(2));
}
NVN(nvnMemoryPoolInvalidateMappedRange, "iii") { (void)c; (void)a; }
// MapVirtual(pool, count, NVNmappingRequest *): requests of 0x28 bytes: physical pool (+0), its offset (+8),
// virtual offset (+0x10), size (+0x18), storage class (+0x20). The game maps one physical pool at offset 0 of its
// virtual pool (47.5 MB, at boot); the movie planes and many render targets live there. A virtual pool mapped from
// offset 0 gets the physical pool's guest storage, so its textures read what the CPU writes through the physical one.
// shortcut: one contiguous mapping from virtual offset 0; anything else is logged and left without storage.
NVN(nvnMemoryPoolMapVirtual, "iii") {
    NvnPool *p = HOST(NvnPool, A(0));
    for (uint32_t i = 0; p && i < (uint32_t)A(1); i++) {
        uint32_t req = (uint32_t)A(2) + i * 0x28;
        uint32_t phys_obj = G(uint32_t, req, 0);
        NvnPool *phys = phys_obj ? HOST(NvnPool, phys_obj) : NULL;
        uint32_t poff = G(uint32_t, req, 8), voff = G(uint32_t, req, 0x10), size = G(uint32_t, req, 0x18);
        if (phys && phys->storage && voff == 0 && !p->storage) {
            p->storage = phys->storage + poff;
            LOG("[nvn] virtual pool %08x mapped onto %08x + %#x (%#x bytes)\n", (uint32_t)A(0), phys->storage, poff, size);
        } else {
            static int n;
            if (n++ < 8) LOG("[nvn] MapVirtual %08x: %#x bytes at %#x from %08x + %#x not mapped\n", (uint32_t)A(0), size,
                             voff, phys ? phys->storage : 0, poff);
        }
    }
    RET(1);
}

// ================================================================== buffers
// Builder: device@0 pool@8 offset@0x10 size@0x18. Buffer: address@0 pool@8 offset@0x10 size@0x18 id@0x20
NVN(nvnBufferBuilderSetDevice, "ii") { G(uint64_t, A(0), 0) = A(1); }
NVN(nvnBufferBuilderSetDefaults, "i") { memset((uint8_t *)AP(0) + 8, 0, 0x18); }
NVN(nvnBufferBuilderSetStorage, "iiii") { G(uint64_t, A(0), 8) = A(1); G(uint64_t, A(0), 0x10) = A(2); G(uint64_t, A(0), 0x18) = A(3); }
NVN(nvnBufferInitialize, "ii") {
    uint64_t pool = G(uint64_t, A(1), 8), off = G(uint64_t, A(1), 0x10);
    NvnPool *p = pool ? HOST(NvnPool, pool) : NULL;
    G(uint64_t, A(0), 0) = p ? p->storage + off : 0;
    G(uint64_t, A(0), 8) = pool;
    G(uint64_t, A(0), 0x10) = off;
    G(uint64_t, A(0), 0x18) = G(uint64_t, A(1), 0x18);
    G(uint64_t, A(0), 0x20) = (uint64_t)InterlockedIncrement64(&next_debug_id);
    RET(1);
}
NVN(nvnBufferFinalize, "i") { (void)c; (void)a; }
NVN(nvnBufferSetDebugLabel, "ii") { (void)c; (void)a; }
NVN(nvnBufferMap, "i") { RET(G(uint32_t, A(0), 0)); }
NVN(nvnBufferGetAddress, "i") { RET(G(uint64_t, A(0), 0)); }
NVN(nvnBufferGetSize, "i") { RET(G(uint32_t, A(0), 0x18)); }
NVN(nvnBufferFlushMappedRange, "iii") { (void)c; (void)a; }
NVN(nvnBufferInvalidateMappedRange, "iii") { (void)c; (void)a; }

// ================================================================== textures
// TextureBuilder: device@0 flags@8 target@0xC width@0x10 height@0x14 depth@0x18 levels@0x1C format@0x20
//   samples@0x24 swizzle@0x28 dsmode@0x2C stride@0x30 pool@0x38 offset@0x40 packaged@0x48 layout@0x50
#define TB(T, off) G(T, A(0), off)
NVN(nvnTextureBuilderSetDevice, "ii") { TB(uint64_t, 0) = A(1); }
NVN(nvnTextureBuilderSetDefaults, "i") {
    memset((uint8_t *)AP(0) + 8, 0, 0x58);
    TB(uint32_t, 0xC) = 1;
    TB(uint32_t, 0x10) = TB(uint32_t, 0x14) = TB(uint32_t, 0x18) = 1;
    TB(uint32_t, 0x1C) = 1;
    TB(uint8_t, 0x28) = 2; TB(uint8_t, 0x29) = 3; TB(uint8_t, 0x2A) = 4; TB(uint8_t, 0x2B) = 5;
}
NVN(nvnTextureBuilderSetFlags, "ii") { TB(uint32_t, 8) = (uint32_t)A(1); }
NVN(nvnTextureBuilderSetTarget, "ii") { TB(uint32_t, 0xC) = (uint32_t)A(1); }
NVN(nvnTextureBuilderSetWidth, "ii") { TB(uint32_t, 0x10) = (uint32_t)A(1); }
NVN(nvnTextureBuilderSetHeight, "ii") { TB(uint32_t, 0x14) = (uint32_t)A(1); }
NVN(nvnTextureBuilderSetDepth, "ii") { TB(uint32_t, 0x18) = (uint32_t)A(1); }
NVN(nvnTextureBuilderSetSize1D, "ii") { TB(uint32_t, 0x10) = (uint32_t)A(1); TB(uint32_t, 0x14) = 1; TB(uint32_t, 0x18) = 1; }
NVN(nvnTextureBuilderSetSize2D, "iii") { TB(uint32_t, 0x10) = (uint32_t)A(1); TB(uint32_t, 0x14) = (uint32_t)A(2); TB(uint32_t, 0x18) = 1; }
NVN(nvnTextureBuilderSetSize3D, "iiii") {
    TB(uint32_t, 0x10) = (uint32_t)A(1); TB(uint32_t, 0x14) = (uint32_t)A(2); TB(uint32_t, 0x18) = (uint32_t)A(3);
}
NVN(nvnTextureBuilderSetLevels, "ii") { TB(uint32_t, 0x1C) = (uint32_t)A(1); }
NVN(nvnTextureBuilderSetFormat, "ii") { TB(uint32_t, 0x20) = (uint32_t)A(1); }
NVN(nvnTextureBuilderSetSamples, "ii") { TB(uint32_t, 0x24) = (uint32_t)A(1); }
NVN(nvnTextureBuilderSetSwizzle, "iiiii") {
    TB(uint8_t, 0x28) = (uint8_t)A(1); TB(uint8_t, 0x29) = (uint8_t)A(2);
    TB(uint8_t, 0x2A) = (uint8_t)A(3); TB(uint8_t, 0x2B) = (uint8_t)A(4);
}
NVN(nvnTextureBuilderSetDepthStencilMode, "ii") { TB(uint32_t, 0x2C) = (uint32_t)A(1); }
NVN(nvnTextureBuilderSetStride, "ii") { TB(uint64_t, 0x30) = (uint64_t)(int64_t)(int32_t)A(1); }
NVN(nvnTextureBuilderSetStorage, "iii") { TB(uint64_t, 0x38) = A(1); TB(uint64_t, 0x40) = A(2); }
NVN(nvnTextureBuilderSetPackagedTextureData, "ii") { TB(uint64_t, 0x48) = A(1); }
NVN(nvnTextureBuilderSetPackagedTextureLayout, "ii") { TB(uint64_t, 0x50) = A(1) ? *(uint64_t *)AP(1) : 0; }
NVN(nvnTextureBuilderGetStorageClass, "i") { (void)a; RET(0); }
NVN(nvnTextureBuilderGetZCullStorageSize, "i") { (void)a; RET(0); }

static bool target_is_array(uint32_t t) { return t == 3 || t == 4 || t == 6 || t == 8 || t == 9; }

static void builder_layout(uint32_t b, TexLayout *t) {
    uint32_t target = G(uint32_t, b, 0xC);
    t->fmt = nvn_format_info(G(uint32_t, b, 0x20));
    t->width = G(uint32_t, b, 0x10);
    t->height = target == 0 || target == 3 ? 1 : G(uint32_t, b, 0x14);
    if (target == 3) t->layers = G(uint32_t, b, 0x14);     // 1D array: height is the layer count
    t->depth = target == 2 ? G(uint32_t, b, 0x18) : 1;
    if (target_is_array(target) && target != 3) t->layers = G(uint32_t, b, 0x18);
    if (target == 8) t->layers = 6;
    if (!t->layers) t->layers = 1;
    t->levels = G(uint32_t, b, 0x1C) ? G(uint32_t, b, 0x1C) : 1;
    tegra_layout_init(t);
    // packaged textures were swizzled offline with their own block height: the layout's low word, log2(GOBs a block)
    uint64_t pl = G(uint64_t, b, 0x50);
    if (pl && (uint32_t)pl <= 5) t->block_height_log2 = (uint32_t)pl;
}
static bool is_linear(uint32_t b) { return (G(uint32_t, b, 8) & 0x10) || G(uint32_t, b, 0xC) == 10; }
static uint64_t builder_storage_size(uint32_t b) {
    if (G(uint32_t, b, 0xC) == 10) return (uint64_t)G(uint32_t, b, 0x10) * nvn_format_info(G(uint32_t, b, 0x20))->bpb;
    if (is_linear(b)) return G(uint64_t, b, 0x30) * G(uint32_t, b, 0x14);
    TexLayout t = {0};
    builder_layout(b, &t);
    return tegra_total_size(&t);
}
NVN(nvnTextureBuilderGetStorageSize, "i") { RET(builder_storage_size((uint32_t)A(0))); }
NVN(nvnTextureBuilderGetStorageAlignment, "i") { RET(is_linear((uint32_t)A(0)) ? 32 : 512); }

static NvnTexture *texture_from_builder(uint32_t b) {
    NvnTexture *t = calloc(1, sizeof *t);
    t->target = G(uint32_t, b, 0xC);
    t->flags = G(uint32_t, b, 8);
    t->width = G(uint32_t, b, 0x10);
    t->height = G(uint32_t, b, 0x14);
    t->depth = G(uint32_t, b, 0x18);
    t->levels = G(uint32_t, b, 0x1C) ? G(uint32_t, b, 0x1C) : 1;
    t->format = G(uint32_t, b, 0x20);
    t->samples = G(uint32_t, b, 0x24);
    memcpy(t->swizzle, GADDR(b + 0x28), 4);
    t->ds_mode = G(uint32_t, b, 0x2C);
    t->stride = G(uint64_t, b, 0x30);
    uint32_t pool = G(uint32_t, b, 0x38);
    t->pool = pool ? HOST(NvnPool, pool) : NULL;
    t->pool_offset = G(uint64_t, b, 0x40);
    t->addr = t->pool ? t->pool->storage + (uint32_t)t->pool_offset : 0;
    builder_layout(b, &t->layout);
    t->debug_id = (uint64_t)InterlockedIncrement64(&next_debug_id);
    return t;
}
NVN(nvnTextureInitialize, "ii") { SET_HOST(A(0), texture_from_builder((uint32_t)A(1))); RET(1); }
NVN(nvnTextureFinalize, "i") {
    (void)c;
    NvnTexture *t = HOST(NvnTexture, A(0));
    if (t) t->finalized = 1;                                    // kept: a texture pool slot holds its descriptor
    SET_HOST(A(0), 0);
}
NVN(nvnTextureSetDebugLabel, "ii") {
    (void)c;
    NvnTexture *t = HOST(NvnTexture, A(0));
    if (t && A(1)) strncpy(t->label, (const char *)AP(1), sizeof t->label - 1);
}
#define TEX HOST(NvnTexture, A(0))
NVN(nvnTextureGetFlags, "i") { RET(TEX->flags); }
NVN(nvnTextureGetTarget, "i") { RET(TEX->target); }
NVN(nvnTextureGetWidth, "i") { RET(TEX->width); }
NVN(nvnTextureGetHeight, "i") { RET(TEX->height); }
NVN(nvnTextureGetDepth, "i") { RET(TEX->depth); }
NVN(nvnTextureGetLevels, "i") { RET(TEX->levels); }
NVN(nvnTextureGetFormat, "i") { RET(TEX->format); }
NVN(nvnTextureGetSamples, "i") { RET(TEX->samples); }
NVN(nvnTextureGetStride, "i") { RET(TEX->stride); }
NVN(nvnTextureGetTextureAddress, "i") { RET(TEX->addr); }
NVN(nvnTextureGetStorageSize, "i") { RET(tegra_total_size(&TEX->layout)); }
NVN(nvnTextureGetZCullStorageSize, "i") { (void)a; RET(0); }
NVN(nvnTextureCompare, "ii") { RET(A(0) == A(1)); }
NVN(nvnTextureFlushTexels, "iii") { (void)c; (void)a; }
NVN(nvnTextureInvalidateTexels, "iii") { (void)c; (void)a; }

// texture views: our layout of the 0x28-byte guest struct
#define TV(T, off) G(T, A(0), off)
NVN(nvnTextureViewSetDefaults, "i") { memset(AP(0), 0, 0x28); }
NVN(nvnTextureViewSetLevels, "iii") { TV(uint32_t, 0) |= 1; TV(uint16_t, 4) = (uint16_t)A(1); TV(uint16_t, 6) = (uint16_t)A(2); }
NVN(nvnTextureViewSetLayers, "iii") { TV(uint32_t, 0) |= 2; TV(uint16_t, 8) = (uint16_t)A(1); TV(uint16_t, 10) = (uint16_t)A(2); }
NVN(nvnTextureViewSetFormat, "ii") { TV(uint32_t, 0) |= 4; TV(uint32_t, 12) = (uint32_t)A(1); }
NVN(nvnTextureViewSetSwizzle, "iiiii") {
    NvnTextureView *v = AP(0);
    v->setmask |= 8;
    v->swizzle[0] = (uint8_t)A(1); v->swizzle[1] = (uint8_t)A(2); v->swizzle[2] = (uint8_t)A(3); v->swizzle[3] = (uint8_t)A(4);
}
NVN(nvnTextureViewSetDepthStencilMode, "ii") { NvnTextureView *v = AP(0); v->setmask |= 16; v->ds_mode = (uint32_t)A(1); }
NVN(nvnTextureViewSetTarget, "ii") { NvnTextureView *v = AP(0); v->setmask |= 32; v->target = (uint32_t)A(1); }
NVN(nvnTextureViewCompare, "ii") { RET(memcmp(AP(0), AP(1), 0x1C) == 0); }

NVN(nvnTextureWriteTexels, "iiii") {                        // (texture, view, region, data): linear into block-linear
    (void)c;
    NvnTexture *t = HOST(NvnTexture, A(0));
    const int32_t *r = A(2) ? AP(2) : NULL;                    // xoffset, yoffset, zoffset, width, height, depth
    if (!t || !t->addr) return;
    LevelLayout l = tegra_level(&t->layout, 0);
    if (r && r[0] == 0 && r[1] == 0 && (uint32_t)r[3] == t->width && (uint32_t)r[4] == t->height)
        tegra_swizzle(AP(3), rt_mem + t->addr + l.offset, l.wb, l.hb, r[5] > 0 ? (uint32_t)r[5] : 1,
                      t->layout.fmt->bpb, l.block_height_log2, l.block_depth_log2);
    else {
        static int n;
        if (n++ < 4) LOG("[nvn] partial WriteTexels not done yet\n");
    }
    render_texture_written(t);
}

// ================================================================== samplers
// SamplerBuilder: device@0 then an NvnSamplerDesc at 8
#define SD ((NvnSamplerDesc *)((uint8_t *)AP(0) + 8))
NVN(nvnSamplerBuilderSetDevice, "ii") { G(uint64_t, A(0), 0) = A(1); }
NVN(nvnSamplerBuilderSetDefaults, "i") {
    NvnSamplerDesc *d = SD;
    memset(d, 0, sizeof *d);
    d->wrap[0] = d->wrap[1] = d->wrap[2] = 1;
    d->lod_max = 1000.0f; d->max_aniso = 1.0f;
    d->compare_func = 4;
}
NVN(nvnSamplerBuilderSetMinMagFilter, "iii") { SD->min_filter = (uint32_t)A(1); SD->mag_filter = (uint32_t)A(2); }
NVN(nvnSamplerBuilderSetWrapMode, "iiii") { SD->wrap[0] = (uint32_t)A(1); SD->wrap[1] = (uint32_t)A(2); SD->wrap[2] = (uint32_t)A(3); }
NVN(nvnSamplerBuilderSetLodClamp, "iff") { SD->lod_min = AF(0); SD->lod_max = AF(1); }
NVN(nvnSamplerBuilderSetLodBias, "if") { SD->lod_bias = AF(0); }
NVN(nvnSamplerBuilderSetCompare, "iii") { SD->compare_mode = (uint32_t)A(1); SD->compare_func = (uint32_t)A(2); }
NVN(nvnSamplerBuilderSetBorderColor, "ii") { memcpy(SD->border, AP(1), 16); }
NVN(nvnSamplerBuilderSetBorderColori, "ii") { memcpy(SD->border, AP(1), 16); }
NVN(nvnSamplerBuilderSetBorderColorui, "ii") { memcpy(SD->border, AP(1), 16); }
NVN(nvnSamplerBuilderSetMaxAnisotropy, "if") { SD->max_aniso = AF(0); }
NVN(nvnSamplerBuilderSetReductionFilter, "ii") { SD->reduction = (uint32_t)A(1); }
NVN(nvnSamplerInitialize, "ii") {
    NvnSamplerDesc *d = malloc(sizeof *d);
    *d = *(NvnSamplerDesc *)((uint8_t *)AP(1) + 8);
    SET_HOST(A(0), d);
    RET(1);
}
NVN(nvnSamplerFinalize, "i") { (void)c; free(HOST(NvnSamplerDesc, A(0))); SET_HOST(A(0), 0); }   // (no replay lock: pools hold copies, vk.c reads those)
NVN(nvnSamplerSetDebugLabel, "ii") { (void)c; (void)a; }
NVN(nvnSamplerCompare, "ii") {
    NvnSamplerDesc *x = HOST(NvnSamplerDesc, A(0)), *y = HOST(NvnSamplerDesc, A(1));
    RET(x && y && memcmp(x, y, offsetof(NvnSamplerDesc, backend)) == 0);
}

// ================================================================== descriptor pools
NvnDescPool *g_texture_pools[64], *g_sampler_pools[64];
SRWLOCK g_pool_lock = SRWLOCK_INIT;   // (vk.c's replays hold it shared: see register_texture)
static void desc_pool_init(uint32_t guest, uint32_t pool, uint32_t off, int count, size_t entry, NvnDescPool **reg) {
    NvnDescPool *d = calloc(1, sizeof *d);
    NvnPool *p = HOST(NvnPool, pool);
    d->addr = p ? p->storage + off : 0;
    d->count = count;
    d->entries = calloc((size_t)count, entry);
    SET_HOST(guest, d);
    G(uint64_t, guest, 8) = pool;
    G(uint64_t, guest, 16) = off;
    G(uint32_t, guest, 24) = (uint32_t)count;
    AcquireSRWLockExclusive(&g_pool_lock);
    for (int i = 0; i < 64; i++) if (!reg[i]) { reg[i] = d; break; }
    ReleaseSRWLockExclusive(&g_pool_lock);
}
NVN(nvnTexturePoolInitialize, "iiii") {                      // (pool, memory pool, offset, descriptors)
    desc_pool_init((uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2), (int)A(3), sizeof(NvnTexEntry), g_texture_pools);
    RET(1);
}
NVN(nvnTexturePoolFinalize, "i") { (void)c; (void)a; }
NVN(nvnTexturePoolSetDebugLabel, "ii") { (void)c; (void)a; }
NVN(nvnTexturePoolGetSize, "i") { RET(G(uint32_t, A(0), 24)); }
static void register_texture(NvnArgs *a) {                    // (pool, id, texture, view)
    NvnDescPool *d = HOST(NvnDescPool, A(0));
    int id = (int)A(1);
    if (!d || id < 0 || id >= d->count) return;
    NvnTexEntry *e = &((NvnTexEntry *)d->entries)[id];
    // A replay (frame interpolation, vk.c) reads the pool after the game's frame counts as done: a slot given another
    // texture meanwhile could show the next frame's texture in that in-between (seen: bursts of slots at a load, while a
    // title in-between replayed). The replay holds this lock shared, so the game waits for it then (rare).
    if (!TryAcquireSRWLockExclusive(&g_pool_lock)) {
        static int n;
        if (n++ < 4) LOG("[interp] a texture registration waited for a replay (%d so far)\n", n);
        AcquireSRWLockExclusive(&g_pool_lock);
    }
    if (e->tex && e->tex->pool_refs) e->tex->pool_refs--;
    e->tex = A(2) ? HOST(NvnTexture, A(2)) : NULL;
    if (e->tex) e->tex->pool_refs++;
    e->dead_format = 0;
    e->has_view = A(3) != 0;
    if (e->has_view) memcpy(&e->view, AP(3), sizeof e->view);
    ReleaseSRWLockExclusive(&g_pool_lock);
}
NVN(nvnTexturePoolRegisterTexture, "iiii") { (void)c; register_texture(a); }
NVN(nvnTexturePoolRegisterImage, "iiii") { (void)c; register_texture(a); }
NVN(nvnSamplerPoolInitialize, "iiii") {
    desc_pool_init((uint32_t)A(0), (uint32_t)A(1), (uint32_t)A(2), (int)A(3), sizeof(NvnSamplerDesc), g_sampler_pools);
    RET(1);
}
NVN(nvnSamplerPoolFinalize, "i") { (void)c; (void)a; }
NVN(nvnSamplerPoolSetDebugLabel, "ii") { (void)c; (void)a; }
NVN(nvnSamplerPoolRegisterSampler, "iii") {
    (void)c;
    NvnDescPool *d = HOST(NvnDescPool, A(0));
    int id = (int)A(1);
    NvnSamplerDesc *s = A(2) ? HOST(NvnSamplerDesc, A(2)) : NULL;
    if (d && s && id >= 0 && id < d->count) ((NvnSamplerDesc *)d->entries)[id] = *s;
}
NVN(nvnSamplerPoolRegisterSamplerBuilder, "iii") {
    (void)c;
    NvnDescPool *d = HOST(NvnDescPool, A(0));
    int id = (int)A(1);
    if (d && id >= 0 && id < d->count) ((NvnSamplerDesc *)d->entries)[id] = *(NvnSamplerDesc *)((uint8_t *)AP(2) + 8);
}

// ================================================================== programs
NVN(nvnProgramInitialize, "ii") { SET_HOST(A(0), calloc(1, sizeof(NvnProgram))); RET(1); }
NVN(nvnProgramFinalize, "i") { (void)c; interp_free_begin(INTERP_FREE_PROGRAM, 0); free(HOST(NvnProgram, A(0))); SET_HOST(A(0), 0); interp_free_end(); }
NVN(nvnProgramSetDebugLabel, "ii") { (void)c; (void)a; }
NVN(nvnProgramSetSampleShading, "ii") { (void)c; (void)a; }
// NVNshaderData[n] = {u64 data (GPU address), const void *control (4 bytes here, then 4 of padding)}: 16 bytes;
// and the Ext form is 16 bytes a stage too on the 32-bit side (seen in the game: LAS Recomp's 64-bit one is 24)
static void set_shaders(Cpu *c, NvnArgs *a, int stride) {
    NvnProgram *p = HOST(NvnProgram, A(0));
    int n = (int)A(1);
    if (!p) { RET(0); return; }
    memset(p->stages, 0, sizeof p->stages);
    p->stage_mask = 0;
    p->backend = NULL;
    for (int i = 0; i < n && i < 6; i++) {
        uint32_t ent = (uint32_t)A(2) + (uint32_t)(i * stride);
        uint32_t code = (uint32_t)G(uint64_t, ent, 0), control = G(uint32_t, ent, 8);
        uint32_t sph0 = G(uint32_t, code, 0x30), stage;         // the Maxwell program header, after NVN's 0x30 bytes
        switch ((sph0 >> 10) & 0xF) {
        case 1: stage = 0; break;                                // vertex
        case 5: stage = 1; break;                                // fragment
        case 4: stage = 2; break;                                // geometry
        case 2: stage = 3; break;                                // tessellation control
        case 3: stage = 4; break;                                // tessellation evaluation
        default: stage = 5; break;                               // compute (no header)
        }
        if (G(uint32_t, code, 0) != 0x12345678) stage = 5;
        p->stages[stage].stage = stage;
        p->stages[stage].code_addr = code;
        p->stages[stage].control = control;
        p->stages[stage].const_offset = G(uint32_t, control, 0x700);
        p->stages[stage].const_size = G(uint32_t, control, 0x6FC);
        p->stage_mask |= 1u << stage;
    }
    RET(1);
}
NVN(nvnProgramSetShaders, "iii") { set_shaders(c, a, 16); }
NVN(nvnProgramSetShadersExt, "iii") { set_shaders(c, a, 16); }

// ================================================================== window
// WindowBuilder: device@0 native@8 num@0x10 textures@0x18 interval@0x20 active@0x24
NVN(nvnWindowBuilderSetDevice, "ii") { G(uint64_t, A(0), 0) = A(1); }
NVN(nvnWindowBuilderSetDefaults, "i") { memset((uint8_t *)AP(0) + 8, 0, 0x20); G(uint32_t, A(0), 0x20) = 1; }
NVN(nvnWindowBuilderSetNativeWindow, "ii") { G(uint64_t, A(0), 8) = A(1); }
NVN(nvnWindowBuilderSetTextures, "iii") { G(uint32_t, A(0), 0x10) = (uint32_t)A(1); G(uint64_t, A(0), 0x18) = A(2); }
NVN(nvnWindowBuilderSetPresentInterval, "ii") { G(uint32_t, A(0), 0x20) = (uint32_t)A(1); }
NVN(nvnWindowBuilderSetNumActiveTextures, "ii") { G(uint32_t, A(0), 0x24) = (uint32_t)A(1); }
NVN(nvnWindowInitialize, "ii") {
    NvnWindow *w = calloc(1, sizeof *w);
    w->num = (int)G(uint32_t, A(1), 0x10);
    if (w->num > 8) w->num = 8;
    memcpy(w->textures, GADDR(G(uint32_t, A(1), 0x18)), (size_t)w->num * 4);   // NVNtexture *[n]: 4 bytes each
    w->interval = (int)G(uint32_t, A(1), 0x20);
    w->active = G(uint32_t, A(1), 0x24) ? (int)G(uint32_t, A(1), 0x24) : w->num;
    SET_HOST(A(0), w);
    LOG("[nvn] window with %d textures, present interval %d\n", w->num, w->interval);
    RET(1);
}
NVN(nvnWindowFinalize, "i") { (void)c; (void)a; }
NVN(nvnWindowSetDebugLabel, "ii") { (void)c; (void)a; }
#define WIN HOST(NvnWindow, A(0))
NVN(nvnWindowGetNumTextures, "i") { RET(WIN->num); }
NVN(nvnWindowGetNumActiveTextures, "i") { RET(WIN->active); }
NVN(nvnWindowSetNumActiveTextures, "ii") { WIN->active = (int)A(1); }
NVN(nvnWindowGetPresentInterval, "i") { RET(WIN->interval); }
NVN(nvnWindowSetPresentInterval, "ii") { WIN->interval = (int)A(1); }
NVN(nvnWindowSetCrop, "iiiii") { int *cr = WIN->crop; cr[0] = (int)A(1); cr[1] = (int)A(2); cr[2] = (int)A(3); cr[3] = (int)A(4); }
NVN(nvnWindowGetCrop, "ii") { memcpy(AP(1), WIN->crop, 16); }
NVN(nvnWindowAcquireTexture, "iii") {                         // (window, sync, int *index)
    NvnWindow *w = WIN;
    if (A(1)) sync_of(A(1))->seq = backend_seq();             // (the texture is free once what came before is drawn)
    *(int32_t *)AP(2) = w->next;
    w->next = (w->next + 1) % (w->active ? w->active : 1);
    RET(0);                                                    // NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_SUCCESS
}
NVN(nvnQueueAcquireTexture, "iii") {
    NvnWindow *w = HOST(NvnWindow, A(1));
    *(int32_t *)AP(2) = w->next;
    w->next = (w->next + 1) % (w->active ? w->active : 1);
    RET(0);
}
NVN(nvnQueuePresentTexture, "iii") {                          // (queue, window, index)
    (void)c;
    NvnWindow *w = HOST(NvnWindow, A(1));
    int i = (int)A(2);
    if (w && i >= 0 && i < w->num) backend_present(HOST(NvnTexture, w->textures[i]), w->textures[i], w->interval);
}

// ================================================================== small state objects
// BlendState (8): target, srcC, dstC, srcA, dstA, eqC, eqA, advanced
NVN(nvnBlendStateSetDefaults, "i") { uint8_t *b = AP(0); b[0] = 0; b[1] = 2; b[2] = 1; b[3] = 2; b[4] = 1; b[5] = 1; b[6] = 1; b[7] = 0; }
NVN(nvnBlendStateSetBlendTarget, "ii") { G(uint8_t, A(0), 0) = (uint8_t)A(1); }
NVN(nvnBlendStateSetBlendFunc, "iiiii") { uint8_t *b = AP(0); b[1] = (uint8_t)A(1); b[2] = (uint8_t)A(2); b[3] = (uint8_t)A(3); b[4] = (uint8_t)A(4); }
NVN(nvnBlendStateSetBlendEquation, "iii") { G(uint8_t, A(0), 5) = (uint8_t)A(1); G(uint8_t, A(0), 6) = (uint8_t)A(2); }
NVN(nvnBlendStateSetAdvancedMode, "ii") { G(uint8_t, A(0), 7) = (uint8_t)A(1); }
// ChannelMaskState (4): 4 bits a target
NVN(nvnChannelMaskStateSetDefaults, "i") { G(uint32_t, A(0), 0) = 0xFFFFFFFF; }
NVN(nvnChannelMaskStateSetChannelMask, "iiiiii") {
    int t = (int)A(1);
    uint32_t m = (A(2) ? 1 : 0) | (A(3) ? 2 : 0) | (A(4) ? 4 : 0) | (A(5) ? 8 : 0);
    G(uint32_t, A(0), 0) = (G(uint32_t, A(0), 0) & ~(0xFu << (t * 4))) | (m << (t * 4));
}
// ColorState (4): blend enable mask, logic op, alpha test
NVN(nvnColorStateSetDefaults, "i") { G(uint8_t, A(0), 0) = 0; G(uint8_t, A(0), 1) = 3; G(uint8_t, A(0), 2) = 8; }
NVN(nvnColorStateSetBlendEnable, "iii") {
    uint8_t m = G(uint8_t, A(0), 0), bit = (uint8_t)(1u << A(1));
    G(uint8_t, A(0), 0) = A(2) ? (uint8_t)(m | bit) : (uint8_t)(m & ~bit);
}
NVN(nvnColorStateSetLogicOp, "ii") { G(uint8_t, A(0), 1) = (uint8_t)A(1); }
NVN(nvnColorStateSetAlphaTest, "ii") { G(uint8_t, A(0), 2) = (uint8_t)A(1); }
// DepthStencilState (8): [0] depth test [1] depth write [2] depth func [3] stencil test [4] front | back func << 4
//   [5..7] the ops (front fail, zfail, zpass, back) in 4-bit fields
NVN(nvnDepthStencilStateSetDefaults, "i") { uint8_t *d = AP(0); d[0] = 0; d[1] = 1; d[2] = 2; d[3] = 0; d[4] = 0x88; d[5] = d[6] = d[7] = 0x11; }
NVN(nvnDepthStencilStateSetDepthTestEnable, "ii") { G(uint8_t, A(0), 0) = (uint8_t)A(1); }
NVN(nvnDepthStencilStateSetDepthWriteEnable, "ii") { G(uint8_t, A(0), 1) = (uint8_t)A(1); }
NVN(nvnDepthStencilStateSetDepthFunc, "ii") { G(uint8_t, A(0), 2) = (uint8_t)A(1); }
NVN(nvnDepthStencilStateSetStencilTestEnable, "ii") { G(uint8_t, A(0), 3) = (uint8_t)A(1); }
NVN(nvnDepthStencilStateSetStencilFunc, "iii") {
    uint8_t *d = AP(0);
    int face = (int)A(1);                                      // 1 front, 2 back, 3 both
    if (face & 1) d[4] = (uint8_t)((d[4] & 0xF0) | (A(2) & 0xF));
    if (face & 2) d[4] = (uint8_t)((d[4] & 0x0F) | ((A(2) & 0xF) << 4));
}
NVN(nvnDepthStencilStateSetStencilOp, "iiiii") {
    uint8_t *d = AP(0);
    int face = (int)A(1);
    uint32_t ops = (uint32_t)((A(2) & 0xF) | (A(3) & 0xF) << 4 | (A(4) & 0xF) << 8);
    uint32_t packed = d[5] | d[6] << 8 | d[7] << 16;
    if (face & 1) packed = (packed & ~0xFFFu) | ops;
    if (face & 2) packed = (packed & 0xFFF) | ops << 12;
    d[5] = (uint8_t)packed; d[6] = (uint8_t)(packed >> 8); d[7] = (uint8_t)(packed >> 16);
}
// MultisampleState (0x18): enable@0 samples@4 raster@8 a2c@0xC a2cdither@0xD cov2color@0xE output@0xF
NVN(nvnMultisampleStateSetDefaults, "i") { memset(AP(0), 0, 0x18); G(uint8_t, A(0), 0) = 1; G(uint8_t, A(0), 0xD) = 1; }
NVN(nvnMultisampleStateSetMultisampleEnable, "ii") { G(uint8_t, A(0), 0) = (uint8_t)A(1); }
NVN(nvnMultisampleStateSetSamples, "ii") { G(uint32_t, A(0), 4) = (uint32_t)A(1); }
NVN(nvnMultisampleStateSetRasterSamples, "ii") { G(uint32_t, A(0), 8) = (uint32_t)A(1); }
NVN(nvnMultisampleStateSetAlphaToCoverageEnable, "ii") { G(uint8_t, A(0), 0xC) = (uint8_t)A(1); }
NVN(nvnMultisampleStateSetAlphaToCoverageDither, "ii") { G(uint8_t, A(0), 0xD) = (uint8_t)A(1); }
// PolygonState (4): cull, front face, polygon mode, offset enables
NVN(nvnPolygonStateSetDefaults, "i") { uint8_t *p = AP(0); p[0] = 0; p[1] = 1; p[2] = 2; p[3] = 0; }
NVN(nvnPolygonStateSetCullFace, "ii") { G(uint8_t, A(0), 0) = (uint8_t)A(1); }
NVN(nvnPolygonStateSetFrontFace, "ii") { G(uint8_t, A(0), 1) = (uint8_t)A(1); }
NVN(nvnPolygonStateSetPolygonMode, "ii") { G(uint8_t, A(0), 2) = (uint8_t)A(1); }
NVN(nvnPolygonStateSetPolygonOffsetEnables, "ii") { G(uint8_t, A(0), 3) = (uint8_t)A(1); }
// VertexAttribState (4): format bits 0-7, stream bits 8-12, relative offset bits 13-31
NVN(nvnVertexAttribStateSetDefaults, "i") { G(uint32_t, A(0), 0) = 0; }
NVN(nvnVertexAttribStateSetFormat, "iii") {
    uint32_t v = G(uint32_t, A(0), 0);
    G(uint32_t, A(0), 0) = (v & 0x1F00) | (uint32_t)(A(1) & 0xFF) | (uint32_t)(A(2) << 13);
}
NVN(nvnVertexAttribStateSetStreamIndex, "ii") { G(uint32_t, A(0), 0) = (G(uint32_t, A(0), 0) & ~0x1F00u) | (uint32_t)((A(1) & 0x1F) << 8); }
// VertexStreamState (8): stride, divisor
NVN(nvnVertexStreamStateSetDefaults, "i") { G(uint64_t, A(0), 0) = 0; }
NVN(nvnVertexStreamStateSetStride, "ii") { G(uint32_t, A(0), 0) = (uint32_t)A(1); }
NVN(nvnVertexStreamStateSetDivisor, "ii") { G(uint32_t, A(0), 4) = (uint32_t)A(1); }
