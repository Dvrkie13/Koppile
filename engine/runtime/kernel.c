// Copyright (c) 2026 Koppile contributors (MIT).
// Kernel objects, guest threads, synchronisation and the SVC table for the 32-bit game.
//
// Guest threads are host threads, each with its own Cpu. Everything the kernel shares (handles, objects, waiters)
// is guarded by one lock; every state change wakes all waiters, which re-check their condition. Simple, and fast
// enough: the game waits on the kernel rarely compared with how much it computes.
// The 32-bit SVC register layout (which registers carry which argument) is in docs/research.md.
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <psapi.h>
#include "kernel.h"

struct KObj {
    int type;
    int refs;
    GThread *thread;               // OBJ_THREAD
    struct KObj *event;            // OBJ_EVENT_R / OBJ_EVENT_W: the shared event state lives in the readable one
    volatile int signaled;         // events; threads: exited
    void *session;                 // OBJ_SESSION: ipc.c's service object
    uint32_t addr, size, perm;     // OBJ_SHMEM / OBJ_TMEM
    void (*on_map)(uint32_t addr); // OBJ_SHMEM: the service fills the block when the game maps it
};

struct GThread {
    Cpu cpu;                       // first: aligned
    uint32_t handle, entry, arg, stack_top, tls;
    int prio, core;
    uint64_t id;
    HANDLE host;
    volatile int started, exited;
    // waits
    uint32_t wait_addr;            // mutex / condvar / address the thread waits on (0 = none)
    int wait_kind;                 // 1 mutex, 2 condvar, 3 address
    volatile int woken;
    volatile int cancel;
    volatile uint32_t svc, svc_pc;   // the SVC the thread is in (0 = none) and where it was called (KOPPILE_THREAD_DUMP)
};

static CRITICAL_SECTION g_k;
static CONDITION_VARIABLE g_kcv;
#define KLOCK() EnterCriticalSection(&g_k)
#define KUNLOCK() LeaveCriticalSection(&g_k)
#define KWAKE() WakeAllConditionVariable(&g_kcv)

// ---------------------------------------------------------------- handles
#define MAXH 4096
static KObj *g_h[MAXH];
static __thread GThread *t_self;
static GThread *g_threads[1024];
static int g_nthreads;
static uint64_t g_next_tid = 0x100;

uint32_t handle_new(KObj *o) {
    for (int i = 1; i < MAXH; i++)
        if (!g_h[i]) { g_h[i] = o; o->refs++; return 0x8000u | (uint32_t)i; }
    FATAL("[kernel] out of handles\n");
    return 0;
}
static int hidx(uint32_t h) { int i = (int)(h & 0x7FFF); return (h & 0xFFFF8000u) == 0x8000u && i > 0 && i < MAXH ? i : 0; }
KObj *handle_get(uint32_t h, int type) {
    if (h == H_CUR_THREAD && type == OBJ_THREAD) {
        static __thread KObj self;
        self.type = OBJ_THREAD; self.thread = t_self;
        return &self;
    }
    int i = hidx(h);
    if (!i || !g_h[i]) return NULL;
    if (type && g_h[i]->type != type) return NULL;
    return g_h[i];
}
int handle_close(uint32_t h) {
    int i = hidx(h);
    if (!i || !g_h[i]) return -1;
    g_h[i]->refs--;
    g_h[i] = NULL;
    return 0;
}

GThread *thread_current(void) { return t_self; }
void kernel_lock(void) { KLOCK(); }
void kernel_unlock(void) { KUNLOCK(); }
KObj *kobj_session(void *session) {
    KObj *o = calloc(1, sizeof *o);
    o->type = OBJ_SESSION;
    o->session = session;
    return o;
}
void *kobj_session_state(KObj *o) { return o->session; }
uint32_t kobj_handle(KObj *o) { KLOCK(); uint32_t h = handle_new(o); KUNLOCK(); return h; }
uint32_t thread_handle(GThread *t) { return t->handle; }

// ---------------------------------------------------------------- guest memory helpers
static inline uint32_t g32(uint32_t a) { uint32_t v; memcpy(&v, rt_mem + a, 4); return v; }
static inline void s32(uint32_t a, uint32_t v) { memcpy(rt_mem + a, &v, 4); }
static inline void s64(uint32_t a, uint64_t v) { memcpy(rt_mem + a, &v, 8); }

// ---------------------------------------------------------------- threads
static uint32_t g_tls_page, g_tls_used = 8;   // TLS: 0x200 bytes per thread, 8 per page in the kernel region
static uint32_t tls_alloc(void) {
    if (g_tls_used == 8) {
        uint32_t a = kmem_find_free(KERNEL_BASE, KERNEL_BASE + KERNEL_SIZE, 0x1000);
        if (!a || kmem_map(a, 0x1000, MS_THREADLOCAL, PERM_RW)) FATAL("[kernel] no TLS memory\n");
        g_tls_page = a;
        g_tls_used = 0;
    }
    return g_tls_page + 0x200 * g_tls_used++;
}

static DWORD WINAPI thread_main(void *p) {
    GThread *t = p;
    t_self = t;
    Cpu *c = &t->cpu;
    c->pc = t->entry;
    c->r[14] = 0;                  // returning from the entry function is the same as ExitThread
    rt_dispatch(c);
    KLOCK();
    t->exited = 1;
    KWAKE();
    KUNLOCK();
    return 0;
}

