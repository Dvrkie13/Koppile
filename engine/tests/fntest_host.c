// Copyright (c) 2026 Koppile contributors (MIT).
// Whole-function differential test host (engine/tests/fntest.py): runs recompiled game functions from given start
// states on the linked game modules and writes the resulting state and every changed byte of memory.
//
// Memory: the modules' linked images (made by fntest.py from the player's files, in build/) are loaded at their bases;
// every other page is filled on first touch with the same pseudo-random pattern the Unicorn side uses. Pages start
// read-only, so the first write to a page faults once and marks it dirty; after a sample, dirty module pages are
// restored from a pristine copy and other pages are dropped.
//   fntest_host <images.txt> <in.bin> <out.bin>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include "rt.h"

typedef struct { uint32_t base, size; uint8_t *pristine; } Img;
static Img g_img[8];
static int g_nimg;
#define MAXDIRTY 4096
static uint32_t g_dirty[MAXDIRTY];
static int g_ndirty, g_overflow;
#define MAXLAZY 65536
static uint32_t g_lazy[MAXLAZY];
static int g_nlazy;
static uint32_t g_seed;
static jmp_buf g_jb;
static volatile int g_status;      // 0 returned, 1 svc, 2 udf/bkpt
// recorded mode (a 4th argument, pages.bin from runtime/fnrec.c): the sample's own pages of memory
static const uint8_t *g_store;
#define MAXREC 256
static uint32_t g_rec_page[MAXREC], g_rec_id[MAXREC], g_nrec;
static volatile int g_unrec;       // touched memory the recording doesn't have

static inline uint32_t fill_word(uint32_t a, uint32_t seed) {
    uint32_t h = a ^ seed;
    h *= 0x9E3779B1u; h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
    return h;
}
static Img *img_of(uint32_t a) {
    for (int i = 0; i < g_nimg; i++)
        if (a - g_img[i].base < g_img[i].size) return &g_img[i];
    return NULL;
}
static void page_original(uint32_t page, uint8_t *out) {
    for (uint32_t i = 0; i < g_nrec; i++)
        if (g_rec_page[i] == page) { memcpy(out, g_store + (size_t)g_rec_id[i] * 4096, 4096); return; }
    Img *m = img_of(page);
    if (m) { memcpy(out, m->pristine + (page - m->base), 4096); return; }
    for (uint32_t i = 0; i < 1024; i++) ((uint32_t *)out)[i] = fill_word(page + i * 4, g_seed);
}

