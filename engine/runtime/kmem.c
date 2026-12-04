// Copyright (c) 2026 Koppile contributors (MIT).
// The guest's memory map: which ranges are mapped, with which state and permission (what QueryMemory reports), backed
// by commits in the 4 GiB host reservation. Permissions are bookkeeping only: host pages are always read/write.
#include <stdlib.h>
#include <windows.h>
#include "kernel.h"

#define MAXREG 8192
static MemRegion g_reg[MAXREG];        // mapped regions, sorted, not overlapping
static int g_n;
static SRWLOCK g_lock = SRWLOCK_INIT;

static int find_idx(uint32_t addr) {   // first region with end > addr
    int lo = 0, hi = g_n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((uint64_t)g_reg[mid].addr + g_reg[mid].size <= addr) lo = mid + 1; else hi = mid;
    }
    return lo;
}

// split so that no region crosses addr
static void split_at(uint32_t addr) {
    int i = find_idx(addr);
    if (i >= g_n || g_reg[i].addr >= addr) return;
    if (g_n >= MAXREG) FATAL("[kmem] too many regions\n");
    memmove(&g_reg[i + 1], &g_reg[i], (size_t)(g_n - i) * sizeof g_reg[0]);
    g_n++;
    uint32_t cut = addr - g_reg[i].addr;
    g_reg[i + 1].addr = addr;
    g_reg[i + 1].size = g_reg[i].size - cut;
    g_reg[i].size = cut;
}

static void remove_range(uint32_t addr, uint32_t size) {
    split_at(addr);
    if ((uint64_t)addr + size < 0x100000000ull) split_at(addr + size);
    int i = find_idx(addr), j = i;
    while (j < g_n && (uint64_t)g_reg[j].addr < (uint64_t)addr + size) j++;
    memmove(&g_reg[i], &g_reg[j], (size_t)(g_n - j) * sizeof g_reg[0]);
    g_n -= j - i;
}

static void merge_around(int i) {
    for (int k = (i > 0 ? i - 1 : 0); k + 1 < g_n && k <= i + 1;) {
        MemRegion *a = &g_reg[k], *b = &g_reg[k + 1];
        if ((uint64_t)a->addr + a->size == b->addr && a->state == b->state && a->perm == b->perm && a->attr == b->attr) {
            a->size += b->size;
            memmove(&g_reg[k + 1], &g_reg[k + 2], (size_t)(g_n - k - 2) * sizeof g_reg[0]);
            g_n--;
        } else {
            k++;
        }
    }
}

int kmem_map(uint32_t addr, uint32_t size, uint32_t state, uint32_t perm) {
    if (!size || (addr & 0xFFF) || (size & 0xFFF)) return -1;
    if (mem_commit(addr, size, 3)) return -1;
    AcquireSRWLockExclusive(&g_lock);
    remove_range(addr, size);
    int i = find_idx(addr);
    if (g_n >= MAXREG) FATAL("[kmem] too many regions\n");
    memmove(&g_reg[i + 1], &g_reg[i], (size_t)(g_n - i) * sizeof g_reg[0]);
    g_n++;
    g_reg[i] = (MemRegion){addr, size, state, perm, 0};
    merge_around(i);
    ReleaseSRWLockExclusive(&g_lock);
    return 0;
}

int kmem_unmap(uint32_t addr, uint32_t size) {
    if (!size || (addr & 0xFFF) || (size & 0xFFF)) return -1;
    AcquireSRWLockExclusive(&g_lock);
    remove_range(addr, size);
    ReleaseSRWLockExclusive(&g_lock);
    VirtualFree(rt_mem + addr, size, MEM_DECOMMIT);
    return 0;
}

static int change(uint32_t addr, uint32_t size, int what, uint32_t mask, uint32_t val) {
    AcquireSRWLockExclusive(&g_lock);
    split_at(addr);
    if ((uint64_t)addr + size < 0x100000000ull) split_at(addr + size);
    int i = find_idx(addr), first = i, ok = 0;
    for (; i < g_n && (uint64_t)g_reg[i].addr < (uint64_t)addr + size; i++) {
        if (what == 0) g_reg[i].perm = val;
        else g_reg[i].attr = (g_reg[i].attr & ~mask) | (val & mask);
        ok = 1;
    }
    merge_around(first);
    if (i > first) merge_around(i - 1 < g_n ? i - 1 : g_n - 1);
    ReleaseSRWLockExclusive(&g_lock);
    return ok ? 0 : -1;
}
int kmem_protect(uint32_t addr, uint32_t size, uint32_t perm) { return change(addr, size, 0, 0, perm); }
int kmem_set_attr(uint32_t addr, uint32_t size, uint32_t mask, uint32_t attr) { return change(addr, size, 1, mask, attr); }

void kmem_query(uint32_t addr, MemRegion *out) {
    AcquireSRWLockShared(&g_lock);
    if (addr < AS_BASE) {
        *out = (MemRegion){0, AS_BASE, MS_INACCESSIBLE, 0, 0};
    } else if (addr >= AS_END) {
        *out = (MemRegion){AS_END, (uint32_t)(0x100000000ull - AS_END), MS_INACCESSIBLE, 0, 0};
    } else {
        int i = find_idx(addr);
        if (i < g_n && g_reg[i].addr <= addr) {
            *out = g_reg[i];
        } else {
            uint32_t lo = i > 0 ? g_reg[i - 1].addr + g_reg[i - 1].size : AS_BASE;
            uint32_t hi = i < g_n ? g_reg[i].addr : AS_END;
            if (lo < AS_BASE) lo = AS_BASE;
            if (hi > AS_END) hi = AS_END;
            *out = (MemRegion){lo, hi - lo, MS_FREE, 0, 0};
        }
    }
    ReleaseSRWLockShared(&g_lock);
}

uint32_t kmem_find_free(uint32_t lo, uint32_t hi, uint32_t size) {
    uint32_t a = lo;
    while ((uint64_t)a + size <= hi) {
        MemRegion r;
        kmem_query(a, &r);
        if (r.state == MS_FREE && (uint64_t)r.addr + r.size >= (uint64_t)a + size) return a;
        if (r.size == 0) break;
        a = r.addr + r.size;
        a = (a + 0xFFF) & ~0xFFFu;
    }
    return 0;
}

void kmem_dump(void) {
    AcquireSRWLockShared(&g_lock);
    for (int i = 0; i < g_n; i++)
        LOG("[kmem] %08x-%08x state %02x perm %x attr %x\n", g_reg[i].addr, g_reg[i].addr + g_reg[i].size,
            g_reg[i].state, g_reg[i].perm, g_reg[i].attr);
    ReleaseSRWLockShared(&g_lock);
}