static GThread *thread_new(uint32_t entry, uint32_t arg, uint32_t stack_top, int prio, int core) {
    GThread *t = _aligned_malloc(sizeof(GThread), 64);
    memset(t, 0, sizeof *t);
    t->entry = entry; t->arg = arg; t->stack_top = stack_top; t->prio = prio; t->core = core;
    t->tls = tls_alloc();
    memset(rt_mem + t->tls, 0, 0x200);
    t->cpu.r[0] = arg;
    t->cpu.r[13] = stack_top;
    t->cpu.tpidruro = t->tls;
    t->cpu.excl_addr = ~0u;
    t->cpu.thread = t;
    KObj *o = calloc(1, sizeof *o);
    o->type = OBJ_THREAD;
    o->thread = t;
    KLOCK();
    t->id = g_next_tid++;
    t->handle = handle_new(o);
    if (g_nthreads < 1024) g_threads[g_nthreads++] = t;
    KUNLOCK();
    return t;
}

static void thread_start(GThread *t) {
    if (t->started) return;
    t->started = 1;
    t->host = CreateThread(NULL, 16 << 20, thread_main, t, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
}

// wait until pred() under the kernel lock, or the timeout (ns; <0 = forever). 0 = ok, 1 = timeout, 2 = cancelled.
static int kwait_until(int (*pred)(void *), void *arg, int64_t timeout_ns) {
    ULONGLONG deadline = timeout_ns < 0 ? 0 : GetTickCount64() + (ULONGLONG)((timeout_ns + 999999) / 1000000);
    while (!pred(arg)) {
        if (t_self && t_self->cancel) { t_self->cancel = 0; return 2; }
        if (timeout_ns == 0) return 1;
        DWORD ms = INFINITE;
        if (timeout_ns > 0) {
            ULONGLONG now = GetTickCount64();
            if (now >= deadline) return pred(arg) ? 0 : 1;
            ms = (DWORD)(deadline - now);
        }
        SleepConditionVariableCS(&g_kcv, &g_k, ms);
    }
    return 0;
}

// ---------------------------------------------------------------- mutexes, condition variables, address waits
#define HAS_WAITERS 0x40000000u
static int woken_pred(void *p) { return ((GThread *)p)->woken; }

static GThread *pick_waiter(uint32_t addr, int kind, int *more) {
    GThread *best = NULL;
    int n = 0;
    for (int i = 0; i < g_nthreads; i++) {
        GThread *t = g_threads[i];
        if (t->wait_kind == kind && t->wait_addr == addr && !t->woken) {
            n++;
            if (!best || t->prio < best->prio) best = t;
        }
    }
    if (more) *more = n > 1;
    return best;
}

// hand the mutex at addr to its next waiter, or free it (kernel lock held)
static void mutex_release(uint32_t addr) {
    int more;
    GThread *w = pick_waiter(addr, 1, &more);
    if (w) {
        __atomic_store_n((uint32_t *)(rt_mem + addr), w->handle | (more ? HAS_WAITERS : 0), __ATOMIC_SEQ_CST);
        w->wait_kind = 0;
        w->woken = 1;
    } else {
        __atomic_store_n((uint32_t *)(rt_mem + addr), 0, __ATOMIC_SEQ_CST);
    }
    KWAKE();
}

static uint32_t svc_arbitrate_lock(uint32_t owner, uint32_t addr, uint32_t self_h) {
    (void)owner;
    if (addr & 3) return RES_INVALID_ADDRESS;
    GThread *t = t_self;
    KLOCK();
    uint32_t v = __atomic_load_n((uint32_t *)(rt_mem + addr), __ATOMIC_SEQ_CST);
    if (v != (owner | HAS_WAITERS)) { KUNLOCK(); return RES_OK; }   // changed meanwhile: the caller tries again
    t->wait_addr = addr; t->wait_kind = 1; t->woken = 0;
    kwait_until(woken_pred, t, -1);
    t->wait_kind = 0;
    KUNLOCK();
    (void)self_h;
    return RES_OK;
}

static uint32_t svc_arbitrate_unlock(uint32_t addr) {
    if (addr & 3) return RES_INVALID_ADDRESS;
    KLOCK();
    mutex_release(addr);
    KUNLOCK();
    return RES_OK;
}

static uint32_t svc_wait_cv(uint32_t mutex, uint32_t cv, uint32_t self_h, int64_t timeout) {
    GThread *t = t_self;
    (void)self_h;
    KLOCK();
    mutex_release(mutex);
    __atomic_store_n((uint32_t *)(rt_mem + cv), 1, __ATOMIC_SEQ_CST);
    t->wait_addr = cv; t->wait_kind = 2; t->woken = 0;
    int r = kwait_until(woken_pred, t, timeout);
    if (!t->woken) t->wait_kind = 0;         // timed out: no longer waiting on the condition variable
    // Timed out: return without the mutex, as Horizon does; the SDK takes it itself (taking it here made the SDK's
    // own lock wait on its own thread forever: Mission mode's movie thread)
    if (r == 1) { KUNLOCK(); return RES_TIMEOUT; }
    // take the mutex back
    for (;;) {
        uint32_t v = __atomic_load_n((uint32_t *)(rt_mem + mutex), __ATOMIC_SEQ_CST);
        if (v == 0) {
            uint32_t z = 0;
            if (__atomic_compare_exchange_n((uint32_t *)(rt_mem + mutex), &z, t->handle, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                break;
            continue;
        }
        if ((v & ~HAS_WAITERS) == t->handle) break;
        if (!(v & HAS_WAITERS) &&
            !__atomic_compare_exchange_n((uint32_t *)(rt_mem + mutex), &v, v | HAS_WAITERS, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
            continue;
        t->wait_addr = mutex; t->wait_kind = 1; t->woken = 0;
        kwait_until(woken_pred, t, -1);
        t->wait_kind = 0;
        break;                               // mutex_release handed it to us
    }
    KUNLOCK();
    return r == 1 ? RES_TIMEOUT : RES_OK;
}

static uint32_t svc_signal_cv(uint32_t cv, int32_t count) {
    KLOCK();
    int n = 0;
    for (;;) {
        if (count > 0 && n >= count) break;
        GThread *w = pick_waiter(cv, 2, NULL);
        if (!w) break;
        w->wait_kind = 0;
        w->woken = 1;
        n++;
    }
    if (!pick_waiter(cv, 2, NULL)) __atomic_store_n((uint32_t *)(rt_mem + cv), 0, __ATOMIC_SEQ_CST);
    KWAKE();
    KUNLOCK();
    return RES_OK;
}

// WaitForAddress (0x34): type 0 wait if *a < value (and decrement), 1 wait if *a == value... (svc::ArbitrationType)
static uint32_t svc_wait_for_address(uint32_t addr, uint32_t type, int32_t value, int64_t timeout) {
    GThread *t = t_self;
    KLOCK();
    int32_t *p = (int32_t *)(rt_mem + addr);
    int32_t cur = __atomic_load_n(p, __ATOMIC_SEQ_CST);
    int wait;
    if (type == 0) wait = cur < value;                           // WaitIfLessThan
    else if (type == 1) {                                         // DecrementAndWaitIfLessThan
        wait = cur < value;
        if (wait) __atomic_store_n(p, cur - 1, __ATOMIC_SEQ_CST);
    } else if (type == 2) wait = cur == value;                   // WaitIfEqual
    else { KUNLOCK(); return RES_INVALID_ENUM; }
    if (!wait) { KUNLOCK(); return RES_INVALID_STATE; }
    if (timeout == 0) { KUNLOCK(); return RES_TIMEOUT; }
    t->wait_addr = addr; t->wait_kind = 3; t->woken = 0;
    int r = kwait_until(woken_pred, t, timeout);
    t->wait_kind = 0;
    KUNLOCK();
    return r == 1 ? RES_TIMEOUT : r == 2 ? RES_CANCELLED : RES_OK;
}

static uint32_t svc_signal_to_address(uint32_t addr, uint32_t type, int32_t value, int32_t count) {
    KLOCK();
    int32_t *p = (int32_t *)(rt_mem + addr);
    int waiting = 0;
    for (int i = 0; i < g_nthreads; i++)
        if (g_threads[i]->wait_kind == 3 && g_threads[i]->wait_addr == addr && !g_threads[i]->woken) waiting++;
    int32_t cur = __atomic_load_n(p, __ATOMIC_SEQ_CST);
    if (type == 1) {                                              // SignalAndIncrementIfEqual
        if (cur != value) { KUNLOCK(); return RES_INVALID_STATE; }
        __atomic_store_n(p, cur + 1, __ATOMIC_SEQ_CST);
    } else if (type == 2) {                                       // SignalAndModifyByWaitingCountIfEqual
        if (cur != value) { KUNLOCK(); return RES_INVALID_STATE; }
        int32_t nv;
        if (count <= 0) nv = waiting > 0 ? value - 1 : value + 1;
        else nv = waiting == 0 ? value + 1 : (waiting <= count ? value - 1 : value);
        __atomic_store_n(p, nv, __ATOMIC_SEQ_CST);
    }
    int n = 0;
    for (int i = 0; i < g_nthreads && (count <= 0 || n < count); i++) {
        GThread *w = g_threads[i];
        if (w->wait_kind == 3 && w->wait_addr == addr && !w->woken) { w->woken = 1; w->wait_kind = 0; n++; }
    }
    KWAKE();
    KUNLOCK();
    return RES_OK;
}

// ---------------------------------------------------------------- events and waiting on handles
static KObj *event_new(void) {
    KObj *r = calloc(1, sizeof *r), *w = calloc(1, sizeof *w);
    r->type = OBJ_EVENT_R; w->type = OBJ_EVENT_W;
    r->event = r; w->event = r;
    return r;
}
void kevent_signal(KObj *e) { KLOCK(); e->event->signaled = 1; KWAKE(); KUNLOCK(); }
KObj *kevent_create(uint32_t *readable, uint32_t *writable) {
    KObj *r = event_new();
    KObj *w = calloc(1, sizeof *w);
    w->type = OBJ_EVENT_W; w->event = r;
    KLOCK();
    if (readable) *readable = handle_new(r);
    if (writable) *writable = handle_new(w);
    KUNLOCK();
    return r;
}

typedef struct { KObj **objs; int n; int idx; } WaitSet;
static int waitset_pred(void *p) {
    WaitSet *w = p;
    for (int i = 0; i < w->n; i++) {
        KObj *o = w->objs[i];
        int sig = (o->type == OBJ_THREAD) ? o->thread->exited : o->event ? o->event->signaled : o->signaled;
        if (sig) { w->idx = i; return 1; }
    }
    return 0;
}
static uint32_t svc_wait_sync(uint32_t handles, int32_t count, int64_t timeout, uint32_t *out_idx) {
    if (count < 0 || count > 64) return RES_LIMIT;
    KObj *objs[64];
    KLOCK();
    for (int i = 0; i < count; i++) {
        uint32_t h = g32(handles + 4 * i);
        objs[i] = handle_get(h, 0);
        if (h == H_CUR_THREAD) objs[i] = NULL;
        if (!objs[i]) { KUNLOCK(); LOG("[kernel] WaitSynchronization: bad handle %08x\n", h); return RES_INVALID_HANDLE; }
    }
    WaitSet ws = {objs, count, -1};
    int r = kwait_until(waitset_pred, &ws, timeout);
    KUNLOCK();
    *out_idx = ws.idx < 0 ? 0 : (uint32_t)ws.idx;
    return r == 1 ? RES_TIMEOUT : r == 2 ? RES_CANCELLED : RES_OK;
}

// ---------------------------------------------------------------- memory SVCs
static uint32_t g_heap_size;
static uint32_t svc_set_heap_size(uint32_t size, uint32_t *out) {
    if (size & 0x1FFFFF || size > HEAP_MAX) return RES_INVALID_SIZE;
    if (size > g_heap_size) kmem_map(HEAP_BASE + g_heap_size, size - g_heap_size, MS_NORMAL, PERM_RW);
    else if (size < g_heap_size) kmem_unmap(HEAP_BASE + size, g_heap_size - size);
    g_heap_size = size;
    *out = HEAP_BASE;
    return RES_OK;
}

static uint32_t svc_map_memory(uint32_t dst, uint32_t src, uint32_t size) {
    // the stack region gets a copy that aliases the source: on the host, both are the same pages only by copying,
    // so the source is marked inaccessible and its contents move (the game doesn't touch the source meanwhile)
    if ((dst | src | size) & 0xFFF) return RES_INVALID_ADDRESS;
    if (kmem_map(dst, size, MS_STACK, PERM_RW)) return RES_INVALID_MEMORY;
    memcpy(rt_mem + dst, rt_mem + src, size);
    kmem_protect(src, size, PERM_NONE);
    kmem_set_attr(src, size, 1, 1);           // locked
    return RES_OK;
}
static uint32_t svc_unmap_memory(uint32_t dst, uint32_t src, uint32_t size) {
    memcpy(rt_mem + src, rt_mem + dst, size);
    kmem_unmap(dst, size);
    kmem_protect(src, size, PERM_RW);
    kmem_set_attr(src, size, 1, 0);
    return RES_OK;
}

static uint32_t svc_query_memory(uint32_t info, uint32_t addr, uint32_t *page_info) {
    MemRegion r;
    kmem_query(addr, &r);
    // svc::ilp32::MemoryInfo: u64 base, u64 size, u32 state, u32 attribute, u32 permission, u32 ipc, u32 device, pad
    s64(info, r.addr); s64(info + 8, r.size);
    s32(info + 16, r.state); s32(info + 20, r.attr); s32(info + 24, r.perm);
    s32(info + 28, 0); s32(info + 32, 0); s32(info + 36, 0);
    *page_info = 0;
    return RES_OK;
}

// ---------------------------------------------------------------- GetInfo
static uint64_t random64(void) {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    uint64_t x = (uint64_t)q.QuadPart * 0x9E3779B97F4A7C15ull;
    x ^= x >> 31; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 27;
    return x;
}
static uint32_t svc_get_info(uint32_t id0, uint32_t h, uint64_t id1, uint64_t *out) {
    switch (id0) {
    case 0: *out = 0xF; return RES_OK;                           // core mask
    case 1: *out = 0xFFFFFFFFFFFFFFFFull; return RES_OK;         // priority mask
    case 2: *out = ALIAS_BASE; return RES_OK;
    case 3: *out = ALIAS_SIZE; return RES_OK;
    case 4: *out = HEAP_BASE; return RES_OK;
    case 5: *out = HEAP_MAX; return RES_OK;
    // total memory: the SDK sets its heap to total - used, and the game then takes a 0x60900000-byte block from it;
    // this makes the heap the whole 2 GiB heap region
    case 6: case 21: *out = (uint64_t)HEAP_MAX + 0x3000000; return RES_OK;
    case 7: case 22: *out = g_heap_size + 0x3000000; return RES_OK;
    case 8: *out = 0; return RES_OK;                             // no debugger
    case 9: *out = 0; return RES_OK;                             // resource limit: none
    case 10: *out = 0; return RES_OK;
    case 11: *out = random64(); return RES_OK;                   // random entropy (id1 0..3)
    case 12: *out = CODE_BASE; return RES_OK;                    // ASLR region
    case 13: *out = HEAP_BASE - CODE_BASE; return RES_OK;
    case 14: *out = STACK_BASE; return RES_OK;
    case 15: *out = STACK_SIZE; return RES_OK;
    case 16: case 17: *out = 0; return RES_OK;
    case 18: *out = g_proc.title_id; return RES_OK;
    case 20: *out = 0; return RES_OK;
    case 23: *out = 1; return RES_OK;                            // is application
    case 0xF0000002: *out = 0; return RES_OK;
    }
    LOG("[kernel] GetInfo %#x handle %08x sub %llx: not known\n", id0, h, (unsigned long long)id1);
    return RES_INVALID_ENUM;
}

// ---------------------------------------------------------------- the SVC table
static uint64_t r64(Cpu *c, int lo, int hi) { return (uint64_t)c->r[hi] << 32 | c->r[lo]; }
static int64_t ns_timeout(uint64_t v) { return (int64_t)v; }

static volatile LONG g_unknown_seen[256];

// the frame-pointer chain (the game's code keeps `push {fp, lr}; mov fp, sp`)
static void guest_backtrace(Cpu *c) {
    for (uint32_t fp = c->r[11], k = 0; fp && k < 16 && fp >= AS_BASE && !(fp & 3); k++) {
        uint32_t up, lr;
        memcpy(&up, rt_mem + fp, 4);
        memcpy(&lr, rt_mem + fp + 4, 4);
        LOG("[kernel]   called from %08x\n", lr);
        if (up <= fp) break;
        fp = up;
    }
}

// a shared memory block a service hands out (hid, ...): a handle; the game maps it where it likes (MapSharedMemory),
// and kshmem_addr says where (0 until then)
uint32_t kshmem_create(uint32_t size) { return kshmem_create_ex(size, NULL); }
uint32_t kshmem_create_ex(uint32_t size, void (*on_map)(uint32_t addr)) {
    KObj *o = calloc(1, sizeof *o);
    o->type = OBJ_SHMEM;
    o->size = size;
    o->on_map = on_map;
    KLOCK();
    uint32_t h = handle_new(o);
    KUNLOCK();
    return h;
}

// the crashing thread's guest registers as last stored (main.c's crash handler)
void kernel_dump_guest(void) {
    GThread *t = t_self;
    if (!t) { LOG("[crash] not on a guest thread\n"); return; }
    Cpu *c = &t->cpu;
    LOG("[crash] guest thread %08x: r0 %08x r1 %08x r2 %08x r3 %08x r4 %08x r5 %08x r6 %08x r7 %08x\n", t->handle,
        c->r[0], c->r[1], c->r[2], c->r[3], c->r[4], c->r[5], c->r[6], c->r[7]);
    LOG("[crash]   r8 %08x r9 %08x r10 %08x fp %08x ip %08x sp %08x lr %08x\n", c->r[8], c->r[9], c->r[10], c->r[11],
        c->r[12], c->r[13], c->r[14]);
    guest_backtrace(c);
    // code without frame pointers: return addresses on the stack (words just after a BL / BLX in the game's code)
    int n = 0;
    for (uint32_t sp = c->r[13] & ~3u; sp < t->stack_top && sp - c->r[13] < 0x2000 && n < 24; sp += 4) {
        uint32_t v, w;
        memcpy(&v, rt_mem + sp, 4);
        if (v < CODE_BASE + 4 || (v & 3) || !dispatch_lookup_text_any(v - 4)) continue;
        memcpy(&w, rt_mem + v - 4, 4);
        if ((w & 0x0F000000u) == 0x0B000000u || (w >> 25) == 0x7D || (w & 0x0FFFFFF0u) == 0x012FFF30u) {
            LOG("[crash]   stack %08x: return address %08x\n", sp, v);
            n++;
        }
    }
}

static void rt_svc_inner(Cpu *c, uint32_t imm, uint32_t pc);
static int g_trace_svc = -1;   // KOPPILE_TRACE_SVC=1: every SVC with its arguments and results

void rt_svc(Cpu *c, uint32_t imm, uint32_t pc) {
    if (__builtin_expect(g_trace_svc < 0, 0)) g_trace_svc = getenv("KOPPILE_TRACE_SVC") != NULL;
    if (g_trace_svc && imm != 0x21 && imm != 0x1E)
        LOG("[svc] t%x %08x %#x(%08x %08x %08x %08x)\n", t_self ? t_self->handle : 0, pc, imm, c->r[0], c->r[1], c->r[2], c->r[3]);
    rt_svc_inner(c, imm, pc);
    if (g_trace_svc && imm != 0x21 && imm != 0x1E)
        LOG("[svc] t%x   -> %08x %08x %08x %08x\n", t_self ? t_self->handle : 0, c->r[0], c->r[1], c->r[2], c->r[3]);
}

static void rt_svc_inner2(Cpu *c, uint32_t imm, uint32_t pc);
static void rt_svc_inner(Cpu *c, uint32_t imm, uint32_t pc) {
    GThread *t = t_self;
    if (t) t->svc_pc = pc, t->svc = imm | 0x100;
    rt_svc_inner2(c, imm, pc);
    if (t) t->svc = 0;
}
static void rt_svc_inner2(Cpu *c, uint32_t imm, uint32_t pc) {
    uint32_t res = RES_OK, o1 = 0;
    switch (imm) {
    case 0x01: res = svc_set_heap_size(c->r[1], &o1); c->r[1] = o1; break;
    case 0x02: kmem_protect(c->r[0], c->r[1], c->r[2]); break;                       // SetMemoryPermission
    case 0x03: kmem_set_attr(c->r[0], c->r[1], c->r[2], c->r[3]); break;           // SetMemoryAttribute
    case 0x04: res = svc_map_memory(c->r[0], c->r[1], c->r[2]); break;
    case 0x05: res = svc_unmap_memory(c->r[0], c->r[1], c->r[2]); break;
    case 0x06: res = svc_query_memory(c->r[0], c->r[2], &o1); c->r[1] = o1; break;
    case 0x07: LOG("[kernel] ExitProcess\n"); rt_log_flush(); ExitProcess(0);
    case 0x08: {                                                                    // CreateThread
        GThread *t = thread_new(c->r[1], c->r[2], c->r[3], (int)c->r[0], (int)c->r[4]);
        c->r[1] = t->handle;
        LOG("[kernel] CreateThread entry %08x arg %08x stack %08x prio %d core %d -> %08x\n", t->entry, t->arg,
            t->stack_top, t->prio, t->core, t->handle);
        break;
    }
    case 0x09: {                                                                    // StartThread
        KObj *o = handle_get(c->r[0], OBJ_THREAD);
        if (!o) res = RES_INVALID_HANDLE; else thread_start(o->thread);
        break;
    }
    case 0x0A: {                                                                    // ExitThread
        GThread *t = t_self;
        KLOCK(); t->exited = 1; KWAKE(); KUNLOCK();
        ExitThread(0);
    }
    case 0x0B: {                                                                    // SleepThread (ns in r0:r1)
        int64_t ns = (int64_t)r64(c, 0, 1);
        if (ns <= 0) {
            static __thread uint32_t spin_lr, spins;           // a thread yielding in a loop: log where, once per place
            if (c->r[14] != spin_lr) { spin_lr = c->r[14]; spins = 0; }
            if (++spins == 100000)
                LOG("[kernel] thread %x yields in a loop from %08x (lr of its caller's frame: sp %08x)\n",
                    t_self ? t_self->handle : 0, c->r[14], c->r[13]);
            SwitchToThread();
        }
        else Sleep((DWORD)((ns + 999999) / 1000000));
        break;
    }
    case 0x0C: { KObj *o = handle_get(c->r[1], OBJ_THREAD); c->r[1] = o ? (uint32_t)o->thread->prio : 44; break; }
    case 0x0D: { KObj *o = handle_get(c->r[0], OBJ_THREAD); if (o) o->thread->prio = (int)c->r[1]; break; }
    // Cores: host threads run where Windows puts them, but each thread keeps the core it was given (CreateThread, or
    // SetThreadCoreMask's ideal core; -2 = the process's default, core 0) and GetCurrentProcessorNumber answers it:
    // the game keeps per-core state (a graphics context per core, picked by core number + 1 in a TLS slot), so two
    // threads given different cores must not both see core 0.
    case 0x0E: {                                                                    // GetThreadCoreMask(handle r2)
        KObj *o = handle_get(c->r[2], OBJ_THREAD);
        int core = o && o->thread->core >= 0 ? o->thread->core : 0;
        c->r[1] = (uint32_t)core;
        c->r[2] = o && o->thread->core >= 0 ? 1u << core : 0xFu;
        c->r[3] = 0;
        break;
    }
    case 0x0F: {                                                                    // SetThreadCoreMask(h, core, mask)
        KObj *o = handle_get(c->r[0], OBJ_THREAD);
        // ideal core: >= 0 sets it; -1 (don't care) keeps it if the mask allows, else the mask's lowest core; -2 the
        // process's default (0); -3 no change
        if (!o) { res = RES_INVALID_HANDLE; break; }
        int32_t core = (int32_t)c->r[1];
        uint32_t mask = c->r[2] & 0xF;
        int cur = o->thread->core >= 0 ? o->thread->core : 0;
        if (core >= 0 && core < 4) o->thread->core = core;
        else if (core == -2) o->thread->core = 0;
        else if (core == -1 && mask && !(mask & (1u << cur))) {
            int k = 0;
            while (!(mask & (1u << k))) k++;
            o->thread->core = k;
        }
        break;
    }
    case 0x10: {                                                                    // GetCurrentProcessorNumber
        GThread *t = t_self;
        c->r[0] = t && t->core >= 0 && t->core < 4 ? (uint32_t)t->core : 0;
        return;
    }
    case 0x11: {                                                                    // SignalEvent
        KObj *o = handle_get(c->r[0], OBJ_EVENT_W);
        if (!o) res = RES_INVALID_HANDLE; else kevent_signal(o);
        break;
    }
    case 0x12: case 0x17: {                                                         // ClearEvent / ResetSignal
        KObj *o = handle_get(c->r[0], 0);
        if (!o || !o->event) res = RES_INVALID_HANDLE;
        else { KLOCK(); int was = o->event->signaled; o->event->signaled = 0; KUNLOCK();
               if (imm == 0x17 && !was) res = RES_INVALID_STATE; }
        break;
    }
    case 0x13: {                                                                    // MapSharedMemory
        // (handle r0, addr r1, size r2, perm r3): services live in this process and write the guest's memory
        // directly, so the mapping is plain memory where the game asks for it
        KObj *o = handle_get(c->r[0], OBJ_SHMEM);
        if (!o) { res = RES_INVALID_HANDLE; break; }
        if (kmem_map(c->r[1], c->r[2], MS_SHARED, PERM_RW)) { res = RES_INVALID_MEMORY; break; }
        o->addr = c->r[1];
        if (o->on_map) o->on_map(o->addr);
        break;
    }
    case 0x14: kmem_unmap(c->r[1], c->r[2]); break;                                 // UnmapSharedMemory
    case 0x15: {                                                                    // CreateTransferMemory
        // (addr r1, size r2, perm r3): the memory stays where it is; a service that gets the handle reads it there
        KObj *o = calloc(1, sizeof *o);
        o->type = OBJ_TMEM;
        o->addr = c->r[1], o->size = c->r[2], o->perm = c->r[3];
        KLOCK(); o1 = handle_new(o); KUNLOCK();
        c->r[1] = o1;
        break;
    }
    case 0x16: KLOCK(); handle_close(c->r[0]); KUNLOCK(); break;                    // CloseHandle
    case 0x18: {                                                                    // WaitSynchronization
        int64_t to = (int64_t)((uint64_t)c->r[3] << 32 | c->r[0]);
        res = svc_wait_sync(c->r[1], (int32_t)c->r[2], to, &o1);
        c->r[1] = o1;
        break;
    }
    case 0x19: {                                                                    // CancelSynchronization
        KObj *o = handle_get(c->r[0], OBJ_THREAD);
        if (!o) res = RES_INVALID_HANDLE; else { KLOCK(); o->thread->cancel = 1; KWAKE(); KUNLOCK(); }
        break;
    }
    case 0x1A: res = svc_arbitrate_lock(c->r[0], c->r[1], c->r[2]); break;
    case 0x1B: res = svc_arbitrate_unlock(c->r[0]); break;
    case 0x1C: res = svc_wait_cv(c->r[0], c->r[1], c->r[2], ns_timeout(r64(c, 3, 4))); break;
    case 0x1D: res = svc_signal_cv(c->r[0], (int32_t)c->r[1]); break;
    case 0x1E: { uint64_t t = rt_cntvct(); c->r[0] = (uint32_t)t; c->r[1] = (uint32_t)(t >> 32); return; }
    case 0x1F: {                                                                    // ConnectToNamedPort
        char name[16] = {0};
        memcpy(name, rt_mem + c->r[1], 12);
        res = ipc_connect_port(name, &o1);
        c->r[1] = o1;
        break;
    }
    case 0x21: res = ipc_send_sync(c, c->r[0], t_self->tls, 0x100); break;           // SendSyncRequest
    case 0x22: res = ipc_send_sync(c, c->r[2], c->r[0], c->r[1]); break;             // ...WithUserBuffer
    case 0x24: c->r[1] = 0x51; c->r[2] = 0; break;                                  // GetProcessId
    case 0x25: {                                                                    // GetThreadId
        KObj *o = handle_get(c->r[1], OBJ_THREAD);
        uint64_t id = o ? o->thread->id : 0;
        c->r[1] = (uint32_t)id; c->r[2] = (uint32_t)(id >> 32);
        break;
    }
    case 0x26:                                                                      // Break
        LOG("[kernel] Break reason %08x info %08x+%x at %08x (lr %08x)\n", c->r[0], c->r[1], c->r[2], pc, c->r[14]);
        if (c->r[2] == 4 && c->r[1]) {
            uint32_t res;
            memcpy(&res, rt_mem + c->r[1], 4);
            LOG("[kernel]   failed result %08x (module %u, description %u)\n", res, res & 0x1FF, (res >> 9) & 0x1FFF);
        }
        guest_backtrace(c);
        rt_log_flush();
        FATAL("[kernel] the game called Break at %08x\n", pc);
    case 0x27: {                                                                    // OutputDebugString
        uint32_t n = c->r[1] > 1024 ? 1024 : c->r[1];
        char buf[1025];
        memcpy(buf, rt_mem + c->r[0], n);
        buf[n] = 0;
        LOG("[game] %s\n", buf);
        break;
    }
    case 0x29: {                                                                    // GetInfo
        uint64_t v = 0;
        res = svc_get_info(c->r[1], c->r[2], (uint64_t)c->r[3] << 32 | c->r[0], &v);
        c->r[1] = (uint32_t)v; c->r[2] = (uint32_t)(v >> 32);
        break;
    }
    case 0x2A: case 0x2B: case 0x2C: case 0x5F: break;                              // cache flushes
    case 0x34: res = svc_wait_for_address(c->r[0], c->r[1], (int32_t)c->r[2], ns_timeout(r64(c, 3, 4))); break;
    case 0x35: res = svc_signal_to_address(c->r[0], c->r[1], (int32_t)c->r[2], (int32_t)c->r[3]); break;
    case 0x45: {                                                                    // CreateEvent
        uint32_t r, w;
        kevent_create(&r, &w);
        c->r[1] = w; c->r[2] = r;
        break;
    }
    default:
        if (!InterlockedExchange(&g_unknown_seen[imm & 0xFF], 1))
            LOG("[kernel] svc %#x not implemented (at %08x, r0 %08x r1 %08x r2 %08x r3 %08x)\n", imm, pc, c->r[0],
                c->r[1], c->r[2], c->r[3]);
        res = 0xF601u;                                                              // (not implemented)
    }
    static volatile LONG failed_seen[256];
    // (not failures: timeouts, cancels, an empty WaitSynchronization, an address arbiter whose value changed)
    int normal = (imm == 0x34 || imm == 0x35 || imm == 0x17) && res == RES_INVALID_STATE;   // (0x17: not signalled)
    if (res != RES_OK && res != RES_TIMEOUT && res != RES_CANCELLED && imm != 0x18 && !normal &&
        InterlockedIncrement(&failed_seen[imm & 0xFF]) <= 4)
        LOG("[kernel] svc %#x failed with %#x (at %08x, args %08x %08x %08x %08x)\n", imm, res, pc, c->r[0], c->r[1],
            c->r[2], c->r[3]);
    c->r[0] = res;
}

// ---------------------------------------------------------------- start
// KOPPILE_THREAD_DUMP=<s>[,<s>...]: at those seconds after start, log every guest thread: the SVC it is in, what it
// waits on, its registers as last stored and its frame-pointer chain (a debugging aid for hangs)
static DWORD WINAPI thread_dump_main(void *p) {
    const char *spec = p;
    DWORD t0 = GetTickCount();
    for (const char *q = spec; *q;) {
        DWORD at = (DWORD)(strtod(q, NULL) * 1000);
        while (GetTickCount() - t0 < at) Sleep(50);
        LOG("[threads] at %.1f s, %d threads\n", (GetTickCount() - t0) / 1000.0, g_nthreads);
        for (int i = 0; i < g_nthreads; i++) {
            GThread *t = g_threads[i];
            Cpu *c = &t->cpu;
            LOG("[threads] %x entry %08x arg %08x prio %d core %d%s%s svc %#x at %08x wait %d %08x woken %d (word %08x); "
                "r0 %08x r1 %08x r2 %08x r3 %08x r4 %08x r5 %08x fp %08x sp %08x lr %08x\n", t->handle, t->entry,
                t->arg, t->prio, t->core, t->started ? "" : " not started", t->exited ? " exited" : "",
                t->svc ? t->svc & 0xFF : 0, t->svc_pc, t->wait_kind, t->wait_addr, t->woken, t->wait_addr ? g32(t->wait_addr) : 0, c->r[0], c->r[1], c->r[2],
                c->r[3], c->r[4], c->r[5], c->r[11], c->r[13], c->r[14]);
            if (t->started && !t->exited) guest_backtrace(c);
        }
        rt_log_flush();
        while (*q && *q != ',') q++;
        if (*q) q++;
    }
    return 0;
}

// KOPPILE_SAMPLE=<file>: a sampling profiler. Every millisecond each running guest thread's host thread is stopped for
// its instruction pointer; every 10 s the counts go to <file> as "<thread handle> <entry> <module> <offset> <count>"
// lines (engine/tools/samples.py names the functions with llvm-nm). A debugging aid for the frame budget.
#define SAMP_N (1u << 20)
typedef struct { uint64_t key; uint32_t n; } Samp;              // key: thread index << 48 | module << 40 | offset
typedef struct { uintptr_t base, size; char name[64]; } SampMod;
static Samp *g_samp;
static SampMod g_smod[64];
static int g_nsmod;
static int samp_mod(uintptr_t ip) {
    for (int i = 0; i < g_nsmod; i++)
        if (ip - g_smod[i].base < g_smod[i].size) return i;
    HMODULE h;
    MODULEINFO mi;
    if (g_nsmod < 63 && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                           (LPCWSTR)ip, &h) && K32GetModuleInformation(GetCurrentProcess(), h, &mi, sizeof mi)) {
        SampMod *m = &g_smod[g_nsmod];
        m->base = (uintptr_t)mi.lpBaseOfDll, m->size = mi.SizeOfImage;
        char p[MAX_PATH];
        GetModuleFileNameA(h, p, sizeof p);
        snprintf(m->name, sizeof m->name, "%s", strrchr(p, '\\') ? strrchr(p, '\\') + 1 : p);
        return g_nsmod++;
    }
    return 63;                                                  // no module (generated or driver code)
}
static void samp_dump(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    for (uint32_t i = 0; i < SAMP_N; i++) {
        if (!g_samp[i].n) continue;
        uint64_t k = g_samp[i].key;
        int ti = (int)(k >> 48), mi = (int)((k >> 40) & 0xFF);
        fprintf(f, "%x %08x %s %llx %u\n", g_threads[ti]->handle, g_threads[ti]->entry, mi < g_nsmod ? g_smod[mi].name : "?",
                (unsigned long long)(k & 0xFFFFFFFFFFull) - 1, g_samp[i].n);
    }
    fclose(f);
}
static DWORD WINAPI sampler_main(void *p) {
    const char *path = p;
    g_samp = calloc(SAMP_N, sizeof *g_samp);
    HANDLE tick = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    DWORD t0 = GetTickCount();
    for (;;) {
        LARGE_INTEGER due = {.QuadPart = -10000};                // 1 ms
        if (tick && SetWaitableTimer(tick, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(tick, INFINITE); else Sleep(1);
        for (int i = 0; i < g_nthreads; i++) {
            GThread *t = g_threads[i];
            if (!t->started || t->exited || !t->host) continue;
            CONTEXT cx = {.ContextFlags = CONTEXT_CONTROL};
            if (SuspendThread(t->host) == (DWORD)-1) continue;
            BOOL ok = GetThreadContext(t->host, &cx);
            ResumeThread(t->host);
            if (!ok) continue;
            int m = samp_mod(cx.Rip);
            uint64_t off = m < g_nsmod ? cx.Rip - g_smod[m].base : cx.Rip;
            uint64_t key = (uint64_t)i << 48 | (uint64_t)m << 40 | ((off + 1) & 0xFFFFFFFFFFull);
            for (uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 44);; h = (h + 1) & (SAMP_N - 1)) {
                if (g_samp[h].key == key) { g_samp[h].n++; break; }
                if (!g_samp[h].n) { g_samp[h].key = key, g_samp[h].n = 1; break; }
            }
        }
        if (GetTickCount() - t0 >= 10000) t0 = GetTickCount(), samp_dump(path);
    }
    return 0;
}

int kernel_start(void) {
    if (getenv("KOPPILE_SAMPLE")) CloseHandle(CreateThread(NULL, 0, sampler_main, getenv("KOPPILE_SAMPLE"), 0, NULL));
    if (getenv("KOPPILE_THREAD_DUMP")) CloseHandle(CreateThread(NULL, 0, thread_dump_main, getenv("KOPPILE_THREAD_DUMP"), 0, NULL));
    InitializeCriticalSection(&g_k);
    InitializeConditionVariable(&g_kcv);
    // the main thread's stack
    uint32_t ssize = (g_proc.main_stack + 0xFFF) & ~0xFFFu;
    uint32_t stack = kmem_find_free(STACK_BASE, STACK_BASE + STACK_SIZE, ssize);
    if (!stack || kmem_map(stack, ssize, MS_STACK, PERM_RW)) FATAL("[kernel] no main stack\n");
    // rtld runs first; it's the first module and its entry is the start of its text
    const GameModule *rtld = koppile_modules[0];
    GThread *t = thread_new(rtld->text_lo, 0, stack + ssize, g_proc.main_prio, g_proc.main_core);
    t->cpu.r[0] = 0;                 // no exception context
    t->cpu.r[1] = t->handle;         // the main thread's handle
    LOG("[kernel] main thread %08x: entry %08x (%s) stack %08x-%08x TLS %08x\n", t->handle, t->entry, rtld->name, stack,
        stack + ssize, t->tls);
    thread_start(t);
    WaitForSingleObject(t->host, INFINITE);
    LOG("[kernel] the main thread returned\n");
    return 0;
}