static LONG WINAPI on_fault(EXCEPTION_POINTERS *e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    int write = e->ExceptionRecord->ExceptionInformation[0] == 1;
    uint8_t *a = (uint8_t *)e->ExceptionRecord->ExceptionInformation[1];
    if (a < rt_mem || a >= rt_mem + GUEST_SPACE + 0x10000) return EXCEPTION_CONTINUE_SEARCH;
    if (a >= rt_mem + GUEST_SPACE) {
        VirtualAlloc(rt_mem + ((a - rt_mem) & ~0xFFFull), 0x1000, MEM_COMMIT, PAGE_READWRITE);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    uint32_t page = (uint32_t)((a - rt_mem) & ~0xFFFull);
    MEMORY_BASIC_INFORMATION mi;
    VirtualQuery(rt_mem + page, &mi, sizeof mi);
    if (mi.State != MEM_COMMIT) {      // first touch of a non-module page: fill it
        if (g_nlazy >= MAXLAZY || !VirtualAlloc(rt_mem + page, 0x1000, MEM_COMMIT, PAGE_READWRITE))
            return EXCEPTION_CONTINUE_SEARCH;
        g_lazy[g_nlazy++] = page;
        if (g_store) g_unrec = 1;
        page_original(page, rt_mem + page);
        DWORD old;
        VirtualProtect(rt_mem + page, 0x1000, PAGE_READONLY, &old);
        if (!write) return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (write) {
        if (g_ndirty < MAXDIRTY) g_dirty[g_ndirty++] = page; else g_overflow = 1;
        DWORD old;
        VirtualProtect(rt_mem + page, 0x1000, PAGE_READWRITE, &old);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void rt_svc(Cpu *c, uint32_t imm, uint32_t pc) { (void)c; (void)imm; (void)pc; g_status = 1; longjmp(g_jb, 1); }
void rt_udf(Cpu *c, uint32_t pc, const char *why) { (void)c; (void)pc; (void)why; g_status = 2; longjmp(g_jb, 1); }
void rt_bkpt(Cpu *c, uint32_t imm, uint32_t pc) { (void)c; (void)imm; (void)pc; g_status = 2; longjmp(g_jb, 1); }
// hook sites run the original instruction; a patched-over function (game_gfx_lock) is not tested here
int rt_hook(Cpu *c, uint32_t s) { (void)c; (void)s; return 0; }
void game_gfx_lock(Cpu *c) { (void)c; g_status = 2; longjmp(g_jb, 1); }

#pragma pack(push, 1)
typedef struct {
    uint32_t fn, seed;
    uint32_t r[15];
    uint32_t flags, fpscr;
    uint64_t d[32];
    uint32_t tls, npages;          // then npages x (page, id in pages.bin)
} SampleIn;
typedef struct {
    uint32_t status;
    uint32_t r[15];
    uint32_t flags, fpscr;
    uint64_t d[32];
    uint32_t nchanges;
} SampleOut;
#pragma pack(pop)

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: fntest_host <images.txt> <in> <out> [pages.bin]\n"); return 2; }
    if (mem_init()) return 2;
    if (argc > 4) {
        HANDLE fh = CreateFileA(argv[4], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        HANDLE mh = fh == INVALID_HANDLE_VALUE ? NULL : CreateFileMappingA(fh, NULL, PAGE_READONLY, 0, 0, NULL);
        g_store = mh ? MapViewOfFile(mh, FILE_MAP_READ, 0, 0, 0) : NULL;
        if (!g_store) { fprintf(stderr, "fntest_host: can't map %s\n", argv[4]); return 2; }
    }
    FILE *mf = fopen(argv[1], "r");
    if (!mf) { fprintf(stderr, "fntest_host: no %s\n", argv[1]); return 2; }
    char path[1024];
    unsigned base, size;
    while (g_nimg < 8 && fscanf(mf, "%x %x %1023[^\n]\n", &base, &size, path) == 3) {
        Img *m = &g_img[g_nimg++];
        m->base = base; m->size = size;
        m->pristine = malloc(size);
        FILE *f = fopen(path, "rb");
        if (!f || fread(m->pristine, 1, size, f) != size) { fprintf(stderr, "fntest_host: can't read %s\n", path); return 2; }
        fclose(f);
        VirtualAlloc(rt_mem + base, size, MEM_COMMIT, PAGE_READWRITE);
        memcpy(rt_mem + base, m->pristine, size);
        DWORD old;
        VirtualProtect(rt_mem + base, size, PAGE_READONLY, &old);
    }
    fclose(mf);
    AddVectoredExceptionHandler(1, on_fault);
    dispatch_init();
    FILE *in = fopen(argv[2], "rb"), *out = fopen(argv[3], "wb");
    if (!in || !out) return 2;
    static Cpu cpu;
    static uint8_t orig[4096];
    SampleIn s;
    while (fread(&s, sizeof s, 1, in) == 1) {
        GuestFn f = dispatch_lookup(s.fn);
        // the sample's recorded pages: over the module images, or committed fresh (dropped after the sample)
        g_nrec = 0; g_unrec = 0; g_nlazy = 0;
        int overlaid[MAXREC];
        for (uint32_t k = 0; k < s.npages; k++) {
            uint32_t e[2];
            if (fread(e, 4, 2, in) != 2) return 2;
            if (g_nrec >= MAXREC || !g_store) continue;
            uint32_t page = e[0];
            g_rec_page[g_nrec] = page; g_rec_id[g_nrec] = e[1];
            DWORD old;
            if (img_of(page)) {
                VirtualProtect(rt_mem + page, 0x1000, PAGE_READWRITE, &old);
                overlaid[g_nrec] = 1;
            } else {
                VirtualAlloc(rt_mem + page, 0x1000, MEM_COMMIT, PAGE_READWRITE);
                g_lazy[g_nlazy++] = page;
                overlaid[g_nrec] = 0;
            }
            memcpy(rt_mem + page, g_store + (size_t)e[1] * 4096, 4096);
            VirtualProtect(rt_mem + page, 0x1000, PAGE_READONLY, &old);
            g_nrec++;
        }
        memset(&cpu, 0, sizeof cpu);
        cpu.tpidruro = s.tls;
        memcpy(cpu.r, s.r, sizeof s.r);
        cpu.n = s.flags >> 31; cpu.z = (s.flags >> 30) & 1; cpu.cf = (s.flags >> 29) & 1; cpu.v = (s.flags >> 28) & 1;
        cpu.q = (s.flags >> 27) & 1; cpu.ge = (s.flags >> 16) & 15;
        cpu.fpscr = s.fpscr;
        memcpy(cpu.d, s.d, sizeof s.d);
        cpu.excl_addr = ~0u;
        g_seed = s.seed;
        g_ndirty = 0; g_overflow = 0; g_status = 0;
        if (!f) g_status = 3;
        else if (!setjmp(g_jb)) f(&cpu);
        SampleOut o;
        o.status = g_status | (g_overflow ? 0x100 : 0) | (g_unrec ? 0x200 : 0);
        memcpy(o.r, cpu.r, sizeof o.r);
        o.flags = (uint32_t)cpu.n << 31 | (uint32_t)cpu.z << 30 | (uint32_t)cpu.cf << 29 | (uint32_t)cpu.v << 28 |
                  (uint32_t)cpu.q << 27 | (uint32_t)(cpu.ge & 15) << 16;
        o.fpscr = cpu.fpscr;
        memcpy(o.d, cpu.d, sizeof o.d);
        // changed bytes of the dirty pages, then put the pages back
        static uint32_t ch_addr[1 << 20];
        static uint8_t ch_val[1 << 20];
        uint32_t nch = 0;
        for (int i = 0; i < g_ndirty; i++) {
            uint32_t page = g_dirty[i];
            page_original(page, orig);
            const uint8_t *p = rt_mem + page;
            for (uint32_t k = 0; k < 4096; k++)
                if (p[k] != orig[k] && nch < (1u << 20)) { ch_addr[nch] = page + k; ch_val[nch++] = p[k]; }
        }
        o.nchanges = nch;
        fwrite(&o, sizeof o, 1, out);
        for (uint32_t i = 0; i < nch; i++) { fwrite(&ch_addr[i], 4, 1, out); fwrite(&ch_val[i], 1, 1, out); }
        fflush(out);
        // reset: module pages back to their image (read-only again), other pages dropped
        for (int i = 0; i < g_ndirty; i++) {
            uint32_t page = g_dirty[i];
            Img *m = img_of(page);
            DWORD old;
            if (m) {
                memcpy(rt_mem + page, m->pristine + (page - m->base), 4096);
                VirtualProtect(rt_mem + page, 0x1000, PAGE_READONLY, &old);
            }
        }
        // recorded pages over the images back to the images
        for (uint32_t i = 0; i < g_nrec; i++)
            if (overlaid[i]) {
                Img *m = img_of(g_rec_page[i]);
                DWORD old;
                VirtualProtect(rt_mem + g_rec_page[i], 0x1000, PAGE_READWRITE, &old);
                memcpy(rt_mem + g_rec_page[i], m->pristine + (g_rec_page[i] - m->base), 4096);
                VirtualProtect(rt_mem + g_rec_page[i], 0x1000, PAGE_READONLY, &old);
            }
        g_nrec = 0;
        // drop every non-module page touched (read or written)
        for (int i = 0; i < g_nlazy; i++) VirtualFree(rt_mem + g_lazy[i], 0x1000, MEM_DECOMMIT);
        g_nlazy = 0;
    }
    fclose(out);
    return 0;
}
