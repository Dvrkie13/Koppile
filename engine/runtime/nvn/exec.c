// Copyright (c) 2026 Koppile contributors (MIT).
// M3 step 2's backend: walks the command lists the game submits (following jumps and calls), writes the counters the
// game reads back (timestamps), and counts what a frame holds. The Vulkan renderer replaces the counting with drawing.
#include <stdlib.h>
#include <windows.h>
#include "nvn.h"

int ui_open(void);   // ui/menu.cpp: the F1 menu is open

static struct { uint64_t ops[CMD_COUNT], lists; } g_frame, g_total;
static SRWLOCK g_lk = SRWLOCK_INIT;
static uint64_t g_presents;

static void walk(uint32_t at, int depth) {
    for (int n = 0; n < 1 << 20; n++) {
        if (!at) return;
        const CmdRec *r = nvn_rec_at(at);
        if (!r || r->op >= CMD_COUNT) {
            static int bad;
            if (bad++ < 4) LOG("[nvn] no command record at %08x\n", at);
            return;
        }
        g_frame.ops[r->op]++;
        switch (r->op) {
        case CMD_END: return;
        case CMD_JUMP: at = (uint32_t)r->x[0]; continue;
        case CMD_CALL: {                                       // count handles, then the handles
            if (depth < 8)
                for (uint64_t i = 0; i < r->x[0]; i++) {
                    uint64_t h;
                    memcpy(&h, r->extra + i * 8, 8);
                    walk((uint32_t)h, depth + 1);
                }
            break;
        }
        case CMD_REPORT_COUNTER: {                             // (counter, buffer): {u64 value, u64 timestamp}
            uint32_t dst = (uint32_t)r->x[1];
            if (dst) {
                uint64_t ns = rt_cntvct() * 625 / 12, v[2] = {0, ns * 384 / 625};   // GPU ticks at 614.4 MHz
                memcpy(GADDR(dst), v, 16);
            }
            break;
        }
        }
        at += 8;                                               // the next token (cmdbuf.c)
    }
}

static void run_execute(uint64_t handle) {
    AcquireSRWLockExclusive(&g_lk);
    g_frame.lists++;
    walk((uint32_t)handle, 0);
    render_execute((uint32_t)handle);
    ReleaseSRWLockExclusive(&g_lk);
}
static void run_present(NvnTexture *tex);

// ---------------------------------------------------------------- the render thread
// Submitted lists and presents are drawn on a thread of their own, in order, as the console's GPU does: the game builds
// frame N+1 while frame N is drawn. A fence (nvnQueueFenceSync) is the queue position when it was placed, signalled
// once the render thread has done everything before it (backend_seq / backend_wait); a present lets one frame be in
// flight. KOPPILE_RENDER_THREAD=0: everything on the submitting thread, as before.
typedef struct { NvnTexture *tex; uint64_t handle; int present; } Item;
#define QN 8192u
static Item g_q[QN];
static uint64_t g_pushed, g_done;
static SRWLOCK g_qlk = SRWLOCK_INIT;
static CONDITION_VARIABLE g_qwork = CONDITION_VARIABLE_INIT, g_qdone = CONDITION_VARIABLE_INIT;
static volatile int g_threaded = -1;

