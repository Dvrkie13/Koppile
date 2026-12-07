// Copyright (c) 2026 Koppile contributors (MIT).
// Function-entry recorder for the whole-function test (engine/tests/fntest.py --recorded): while the game runs, saves
// real start states of chosen functions, so the test can replay them in Unicorn and as recompiled C.
//
//   KOPPILE_RECORD=<dir>   dir/fns.txt lists the functions, one per line: "fn [global ...]" (hex guest addresses;
//                          the globals are the module data the function and its callees reach, from fntest.py)
//   KOPPILE_RECORD_N=<n>   samples per function (16)
//
// A sample is the registers (r0-r14, flags, FPSCR, TPIDRURO, D0-D31) plus whole 4 KB pages of memory: around the
// stack pointer, around each register that points to readable memory, the pages those objects point to (one level),
// the TLS block and the listed globals and what they point to. Writes dir/rec.bin (samples) and dir/pages.bin (each
// distinct page once). A debugging aid: the files are made from the game's memory, so they stay in build/.
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include "kernel.h"
#include "rt.h"

#define NSLOT 1024                 // function table (open addressing), more than the 200 the test picks
#define MAXG 32                    // globals per function
#define MAXPAGES 96                // pages per sample
typedef struct {
    uint32_t fn;
    volatile LONG calls, taken;
    int ng;
    uint32_t g[MAXG];
} RecFn;
static RecFn g_tab[NSLOT];
static int g_n;
static LONG g_max = 16;
static CRITICAL_SECTION g_cs;
static FILE *g_rec, *g_pages;
static uint32_t g_next_id;
static volatile LONG g_total;

// distinct pages: (address, content hash) -> id
#define NHASH (1 << 20)
static struct { uint64_t key; uint32_t id; } *g_seen;

static RecFn *find(uint32_t fn) {
    for (uint32_t i = (fn >> 2) * 2654435761u % NSLOT, k = 0; k < NSLOT; i = (i + 1) % NSLOT, k++) {
        if (g_tab[i].fn == fn) return &g_tab[i];
        if (!g_tab[i].fn) return NULL;
    }
    return NULL;
}

static int readable(uint32_t a) {
    MemRegion r;
    kmem_query(a & ~0xFFFu, &r);
    if (r.state == MS_FREE || r.state == MS_INACCESSIBLE || r.state == MS_IO) return 0;
    return (r.perm & 1) != 0;
}

static uint64_t page_hash(uint32_t page) {
    const uint64_t *p = (const uint64_t *)(rt_mem + page);
    uint64_t h = 0x9E3779B97F4A7C15ull ^ page;
    for (int i = 0; i < 512; i++) { h ^= p[i]; h *= 0x100000001B3ull; h ^= h >> 29; }
    return h ? h : 1;
}

// id of the page's current content, writing it to pages.bin the first time
static uint32_t page_id(uint32_t page) {
    uint64_t key = page_hash(page);
    for (uint32_t i = (uint32_t)(key % NHASH);; i = (i + 1) % NHASH) {
        if (!g_seen[i].key) {
            uint32_t id = g_next_id++;
            fwrite(rt_mem + page, 1, 4096, g_pages);
            g_seen[i].key = key;
            g_seen[i].id = id;
            return id;
        }
        if (g_seen[i].key == key) return g_seen[i].id;
    }
}

typedef struct { uint32_t pages[MAXPAGES]; int n; } PageSet;
static void add(PageSet *s, uint32_t a) {
    uint32_t p = a & ~0xFFFu;
    if (p < 0x1000) return;
    for (int i = 0; i < s->n; i++) if (s->pages[i] == p) return;
    if (s->n < MAXPAGES && readable(p)) s->pages[s->n++] = p;
}
static uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, rt_mem + a, 4); return v; }
// an object at p: its page, the next one when the object may cross into it, and the pages its first words point to
static void add_object(PageSet *s, uint32_t p, int deep) {
    if (p < 0x1000 || !readable(p)) return;
    add(s, p);
    if ((p & 0xFFF) > 0x800) add(s, p + 0x800);
    if (!deep) return;
    // the objects its first words point to (deep 2: and theirs)
    for (uint32_t k = 0; k < (deep > 1 ? 0x100u : 0x40u); k += 4) {
        uint32_t a = p + k;
        if ((a & ~0xFFFu) != (p & ~0xFFFu) && !readable(a)) break;
        uint32_t q = rd32(a);
        if (q >= 0x1000 && (q & 3) == 0 && readable(q)) add_object(s, q, deep - 1);
    }
}

