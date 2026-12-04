// Copyright (c) 2026 Koppile contributors (MIT).
// The guest's 4 GiB address space: one reservation (plus a guard so an access just past 4 GiB faults cleanly).
// Pages are committed as the loader and the kernel map them.
#include <windows.h>
#include "rt.h"

uint8_t *rt_mem;

int mem_init(void) {
    if (rt_mem) return 0;
    rt_mem = VirtualAlloc(NULL, GUEST_SPACE + 0x10000, MEM_RESERVE, PAGE_NOACCESS);
    if (!rt_mem) return -1;
    return 0;
}

int mem_commit(uint32_t addr, uint32_t size, int prot) {
    DWORD p = (prot & 2) ? PAGE_READWRITE : (prot & 1) ? PAGE_READONLY : PAGE_NOACCESS;
    uint64_t lo = addr & ~0xFFFull, hi = ((uint64_t)addr + size + 0xFFF) & ~0xFFFull;
    if (!VirtualAlloc(rt_mem + lo, (SIZE_T)(hi - lo), MEM_COMMIT, p)) return -1;
    return 0;
}
