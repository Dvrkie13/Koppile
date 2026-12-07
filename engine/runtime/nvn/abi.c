// Copyright (c) 2026 Koppile contributors (MIT).
// NVN procedures on the 32-bit guest: argument decoding (AAPCS-VFP, see nvn.h), calls back into the game, and the
// procedure table (every NVN(...) in objects.c and cmdbuf.c lands in the "nvnp" section, between the two markers
// below: the linker sorts the "$" groups by name).
#include "nvn.h"

void nvn_decode(Cpu *c, const char *sig, NvnArgs *a) {
    int ncrn = 0, nx = 0, nf = 0, vfp_stack = 0;
    uint32_t nsaa = c->r[13], sfree = 0xFFFF;               // the next stacked argument; s0-s15 still free
    for (const char *p = sig; *p; p++) {
        switch (*p) {
        case 'i':
            if (ncrn < 4) a->x[nx++] = c->r[ncrn++];
            else { uint32_t v; memcpy(&v, rt_mem + nsaa, 4); nsaa += 4; a->x[nx++] = v; }
            break;
        case 'L':
            if (ncrn & 1) ncrn++;                              // an even register pair
            if (ncrn <= 2) { a->x[nx++] = c->r[ncrn] | (uint64_t)c->r[ncrn + 1] << 32; ncrn += 2; }
            else {
                ncrn = 4;
                nsaa = (nsaa + 7) & ~7u;
                uint64_t v;
                memcpy(&v, rt_mem + nsaa, 8);
                nsaa += 8;
                a->x[nx++] = v;
            }
            break;
        case 'f':
            if (!vfp_stack && sfree) {
                int k = __builtin_ctz(sfree);                   // the lowest free s register (back-filling)
                sfree &= ~(1u << k);
                a->f[nf++] = *(const float *)&c->s[k];
            } else {
                vfp_stack = 1;
                memcpy(&a->f[nf++], rt_mem + nsaa, 4);
                nsaa += 4;
            }
            break;
        }
        if (nx >= 16 || nf >= 8) break;
    }
}

uint32_t nvn_guest_call(Cpu *c, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    uint32_t saved[16];
    uint64_t sd[8];
    memcpy(saved, c->r, sizeof saved);
    memcpy(sd, c->d, sizeof sd);                               // (d0-d7: s0-s15, which the callee may change)
    c->r[0] = a0; c->r[1] = a1; c->r[2] = a2; c->r[3] = a3;
    c->r[14] = 0;
    c->pc = fn;
    rt_dispatch(c);
    uint32_t ret = c->r[0];
    memcpy(c->r, saved, sizeof saved);
    memcpy(c->d, sd, sizeof sd);
    return ret;
}

__attribute__((used, section("nvnp$a"))) static const NvnProc g_first = {0};
__attribute__((used, section("nvnp$z"))) static const NvnProc g_last = {0};
extern int nvn_objects_linked, nvn_cmdbuf_linked;              // (so the linker keeps those files)

const NvnProc *nvn_find_proc(const char *name) {
    static volatile int keep;
    keep = nvn_objects_linked + nvn_cmdbuf_linked;
    for (const NvnProc *p = &g_first + 1; p < &g_last; p++)
        if (p->name && !strcmp(p->name, name)) return p;
    return NULL;
}