static void record(Cpu *c, RecFn *f) {
    PageSet s = {.n = 0};
    uint32_t sp = c->r[13];
    for (int k = -2; k <= 1; k++) add(&s, sp + k * 0x1000);          // the stack: the frame below, the caller's above
    if (c->tpidruro) add_object(&s, c->tpidruro, 0);
    for (int i = 0; i < f->ng; i++) add(&s, f->g[i]);                 // the globals first: few pages, often read
    for (int i = 0; i < 4; i++) add_object(&s, c->r[i], 1);           // the arguments, one level
    for (int i = 0; i < f->ng; i++) {                                 // what the globals point to
        uint32_t g = f->g[i];
        if (!readable(g)) continue;
        uint32_t q = rd32(g);
        if (q >= 0x1000 && (q & 3) == 0 && readable(q)) add_object(&s, q, 1);
    }
    add_object(&s, c->r[0], 2);                                       // this: a second level
    for (int i = 4; i < 13; i++) add_object(&s, c->r[i], 1);
    add_object(&s, c->r[14], 0);
    uint32_t hdr[15 + 4];
    memcpy(hdr, c->r, 15 * 4);
    hdr[15] = (uint32_t)c->n << 31 | (uint32_t)c->z << 30 | (uint32_t)c->cf << 29 | (uint32_t)c->v << 28 |
              (uint32_t)c->q << 27 | (uint32_t)(c->ge & 15) << 16;
    hdr[16] = c->fpscr;
    hdr[17] = c->tpidruro;
    hdr[18] = (uint32_t)s.n;
    EnterCriticalSection(&g_cs);
    fwrite(&f->fn, 4, 1, g_rec);
    fwrite(hdr, 4, 18, g_rec);
    fwrite(c->d, 8, 32, g_rec);
    fwrite(&hdr[18], 4, 1, g_rec);
    for (int i = 0; i < s.n; i++) {
        uint32_t e[2] = {s.pages[i], page_id(s.pages[i])};
        fwrite(e, 4, 2, g_rec);
    }
    fflush(g_pages);
    fflush(g_rec);
    LeaveCriticalSection(&g_cs);
    LONG t = InterlockedIncrement(&g_total);
    if (t % 200 == 0) LOG("[fnrec] %ld samples, %u distinct pages\n", t, g_next_id);
}

static void rec_hit(Cpu *c, uint32_t at) {
    RecFn *f = find(at);
    if (!f || f->taken >= g_max) return;
    LONG n = InterlockedIncrement(&f->calls);
    // spread over the run: calls 1, 2, 4 ... 64, then every 4096th
    if (n <= 64 ? (n & (n - 1)) != 0 : (n & 4095) != 0) return;
    if (InterlockedIncrement(&f->taken) > g_max) return;
    record(c, f);
}

extern void (*volatile g_fnprof_cb)(Cpu *c, uint32_t addr);

int fnrec_init(void) {
    const char *dir = getenv("KOPPILE_RECORD");
    if (!dir || !*dir) return 0;
    const char *m = getenv("KOPPILE_RECORD_N");
    if (m) g_max = atol(m);
    char p[1024];
    snprintf(p, sizeof p, "%s\\fns.txt", dir);
    FILE *f = fopen(p, "r");
    if (!f) { LOG("[fnrec] no %s\n", p); return 0; }
    char line[2048];
    while (fgets(line, sizeof line, f) && g_n < NSLOT / 2) {
        char *e = line;
        uint32_t fn = (uint32_t)strtoul(e, &e, 16);
        if (!fn) continue;
        uint32_t i = (fn >> 2) * 2654435761u % NSLOT;
        while (g_tab[i].fn && g_tab[i].fn != fn) i = (i + 1) % NSLOT;
        RecFn *r = &g_tab[i];
        if (!r->fn) g_n++;
        r->fn = fn;
        while (r->ng < MAXG) {
            char *e2;
            uint32_t g = (uint32_t)strtoul(e, &e2, 16);
            if (e2 == e) break;
            r->g[r->ng++] = g;
            e = e2;
        }
    }
    fclose(f);
    g_seen = calloc(NHASH, sizeof *g_seen);
    snprintf(p, sizeof p, "%s\\rec.bin", dir);
    g_rec = fopen(p, "wb");
    snprintf(p, sizeof p, "%s\\pages.bin", dir);
    g_pages = fopen(p, "wb");
    if (!g_rec || !g_pages || !g_seen) { LOG("[fnrec] can't write into %s\n", dir); return 0; }
    InitializeCriticalSection(&g_cs);
    LOG("[fnrec] recording %d functions, up to %ld samples each, into %s\n", g_n, g_max, dir);
    g_fnprof_cb = rec_hit;
    g_fnprof = 1;
    return 1;
}