static DWORD WINAPI render_main(void *p) {
    (void)p;
    for (;;) {
        AcquireSRWLockExclusive(&g_qlk);
        while (g_done == g_pushed) SleepConditionVariableSRW(&g_qwork, &g_qlk, INFINITE, 0);
        Item it = g_q[g_done % QN];
        ReleaseSRWLockExclusive(&g_qlk);
        if (it.present) run_present(it.tex); else run_execute(it.handle);
        AcquireSRWLockExclusive(&g_qlk);
        g_done++;                                              // (the slot is free only now: push waits for it)
        WakeAllConditionVariable(&g_qdone);
        ReleaseSRWLockExclusive(&g_qlk);
    }
    return 0;
}
static int threaded(void) {
    if (g_threaded < 0) {
        static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
        BOOL pending;
        InitOnceBeginInitialize(&once, 0, &pending, NULL);
        if (pending) {
            const char *e = getenv("KOPPILE_RENDER_THREAD");
            int on = !(e && *e == '0');
            if (on) CloseHandle(CreateThread(NULL, 0, render_main, NULL, 0, NULL));
            LOG("[nvn] drawing on %s\n", on ? "its own thread" : "the submitting thread (KOPPILE_RENDER_THREAD=0)");
            g_threaded = on;
            InitOnceComplete(&once, 0, NULL);
        }
    }
    return g_threaded;
}
static uint64_t push(Item it) {
    AcquireSRWLockExclusive(&g_qlk);
    while (g_pushed - g_done >= QN) SleepConditionVariableSRW(&g_qdone, &g_qlk, INFINITE, 0);
    g_q[g_pushed % QN] = it;
    uint64_t n = ++g_pushed;
    WakeConditionVariable(&g_qwork);
    ReleaseSRWLockExclusive(&g_qlk);
    return n;
}
// the queue position now: a fence placed now is signalled when the render thread has done this many items
uint64_t backend_seq(void) {
    if (!threaded()) return 0;
    AcquireSRWLockShared(&g_qlk);
    uint64_t n = g_pushed;
    ReleaseSRWLockShared(&g_qlk);
    return n;
}
// waits until the render thread has done `seq` items, at most timeout_ns (~0: no limit). 0 already done, 1 done after
// waiting, 2 timed out (the NVN sync wait results)
int backend_wait(uint64_t seq, uint64_t timeout_ns) {
    AcquireSRWLockExclusive(&g_qlk);
    int r = g_done >= seq ? 0 : 1;
    ULONGLONG end = timeout_ns == ~0ull ? 0 : GetTickCount64() + timeout_ns / 1000000;
    while (g_done < seq) {
        DWORD ms = INFINITE;
        if (end) {
            ULONGLONG t = GetTickCount64();
            if (t >= end) { r = 2; break; }
            ms = (DWORD)(end - t);
        }
        SleepConditionVariableSRW(&g_qdone, &g_qlk, ms, 0);
    }
    ReleaseSRWLockExclusive(&g_qlk);
    return r;
}

void backend_execute(uint64_t handle) {
    if (threaded()) push((Item){.handle = handle});
    else run_execute(handle);
}

// The console's present waits for the display: `interval` 60 Hz frames after the last one (2: the game's 30 FPS).
// Presents keep that pace here; when the game falls behind, the schedule restarts from now (no catching up).
extern volatile int g_pace_hz, g_swap;   // patch.c: 60, or 120 with legacy 120 FPS; a present interval to use instead
volatile double g_pace_wait_ms;   // how long the last present waited for its slot (the F7 overlay: not game time)
static void pace(int interval) {
    static LARGE_INTEGER freq, next;
    static HANDLE timer;
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    }
    if (interval < 1) interval = 1;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    int64_t period = freq.QuadPart * interval / g_pace_hz;
    // (late by more than a period: the schedule restarts here, and this present doesn't wait)
    if (!next.QuadPart || now.QuadPart > next.QuadPart + period) next.QuadPart = now.QuadPart - period;
    next.QuadPart += period;
    int64_t wait = next.QuadPart - now.QuadPart;
    g_pace_wait_ms = wait > 0 ? wait * 1000.0 / freq.QuadPart : 0;
    if (wait > 0 && timer) {
        LARGE_INTEGER due = {.QuadPart = -(wait * 10000000 / freq.QuadPart)};   // 100 ns units, relative
        SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
        WaitForSingleObject(timer, INFINITE);
    }
}

