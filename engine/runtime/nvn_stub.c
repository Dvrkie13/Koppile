// Copyright (c) 2026 Koppile contributors (MIT).
// A stand-in NVN for M2: nvnBootstrapLoader and nvnDeviceGetProcAddress hand out one host function per procedure
// name; each does nothing and returns a neutral value, so the game can get through its graphics setup to its frame
// loop. Nothing is drawn. M3 replaces this with the real renderer behind the same names.
// Every procedure the game asks for is logged once, with its first call: that list is M3's to-do list.
#include <string.h>
#include <windows.h>
#include "kernel.h"

#define MAXPROC 2048
static struct { char name[96]; uint32_t addr; volatile long calls; } g_proc_tab[MAXPROC];
static int g_nproc;
static SRWLOCK g_lk = SRWLOCK_INIT;
static uint32_t g_first_addr = ~0u;

static void read_name(uint32_t a, char *out, size_t n) {
    size_t i = 0;
    if (a)
        for (; i + 1 < n && rt_mem[a + i]; i++) out[i] = (char)rt_mem[a + i];
    out[i] = 0;
}

static int contains(const char *s, const char *w) { return strstr(s, w) != NULL; }

static void nvn_proc(Cpu *c);

// The memory behind builders, pools, buffers and textures (keyed by the guest address of the object), so Map and
// GetAddress can hand back the game's own memory: pool storage is the game's memory, a buffer is pool + offset.
#define NOBJ 65536
static struct { uint32_t key, addr, size; } g_obj[NOBJ];
static SRWLOCK g_obj_lk = SRWLOCK_INIT;
static void obj_set(uint32_t key, uint32_t addr, uint32_t size) {
    AcquireSRWLockExclusive(&g_obj_lk);
    uint32_t h = (key * 2654435761u) & (NOBJ - 1);
    for (int k = 0; k < NOBJ; k++, h = (h + 1) & (NOBJ - 1))
        if (!g_obj[h].key || g_obj[h].key == key) { g_obj[h].key = key; g_obj[h].addr = addr; g_obj[h].size = size; break; }
    ReleaseSRWLockExclusive(&g_obj_lk);
}
static int obj_get(uint32_t key, uint32_t *addr, uint32_t *size) {
    AcquireSRWLockShared(&g_obj_lk);
    uint32_t h = (key * 2654435761u) & (NOBJ - 1);
    int ok = 0;
    for (int k = 0; k < NOBJ && g_obj[h].key; k++, h = (h + 1) & (NOBJ - 1))
        if (g_obj[h].key == key) { *addr = g_obj[h].addr; *size = g_obj[h].size; ok = 1; break; }
    ReleaseSRWLockShared(&g_obj_lk);
    return ok;
}

// Texture builders' sizes (width, height, depth, levels), so GetStorageSize gives the game a size to allocate: 8 bytes
// a texel (enough for RGBA8 and RGBA16F), mip chain included, until M3 sizes textures by their format. (16 bytes a
// texel was too much: the game keeps its 1280x720 targets in a 16 MB heap and an allocation failed.)
static struct { uint32_t key, w, h, d, levels; } g_tb[4096];
static SRWLOCK g_tb_lk = SRWLOCK_INIT;
static int tb_slot(uint32_t key) {                  // (with g_tb_lk held) the builder's slot, made on first use
    uint32_t h = (key * 2654435761u) & 4095;
    for (int k = 0; k < 4096; k++, h = (h + 1) & 4095) {
        if (g_tb[h].key == key) return (int)h;
        if (!g_tb[h].key) { g_tb[h].key = key; g_tb[h].w = g_tb[h].h = g_tb[h].d = g_tb[h].levels = 1; return (int)h; }
    }
    return 0;
}
static int tex_builder(const char *name, Cpu *c) {  // handles the size setters and queries; 1 if it did
    const char *p = "nvnTextureBuilder";
    if (strncmp(name, p, strlen(p))) return 0;
    const char *n = name + strlen(p);
    AcquireSRWLockExclusive(&g_tb_lk);
    int s = tb_slot(c->r[0]), done = 1;
    if (!strcmp(n, "SetWidth")) g_tb[s].w = c->r[1];
    else if (!strcmp(n, "SetHeight")) g_tb[s].h = c->r[1];
    else if (!strcmp(n, "SetDepth")) g_tb[s].d = c->r[1];
    else if (!strcmp(n, "SetLevels")) g_tb[s].levels = c->r[1];
    else if (!strcmp(n, "SetSize1D")) { g_tb[s].w = c->r[1]; g_tb[s].h = g_tb[s].d = 1; }
    else if (!strcmp(n, "SetSize2D")) { g_tb[s].w = c->r[1]; g_tb[s].h = c->r[2]; g_tb[s].d = 1; }
    else if (!strcmp(n, "SetSize3D")) { g_tb[s].w = c->r[1]; g_tb[s].h = c->r[2]; g_tb[s].d = c->r[3]; }
    else if (!strcmp(n, "SetDefaults")) { g_tb[s].w = g_tb[s].h = g_tb[s].d = g_tb[s].levels = 1; }
    else if (!strcmp(n, "GetStorageSize")) {
        uint64_t one = (uint64_t)(g_tb[s].w ? g_tb[s].w : 1) * (g_tb[s].h ? g_tb[s].h : 1) * (g_tb[s].d ? g_tb[s].d : 1) * 8;
        uint64_t size = g_tb[s].levels > 1 ? one * 4 / 3 + 0x1000 : one;
        size = (size + 0x1FF) & ~0x1FFull;
        c->r[0] = size > 0x40000000u ? 0x40000000u : (uint32_t)size;
        c->r[1] = 0;
    } else if (!strcmp(n, "GetStorageAlignment")) { c->r[0] = 0x200; c->r[1] = 0; }
    else done = 0;
    ReleaseSRWLockExclusive(&g_tb_lk);
    return done && strncmp(n, "Set", 3) ? 1 : 0;     // setters still fall through (they return nothing anyway)
}

