// Copyright (c) 2026 Koppile contributors (MIT).
// Loads the player's exefs into guest memory at the addresses the code was generated for (engine/tools/layout.py,
// recorded in each GameModule): NSO segments (LZ4), .bss, and the memory map the game's rtld reads with QueryMemory
// (text R-X Code, rodata R-- CodeData... as the console reports them). rtld itself relocates and links the modules
// when it runs, exactly as on the console. Reads happen once at startup, before the game runs.
#include <stdlib.h>
#include <string.h>
#include "kernel.h"

ProcessInfo g_proc;

static int lz4_block(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    size_t i = 0, o = 0;
    while (i < n) {
        uint8_t tok = src[i++];
        size_t lit = tok >> 4;
        if (lit == 15) { uint8_t b; do { if (i >= n) return -1; b = src[i++]; lit += b; } while (b == 255); }
        if (i + lit > n || o + lit > cap) return -1;
        memcpy(dst + o, src + i, lit);
        i += lit; o += lit;
        if (i >= n) break;
        if (i + 2 > n) return -1;
        size_t off = src[i] | (size_t)src[i + 1] << 8;
        i += 2;
        size_t ml = tok & 15;
        if (ml == 15) { uint8_t b; do { if (i >= n) return -1; b = src[i++]; ml += b; } while (b == 255); }
        ml += 4;
        if (!off || off > o || o + ml > cap) return -1;
        for (size_t k = 0; k < ml; k++) dst[o + k] = dst[o - off + k];   // (overlapping copies repeat the pattern)
        o += ml;
    }
    return (int)(o == cap ? 0 : -1);
}

static uint8_t *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    *size = (size_t)n;
    return b;
}

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

static int load_nso(const GameModule *m, const char *exefs) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", exefs, m->name);
    size_t n;
    uint8_t *raw = read_file(path, &n);
    if (!raw || n < 0x100 || memcmp(raw, "NSO0", 4)) { LOG("[loader] %s: missing or not an NSO\n", path); return -1; }
    char id[65];
    for (int i = 0; i < 32; i++) snprintf(id + 2 * i, 3, "%02x", raw[0x40 + i]);
    if (strcmp(id, m->build_id)) {
        LOG("[loader] %s: module ID %.16s..., the game code was generated from %.16s...\n", m->name, id, m->build_id);
        free(raw);
        return -1;
    }
    uint32_t flags = rd32(raw + 0xC);
    uint32_t seg_off[3], seg_mem[3], seg_size[3], seg_file[3];
    for (int s = 0; s < 3; s++) {
        seg_off[s] = rd32(raw + 0x10 + s * 0x10);
        seg_mem[s] = rd32(raw + 0x14 + s * 0x10);
        seg_size[s] = rd32(raw + 0x18 + s * 0x10);
        seg_file[s] = rd32(raw + 0x60 + s * 4);
    }
    uint32_t bss = rd32(raw + 0x3C);
    uint32_t end = (seg_mem[2] + seg_size[2] + bss + 0xFFF) & ~0xFFFu;
    if (end > m->size) { LOG("[loader] %s: image %#x larger than the generated %#x\n", m->name, end, m->size); return -1; }
    // map: text R-X Code, rodata R-- CodeData... the console uses Code for text and rodata, CodeData for data+bss
    uint32_t ro = seg_mem[1] & ~0xFFFu, da = seg_mem[2] & ~0xFFFu;
    if (kmem_map(m->base, ro, MS_CODE, PERM_RX) || kmem_map(m->base + ro, da - ro, MS_CODE, PERM_R) ||
        kmem_map(m->base + da, m->size - da, MS_CODEDATA, PERM_RW)) {
        LOG("[loader] %s: can't map %08x+%x\n", m->name, m->base, m->size);
        return -1;
    }
    for (int s = 0; s < 3; s++) {
        uint8_t *dst = rt_mem + m->base + seg_mem[s];
        if ((size_t)seg_off[s] + seg_file[s] > n) { free(raw); return -1; }
        if (flags & (1u << s)) {
            if (lz4_block(raw + seg_off[s], seg_file[s], dst, seg_size[s])) {
                LOG("[loader] %s: segment %d doesn't decompress\n", m->name, s);
                free(raw);
                return -1;
            }
        } else {
            memcpy(dst, raw + seg_off[s], seg_size[s]);
        }
    }
    LOG("[loader] %-8s %08x-%08x (text %08x-%08x) %s\n", m->name, m->base, m->base + m->size, m->text_lo, m->text_hi,
        m->build_id);
    free(raw);
    return 0;
}

// A function's address by its name in a module's dynamic symbol table (MOD0 -> _DYNAMIC -> DT_SYMTAB / DT_STRTAB,
// the count from DT_HASH). Reads the loaded image, so it works before or after rtld's relocation (the dynamic section's
// pointers and symbol values are module offsets either way). 0 if not found.
uint32_t loader_find_symbol(const char *module, const char *name) {
    for (int i = 0; i < koppile_module_count; i++) {
        const GameModule *m = koppile_modules[i];
        if (strcmp(m->name, module)) continue;
        uint32_t base = m->base, mod0 = base + rd32(rt_mem + base + 4);
        if (memcmp(rt_mem + mod0, "MOD0", 4)) return 0;
        uint32_t dyn = mod0 + rd32(rt_mem + mod0 + 4), symtab = 0, strtab = 0, hash = 0;
        for (uint32_t d = dyn;; d += 8) {
            uint32_t tag = rd32(rt_mem + d), val = rd32(rt_mem + d + 4);
            if (tag == 0) break;
            if (tag == 6) symtab = val;                  // DT_SYMTAB
            else if (tag == 5) strtab = val;             // DT_STRTAB
            else if (tag == 4) hash = val;               // DT_HASH
        }
        if (!symtab || !strtab || !hash) return 0;
        uint32_t nsym = rd32(rt_mem + base + hash + 4);  // nchain = the symbol count
        for (uint32_t k = 1; k < nsym; k++) {
            const uint8_t *s = rt_mem + base + symtab + k * 16;
            uint32_t value = rd32(s + 4);
            if (value && !strcmp((const char *)rt_mem + base + strtab + rd32(s), name)) return base + value;
        }
        return 0;
    }
    return 0;
}

int loader_load(const char *exefs) {
    if (koppile_module_count == 0) { LOG("[loader] no game code linked\n"); return -1; }
    for (int i = 0; i < koppile_module_count; i++)
        if (load_nso(koppile_modules[i], exefs)) return -1;
    // main.npdm: main thread priority (0x0E), core (0x0F), stack size (0x1C); title ID from the ACI0 section
    char path[1024];
    snprintf(path, sizeof path, "%s/main.npdm", exefs);
    size_t n;
    uint8_t *npdm = read_file(path, &n);
    g_proc.main_prio = 44; g_proc.main_core = 0; g_proc.main_stack = 0x100000;
    if (npdm && n >= 0x80 && !memcmp(npdm, "META", 4)) {
        g_proc.main_prio = npdm[0x0E];
        g_proc.main_core = npdm[0x0F];
        g_proc.main_stack = rd32(npdm + 0x1C);
        uint32_t aci = rd32(npdm + 0x70);
        if (aci + 0x18 <= n && !memcmp(npdm + aci, "ACI0", 4)) memcpy(&g_proc.title_id, npdm + aci + 0x10, 8);
    }
    free(npdm);
    LOG("[loader] main thread: priority %u core %u stack %#x, title %016llx\n", g_proc.main_prio, g_proc.main_core,
        g_proc.main_stack, (unsigned long long)g_proc.title_id);
    return 0;
}