volatile int g_present_interval = 2;   // the game's last present interval (the F7 overlay's target: 60 / it)
static void run_present(NvnTexture *tex) {
    AcquireSRWLockExclusive(&g_lk);
    uint64_t n = ++g_presents;
    {   // KOPPILE_PEEK=<hex address>: log the guest word there whenever a present finds it changed (a debugging aid)
        static uint32_t peek = 1, last;
        if (peek == 1) { const char *e = getenv("KOPPILE_PEEK"); peek = e ? (uint32_t)strtoul(e, NULL, 16) & ~3u : 0; }
        if (peek) {
            uint32_t v = *(volatile uint32_t *)GADDR(peek);
            if (v != last || n == 1) LOG("[peek] present %llu: %08x = %08x\n", (unsigned long long)n, peek, v);
            last = v;
        }
    }
    for (int i = 0; i < CMD_COUNT; i++) g_total.ops[i] += g_frame.ops[i];
    g_total.lists += g_frame.lists;
    {   // presents a second, every 10 s (the frame rate, for runs nobody watches)
        static ULONGLONG t0;
        static uint64_t n0;
        ULONGLONG t = GetTickCount64();
        if (!t0) t0 = t, n0 = n;
        else if (t - t0 >= 10000) {
            LOG("[nvn] %.1f presents a second\n", (double)(n - n0) * 1000.0 / (double)(t - t0));
            t0 = t, n0 = n;
        }
    }
    if (n <= 3 || n % 600 == 0)
        LOG("[nvn] present %llu (%ux%u fmt %#x): %llu lists, %llu draws (%llu indexed), %llu clears, %llu render "
            "target sets, %llu program binds, %llu uniform updates, %llu copies, %llu calls\n", (unsigned long long)n,
            tex ? tex->width : 0, tex ? tex->height : 0, tex ? tex->format : 0, (unsigned long long)g_frame.lists,
            (unsigned long long)(g_frame.ops[CMD_DRAW_ARRAYS] + g_frame.ops[CMD_DRAW_ELEMENTS]),
            (unsigned long long)g_frame.ops[CMD_DRAW_ELEMENTS],
            (unsigned long long)(g_frame.ops[CMD_CLEAR_COLOR] + g_frame.ops[CMD_CLEAR_DEPTH_STENCIL]),
            (unsigned long long)g_frame.ops[CMD_SET_RENDER_TARGETS], (unsigned long long)g_frame.ops[CMD_BIND_PROGRAM],
            (unsigned long long)g_frame.ops[CMD_UPDATE_UNIFORM_BUFFER],
            (unsigned long long)(g_frame.ops[CMD_COPY_BUFFER_TO_TEXTURE] + g_frame.ops[CMD_COPY_TEXTURE_TO_TEXTURE] +
                                 g_frame.ops[CMD_COPY_BUFFER_TO_BUFFER] + g_frame.ops[CMD_COPY_TEXTURE_TO_BUFFER]),
            (unsigned long long)g_frame.ops[CMD_CALL]);
    // the busiest frame so far (KOPPILE_NVN_LOG_MAX=1 logs each new one)
    static uint64_t max_draws;
    static int logmax = -1;
    if (logmax < 0) logmax = getenv("KOPPILE_NVN_LOG_MAX") != NULL;
    uint64_t draws = g_frame.ops[CMD_DRAW_ARRAYS] + g_frame.ops[CMD_DRAW_ELEMENTS];
    if (draws > max_draws) {
        max_draws = draws;
        static uint64_t logged;
        if (logmax || draws >= 2 * logged + 8) {
            logged = draws;
            LOG("[nvn] present %llu: %llu draws, the most so far (%llu lists, %llu calls)\n", (unsigned long long)n,
                (unsigned long long)draws, (unsigned long long)g_frame.lists, (unsigned long long)g_frame.ops[CMD_CALL]);
        }
    }
    memset(&g_frame, 0, sizeof g_frame);
    render_present(tex);
    ReleaseSRWLockExclusive(&g_lk);
}

void backend_present(NvnTexture *tex, uint32_t guest_tex, int interval) {
    if (g_swap) interval = g_swap;
    g_present_interval = interval < 1 ? 1 : interval;
    if (threaded()) {                                          // one frame in flight: wait for the one before this
        static uint64_t prev;
        uint64_t n = push((Item){.tex = tex, .present = 1});
        backend_wait(prev, ~0ull);
        prev = n;
    } else run_present(tex);
    // the F1 menu pauses the game: this thread (the game's, presenting) shows the last frame under it until it closes
    if (ui_open()) {
        uint64_t k = 0;
        LOG("[menu] game paused\n");
        if (threaded()) backend_wait(backend_seq(), ~0ull);       // (this frame drawn first, then shown under the menu)
        for (; ui_open(); k++) {
            AcquireSRWLockExclusive(&g_lk);
            render_present(tex);
            ReleaseSRWLockExclusive(&g_lk);
            Sleep(15);                                    // (about 60 a second is plenty for a menu)
        }
        LOG("[menu] game resumed (the paused frame shown %llu times)\n", (unsigned long long)k);
    }
    (void)guest_tex;
    pace(interval);
}