static uint32_t proc_addr(const char *name) {
    AcquireSRWLockExclusive(&g_lk);
    for (int i = 0; i < g_nproc; i++)
        if (!strcmp(g_proc_tab[i].name, name)) { uint32_t a = g_proc_tab[i].addr; ReleaseSRWLockExclusive(&g_lk); return a; }
    uint32_t a = 0;
    if (g_nproc < MAXPROC) {
        a = dispatch_host_fn(nvn_proc);
        if (g_first_addr == ~0u) g_first_addr = a;
        strncpy(g_proc_tab[g_nproc].name, name, sizeof g_proc_tab[0].name - 1);
        g_proc_tab[g_nproc].addr = a;
        g_nproc++;
    }
    ReleaseSRWLockExclusive(&g_lk);
    return a;
}

static void nvn_proc(Cpu *c) {
    // host function slots are handed out in order, so the procedure is found by its address
    const char *name = "?";
    int idx = -1;
    AcquireSRWLockShared(&g_lk);
    for (int i = 0; i < g_nproc; i++)
        if (g_proc_tab[i].addr == c->pc) { name = g_proc_tab[i].name; idx = i; break; }
    ReleaseSRWLockShared(&g_lk);
    if (idx >= 0 && InterlockedIncrement(&g_proc_tab[idx].calls) == 1)
        LOG("[nvn] first call: %s (r0 %08x r1 %08x r2 %08x r3 %08x, from %08x)\n", name, c->r[0], c->r[1], c->r[2],
            c->r[3], c->r[14]);

    if (!strcmp(name, "nvnDeviceGetProcAddress")) {                    // (device, name)
        char n[96];
        read_name(c->r[1], n, sizeof n);
        c->r[0] = proc_addr(n);
        return;
    }
    if (!strcmp(name, "nvnBootstrapLoader")) {
        char n[96];
        read_name(c->r[0], n, sizeof n);
        c->r[0] = proc_addr(n);
        return;
    }
    if (!strcmp(name, "nvnDeviceGetInteger")) {                        // (device, property, int *out)
        // the API version the game checks for (major 53, minor at least 312); other properties are mostly
        // alignments and sizes, where 0 would break the game's arithmetic: 0x100 until M3 knows each one
        int32_t v = c->r[1] == 0 ? 53 : c->r[1] == 1 ? 312 : 0x100;
        if (c->r[2]) memcpy(rt_mem + c->r[2], &v, 4);
        return;
    }
    uint32_t a = 0, s = 0;
    if (tex_builder(name, c)) return;
    if (!strcmp(name, "nvnMemoryPoolBuilderSetStorage")) {             // (builder, memory, size)
        obj_set(c->r[0], c->r[1], c->r[2]);
        return;
    }
    if (!strcmp(name, "nvnBufferBuilderSetStorage") || !strcmp(name, "nvnTextureBuilderSetStorage")) {
        // (builder, pool, offset[, size]): the pool's memory + offset
        if (obj_get(c->r[1], &a, &s)) obj_set(c->r[0], a + c->r[2], c->r[3]);
        return;
    }
    if (!strcmp(name, "nvnMemoryPoolInitialize") || !strcmp(name, "nvnBufferInitialize") ||
        !strcmp(name, "nvnTextureInitialize")) {                       // (object, builder) -> true
        if (obj_get(c->r[1], &a, &s)) obj_set(c->r[0], a, s);
        c->r[0] = 1;
        return;
    }
    if (!strcmp(name, "nvnMemoryPoolMap") || !strcmp(name, "nvnBufferMap")) {
        uint32_t obj = c->r[0];
        c->r[0] = obj_get(obj, &a, &s) ? a : 0;
        if (!c->r[0]) LOG("[nvn] %s: no storage known for %08x\n", name, obj);
        return;
    }
    if (!strcmp(name, "nvnMemoryPoolGetBufferAddress") || !strcmp(name, "nvnBufferGetAddress") ||
        !strcmp(name, "nvnTextureGetTextureAddress")) {                // GPU addresses: the guest address will do
        c->r[0] = obj_get(c->r[0], &a, &s) ? a : 0;
        c->r[1] = 0;
        return;
    }
    if (!strcmp(name, "nvnMemoryPoolGetSize") || !strcmp(name, "nvnBufferGetSize")) {
        c->r[0] = obj_get(c->r[0], &a, &s) ? s : 0;
        return;
    }
    if (!strcmp(name, "nvnWindowAcquireTexture")) {                    // (window, sync, int *index) -> success
        static volatile long next;
        int32_t i = (int32_t)(InterlockedIncrement(&next) & 1);
        if (c->r[2]) memcpy(rt_mem + c->r[2], &i, 4);
        c->r[0] = 0;
        return;
    }
    // ...Initialize and ...SetShaders -> true (NVNboolean); everything else -> 0 (acquire and wait results: success /
    // already signalled)
    c->r[0] = contains(name, "Initialize") || contains(name, "SetShaders") ? 1 : 0;
    c->r[1] = 0;
}

// the game's call to nvnBootstrapLoader (hooks.c): our procedures instead of the console's driver
void nvn_stub_bootstrap(Cpu *c) {
    char n[96];
    read_name(c->r[0], n, sizeof n);
    c->r[0] = proc_addr(n);
}
