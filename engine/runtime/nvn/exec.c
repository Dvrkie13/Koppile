#include <math.h>
// Copyright (c) 2026 Koppile contributors (MIT).
// M3 step 2's backend: walks the command lists the game submits (following jumps and calls), writes the counters the
// game reads back (timestamps), and counts what a frame holds. The Vulkan renderer replaces the counting with drawing.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "nvn.h"
#include "interp.h"

double gfx_refresh_hz(void);   // gfx/gfx.c

int ui_open(void);   // ui/menu.cpp: the F1 menu is open
int gfx_pause_unfocused(void);   // gfx.c: the window isn't the active one and Koppile.ini says to wait then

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
static void run_present(NvnTexture *tex, uint64_t frame);

// ---------------------------------------------------------------- the render thread
// Submitted lists and presents are drawn on a thread of their own, in order, as the console's GPU does: the game builds
// frame N+1 while frame N is drawn. A fence (nvnQueueFenceSync) is the queue position when it was placed, signalled
// once the render thread has done everything before it (backend_seq / backend_wait); a present lets one frame be in
// flight. KOPPILE_RENDER_THREAD=0: everything on the submitting thread, as before.
typedef struct { NvnTexture *tex; uint64_t handle; int present; uint64_t frame; } Item;   // frame: the present's number
#define QN 8192u
static Item g_q[QN];
static uint64_t g_pushed, g_done;
static SRWLOCK g_qlk = SRWLOCK_INIT;
static CONDITION_VARIABLE g_qwork = CONDITION_VARIABLE_INIT, g_qdone = CONDITION_VARIABLE_INIT;
static volatile int g_threaded = -1;

static volatile uint64_t g_busy_ns, g_sleep_ns;   // g_sleep_ns: pace_until's sleeps   // the render thread's time on items (interp.c's budget takes its waits out)
uint64_t rq_render_cpu_ns(void) {
    uint64_t w = (uint64_t)(render_wait_ms() * 1e6) + g_sleep_ns;
    return g_busy_ns > w ? g_busy_ns - w : 1;
}
static uint64_t now_ns(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (uint64_t)((double)t.QuadPart * 1e9 / (double)f.QuadPart);
}

static uint64_t show_due(int all);
void pace_until(uint64_t at);
// (render thread) the present being drawn counts as done now, before its in-betweens are made from the frame's tape
// (vk.c): the game's fence after a present waited for all of them (5 at 180 Hz, ~25 ms: 7 s of every 10 s waiting,
// the game at 27 a second). Its next frame may now be recorded meanwhile; it is drawn after them, in order.
static int g_early;
static void present_done_early(void) {
    AcquireSRWLockExclusive(&g_qlk);
    g_done++, g_early = 1;
    WakeAllConditionVariable(&g_qdone);
    ReleaseSRWLockExclusive(&g_qlk);
}
void pace_note_present(void);
static DWORD WINAPI render_main(void *p) {
    (void)p;
    for (;;) {
        uint64_t next = show_due(0);                           // (frame interpolation's held images whose time came)
        if (next && next < now_ns() + 3000000) {              // (due in 3 ms: what's recorded goes to the GPU first)
            AcquireSRWLockExclusive(&g_lk);
            render_flush();
            ReleaseSRWLockExclusive(&g_lk);
        }
        AcquireSRWLockExclusive(&g_qlk);
        while (g_done == g_pushed) {
            if (!next) { SleepConditionVariableSRW(&g_qwork, &g_qlk, INFINITE, 0); continue; }
            uint64_t t = now_ns();
            if (next <= t + 2000000) break;                    // (the last 2 ms: pace_until's precise timer)
            SleepConditionVariableSRW(&g_qwork, &g_qlk, (DWORD)((next - t - 2000000) / 1000000), 0);
            break;
        }
        if (g_done == g_pushed) { ReleaseSRWLockExclusive(&g_qlk); if (next) pace_until(next); continue; }
        Item it = g_q[g_done % QN];
        ReleaseSRWLockExclusive(&g_qlk);
        uint64_t t0 = now_ns();
        if (it.present) run_present(it.tex, it.frame); else run_execute(it.handle);
        g_busy_ns += now_ns() - t0;
        AcquireSRWLockExclusive(&g_qlk);
        if (g_early) g_early = 0;                              // (a present that counted as done before its in-betweens)
        else g_done++;                                         // (the slot is free only now: push waits for it)
        WakeAllConditionVariable(&g_qdone);
        ReleaseSRWLockExclusive(&g_qlk);
    }
    return 0;
}
// KOPPILE_SAMPLE=<file> (research): samples the render thread's instruction pointer every ~0.5 ms while a replay runs,
// and every 10 s writes "<module> <offset in hex> <count>" lines to <file> (exe offsets resolve with nm)
static DWORD WINAPI sampler_main(void *th) {
    const char *path = getenv("KOPPILE_SAMPLE");
    enum { N = 1 << 16 };
    static struct { uint64_t pc; uint32_t n; } tab[N];
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    ULONGLONG last = GetTickCount64();
    for (;;) {
        LARGE_INTEGER due = {.QuadPart = -5000};
        SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
        WaitForSingleObject(timer, INFINITE);
        if (g_interp_replaying && SuspendThread(th) != (DWORD)-1) {
            CONTEXT c = {.ContextFlags = CONTEXT_CONTROL};
            uint64_t pc = GetThreadContext(th, &c) ? c.Rip : 0;
            ResumeThread(th);
            for (uint32_t h = (uint32_t)(pc >> 2) * 2654435761u >> 16, k = 0; pc && k < N; h = (h + 1) & (N - 1), k++)
                if (!tab[h].pc || tab[h].pc == pc) { tab[h].pc = pc, tab[h].n++; break; }
        }
        if (GetTickCount64() - last < 10000) continue;
        last = GetTickCount64();
        FILE *f = fopen(path, "w");
        if (!f) continue;
        for (uint32_t i = 0; i < N; i++) {
            if (!tab[i].pc) continue;
            HMODULE m = NULL;
            char name[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)tab[i].pc, &m))
                GetModuleFileNameA(m, name, sizeof name);
            const char *b = strrchr(name, '\\');
            fprintf(f, "%s %llx %u\n", b ? b + 1 : name, (unsigned long long)(tab[i].pc - (uint64_t)(uintptr_t)m), tab[i].n);
        }
        fclose(f);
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
            HANDLE th = on ? CreateThread(NULL, 0, render_main, NULL, 0, NULL) : NULL;
            if (th && getenv("KOPPILE_SAMPLE")) CloseHandle(CreateThread(NULL, 0, sampler_main, th, 0, NULL));   // (keeps th)
            else if (th) CloseHandle(th);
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
uint64_t g_present_items[2];   // the queue numbers of the last two presents (KOPPILE_WAIT_LOG)
static double g_gwait_ms[2];   // the game thread's waits for the render thread since the last [pace] line: fences, presents
static volatile int g_glate_n; static volatile double g_glate_ms;   // the game's late frames since then, and by how much (backend_present)
double g_gwait_total_ms;      // (all of them: interp.c's game-clock guard)
static int g_gwait_kind;       // (1 while backend_present waits)
int backend_wait(uint64_t seq, uint64_t timeout_ns) {
    AcquireSRWLockExclusive(&g_qlk);
    int r = g_done >= seq ? 0 : 1;
    uint64_t w0 = r ? now_ns() : 0;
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
    if (w0) g_gwait_ms[g_gwait_kind] += (now_ns() - w0) / 1e6, g_gwait_total_ms += (now_ns() - w0) / 1e6;
    {   // KOPPILE_WAIT_LOG=<n> (research): the first n waits over 2 ms, with the fence's place among the presents
        static long left = -1;
        if (left < 0) left = getenv("KOPPILE_WAIT_LOG") ? atol(getenv("KOPPILE_WAIT_LOG")) : 0;
        extern uint64_t g_present_items[2];
        if (w0 && left > 0 && now_ns() - w0 > 2000000 && g_presents > 3000) {
            left--;
            LOG("[wait] %s waited %.1f ms for item %llu (done %llu at the start, pushed %llu; the last presents items %llu, %llu)\n",
                g_gwait_kind ? "present" : "fence", (now_ns() - w0) / 1e6, (unsigned long long)seq, (unsigned long long)(r ? seq : 0),
                (unsigned long long)g_pushed, (unsigned long long)g_present_items[1], (unsigned long long)g_present_items[0]);
        }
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
volatile uint64_t g_game_frames;   // presents the game has made (its thread): interp_replays_allowed, the F7 overlay

// interp.c: the game in its 30 FPS mode (its lateness is counted against 30, not 60)
bool pace_is_slow(void) { return g_present_interval * 60 / g_pace_hz >= 2; }

// Sleeps the render thread until `at` (now_ns's clock): frame interpolation's images go out on their slots. The
// sleep counts as waiting, not work (rq_render_cpu_ns: interp.c's budget).
void pace_until(uint64_t at) {
    static HANDLE timer;
    if (!timer) timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    uint64_t t0 = now_ns();
    if (at <= t0 || at - t0 > 200000000ull || !timer) return;   // (over 200 ms: a clock mix-up, don't hang)
    LARGE_INTEGER due = {.QuadPart = -(LONGLONG)((at - t0) / 100)};
    SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
    WaitForSingleObject(timer, INFINITE);
    g_sleep_ns += now_ns() - t0;
}

#define MAX_MIDS 5                 // (a 30 fps game on a 180 Hz display: 5 in-betweens)
static int g_mid_cap = MAX_MIDS, g_win_made, g_win_n[MAX_MIDS + 1], g_ratio;   // g_win_n: the window's frames by count made   // g_ratio: display / game when a whole multiple, else 0   // (the pacing's own try/backoff, below; g_win_made: the most in-betweens in its window)

// Present intervals (KOPPILE_INTERP_LOG period): the median and the 99th percentile of the gaps between images handed
// to the window, the proof of even pacing.
void pace_note_present(void) {
    static uint64_t last, t0;
    static float gaps[4096];
    static int n;
    uint64_t t = now_ns();
    if (last && n < 4096) gaps[n++] = (float)((t - last) / 1e6);
    last = t;
    if (!t0) t0 = t;
    if (t - t0 < 10000000000ull || n < 16) return;
    for (int i = 1; i < n; i++) {                              // (insertion sort: a few hundred values every 10 s)
        float v = gaps[i];
        int j = i;
        for (; j > 0 && gaps[j - 1] > v; j--) gaps[j] = gaps[j - 1];
        gaps[j] = v;
    }
    float med = gaps[n / 2], p99 = gaps[n * 99 / 100], mx = gaps[n - 1];
    double gfx_true_p99x(void);   // gfx.c: the screen's own gaps in this window (0: unknown)
    double scr = gfx_true_p99x();
    extern double g_lag_ms, rep_ns, rep1_ns, g_extra_ms;
    extern int g_lag_n;
    LOG("[pace] %d images in %.1f s: gap median %.2f ms, p99 %.2f ms (%.2fx), max %.2f ms | render thread %.1f ms behind the "
        "game's presents, a replay %.1f ms (the first %.1f), latency a game frame + %.1f ms | the game waited for it %.0f ms (fences) + %.0f ms "
        "(presents)\n", n + 1, (t - t0) / 1e9, med, p99, med > 0 ? p99 / med : 0, mx, g_lag_n ? g_lag_ms / g_lag_n : 0,
        rep_ns / 1e6, rep1_ns / 1e6, g_extra_ms, g_gwait_ms[0], g_gwait_ms[1]);
    if (scr > 0) LOG("[pace]   on screen: p99 %.2fx\n", scr);
    double waited = g_gwait_ms[0] + g_gwait_ms[1], late_ms = g_glate_ms;
    int late_n = g_glate_n;
    g_glate_n = 0, g_glate_ms = 0;
    g_gwait_ms[0] = g_gwait_ms[1] = 0;
    g_lag_ms = 0, g_lag_n = 0;
    n = 0, t0 = t;
    // Try/backoff on the pacing itself: a window over 1.6x (images late in clumps: the GPU or the render thread busier
    // than the budget's estimate; 180 Hz with 5 in-betweens: 2.5x) takes one in-between off; one more is tried after
    // 20 s clean (the next count that changes anything: 180 Hz takes 1, 2 or 5), and after each failed try the wait
    // doubles, up to 480 s.
    static int clean, wait_s = 20, tried;
    // A try's first window isn't judged: the budget steps up only after 2 s, so part of it is at the old count, and
    // that step read as uneven (Mission stage 1: 3 tried, 2.08x from the ramp's 16.7 ms gaps, max gap 19 ms, backed
    // off). (Skipping every window where the budget's count changed skipped them all at 144 Hz.)
    // A try counts from the window in which its count was first made (the game-clock guard can hold the budget at
    // 2 for a whole window after a try: the next one then mixed 2 and 5, read 2.4x by construction, and backed off).
    static int fresh;
    int was_fresh = fresh;
    if (fresh) fresh = g_win_made >= g_mid_cap || fresh >= 3 ? 0 : fresh + 1, LOG("[pace] a try's window, its count still ramping: not judged\n");
    // Uneven only when the screen shows it too (when the driver tells): at 180 Hz with 5 in-betweens in exclusive
    // fullscreen the hand-offs read 2.7x while the screen showed 178 a second at 1.27x (the swapchain's queue takes up
    // hand-off jitter); the reverse (even hand-offs, an uneven screen) is the desktop compositor's, not the pacing's.
    // At a whole multiple a window whose count changed (the budget or the game-clock guard stepped it down for a while:
    // 2 and 5 mixed read 2-2.5x by construction) isn't judged: they handle that themselves, and judging it backed 5 off
    // for 20-40 s more. (At 144 Hz the count moves every frame: judged as before.)
    int win_all = 0, win_short = 0;   // (one frame planning fewer at a lag spike isn't a change: 10% of them is)
    for (int i = 1; i <= MAX_MIDS; i++) win_all += g_win_n[i], win_short += i < g_win_made ? g_win_n[i] : 0;
    // The game's own frames uneven while it hardly waited for the render thread (under half its lateness, the clock guard's
    // test in interp.c): its hitches, which fewer in-betweens don't fix (after the load into Mission stage 1 a 3.1x window
    // with 58 ms waited took 2 down to 1, then 40 s at 60 a second).
    // A borderline window (the screen at 1.6-2x) backs off only when the one before was uneven too: one 1.65x window
    // between 1.3x ones took 5 to 2 for 20 s (Mission stage 1 at 180).
    static int strike;
    bool uneven = g_win_made > 0 && med > 0 && p99 / med > 1.6 && (scr <= 0 || scr > 1.6) && mx < 50;   // (a gap over 50 ms: a load or a hitch)
    if (!uneven) strike = 0;
    // A load (a gap over 500 ms) starts a new scene: what the title or a menu earned doesn't carry into it (backoffs there
    // left Mission stage 1 at 2 in-betweens, climbing a step per 20 s, until 25 s into play), and the next two windows
    // aren't judged: the level streams in (4.7-6x in every Mission stage 1 run at 180, the game waiting too), then settles
    static int settle;
    if (mx > 500) {
        settle = 2, strike = 0, wait_s = 20, tried = 0;   // (a wait doubled on the title made Mission stage 1 wait 40 s too)
        if (g_mid_cap < MAX_MIDS) g_mid_cap = MAX_MIDS, clean = 0, fresh = 1;
        LOG("[pace] a load: %d in-betweens at most, the next 2 windows not judged\n", g_mid_cap);
    } else if (was_fresh) strike = 0, settle -= settle > 0;
    else if (settle > 0) settle--, strike = 0, LOG("[pace] settling after a load: not judged\n");
    // (only while the cap is mostly met: a third or more of the frames under it is the budget failing to sustain it, judged;
    // without the cassette 145-256 of ~298 frames fell short at 180 and 5 stayed tried at 3-3.8x for minutes)
    else if (g_ratio && win_short * 10 > win_all && win_short * 3 < win_all) strike = 0, LOG("[pace] the window's count changed (%d of %d frames under %d): not judged\n", win_short, win_all, g_win_made);
    else if (uneven && late_n >= 3 && waited < late_ms * 0.5)
        strike = 0, LOG("[pace] the game's own frames hitched (%d late, %.0f ms over; it waited %.0f ms for the render thread): not judged\n", late_n, late_ms, waited);
    else if (uneven && scr > 0 && scr <= 2.0 && !strike++) LOG("[pace] uneven once (screen %.2fx): judged if the next window is too\n", scr);
    else if (uneven) {
        strike = 0;
        if (tried) wait_s = wait_s * 2 > 480 ? 480 : wait_s * 2;
        // the window's most, one usable count down (it took the last frame's count: a 5 tried and failed at 180 Hz
        // dropped to 1, 60 a second, when that frame happened to make 2)
        g_mid_cap = g_win_made - 1, clean = tried = 0;
        while (g_mid_cap > 0 && g_ratio && g_ratio % (g_mid_cap + 1)) g_mid_cap--;
        LOG("[pace] uneven with %d in-betweens: %d at most now, one more tried in %d s\n", g_win_made, g_mid_cap, wait_s);
    } else if (g_mid_cap < MAX_MIDS && (clean += 10) >= wait_s) {
        do g_mid_cap++; while (g_mid_cap < MAX_MIDS && g_ratio && g_ratio % (g_mid_cap + 1));
        clean = 0, tried = 1, fresh = 1;
        LOG("[pace] trying %d in-betweens at most\n", g_mid_cap);
    } else tried = 0;
    g_win_made = 0, memset(g_win_n, 0, sizeof g_win_n);
}

// Images waiting for their time (frame interpolation): held copies (vk.c render_hold / render_interp), shown in order by
// the render thread between queue items, so it draws the next frame's lists meanwhile.
static struct { int slot; uint64_t at; } g_pend[16];
double g_lag_ms, rep_ns = 5e6, rep1_ns = 5e6, g_extra_ms;   // the render thread reaching a present after the game made it; one replay's time
int g_lag_n;
static int g_npend;
static void show_first(void) {
    static long trace = -1, from;   // KOPPILE_PACE_TRACE=<n>: log the first n shows (slot, how late, queue length)
    if (trace < 0) trace = getenv("KOPPILE_PACE_TRACE") ? atol(getenv("KOPPILE_PACE_TRACE")) : 0;
    if (!from) from = getenv("KOPPILE_PACE_TRACE_FROM") ? atol(getenv("KOPPILE_PACE_TRACE_FROM")) : 3000;   // (after that present)
    if (trace > 0 && (long)g_presents > from) {
        trace--;
        LOG("[pace] show slot %d: %+.2f ms late, %d waiting, queue %llu items, present %llu\n", g_pend[0].slot,
            ((double)now_ns() - (double)g_pend[0].at) / 1e6, g_npend, (unsigned long long)(g_pushed - g_done),
            (unsigned long long)g_presents);
    }
    pace_until(g_pend[0].at);
    pace_note_present();
    render_show(g_pend[0].slot);
    memmove(g_pend, g_pend + 1, --g_npend * sizeof g_pend[0]);
}
// (render thread) shows those due (all: every one, in order, waiting for each one's time); returns the next one's time
static uint64_t show_due(int all) {
    if (!g_npend) return 0;
    AcquireSRWLockExclusive(&g_lk);
    while (g_npend && (all || g_pend[0].at <= now_ns() + 500000)) show_first();
    ReleaseSRWLockExclusive(&g_lk);
    return g_npend ? g_pend[0].at : 0;
}
// (vk.c, between the lists of a replay, g_lk held) a held image due now goes out: a replay takes up to 10 ms
int pace_due(void) { return g_npend && g_pend[0].at <= now_ns() + 500000; }
void pace_poll(void) {
    while (g_npend && g_pend[0].at <= now_ns() + 500000) show_first();
}
static void pend(int slot, uint64_t at) {   // (g_lk held) 13 waiting at most (3/4 of a frame of latency at 180: ~11): vk.c holds 20 images (6 written a frame)
    if (slot < 0) return;
    if (g_npend >= 13) show_first();
    g_pend[g_npend].slot = slot, g_pend[g_npend].at = at, g_npend++;
}
// (vk.c render_interp, g_lk held) an in-between is ready: queued at once, so it can go out during the next replay
// (queued after all of them, the first of 3 at 120 Hz was ~5 ms late: its slot comes before the third replay ends)
void pace_pend(int slot, uint64_t at) { pend(slot, at); }

// Frame interpolation at this present (render thread, after the frame's lists, g_lk held): how many in-betweens the
// display and the budget allow, and when each image goes to the window: one game frame behind the game's present (s),
// the in-betweens at s + m D/(n+1) and the frame's own image at s + D. (Not LAS's adaptive latency: learnt from when
// the render thread reaches a present, it grew while the render thread slept for its slots: 79 ms, the game dragged to
// 16 a second.) Returns false when the frame's own image goes at once (no texture to hold). KOPPILE_INTERP_HZ=<hz>:
// that refresh rate.
static uint64_t g_own_at;          // (not a whole multiple) the vsync the frame's own image goes on
// images a second aimed at with in-betweens (the F7 overlay's target; 0: just the game's own frames)
volatile int g_image_hz;
static bool interp_present(NvnTexture *tex, uint64_t frame, bool blend) {
    static double hz_env = -1;
    if (hz_env < 0) hz_env = getenv("KOPPILE_INTERP_HZ") ? atof(getenv("KOPPILE_INTERP_HZ")) : 0;
    double hz = hz_env > 0 ? hz_env : gfx_refresh_hz();
    double game_hz = (double)g_pace_hz / g_present_interval, D = 1e9 / game_hz;
    int ratio = (int)lround(hz / game_hz), whole = fabs(ratio * game_hz - hz) < 0.02 * hz;
    // a whole multiple: ratio - 1 (120 Hz at 30: 3); otherwise one on every vsync (144 Hz at 30: 4.8 a frame, so 5)
    int want = whole ? ratio - 1 : (int)ceil(hz / game_hz - 1e-6);
    g_ratio = whole ? ratio : 0;
    g_image_hz = (int)lround(fmin(hz, game_hz * (want + 1)));   // (before the backoff's cap: the F7's target stays the aim)
    if (want > g_mid_cap) want = g_mid_cap;
    int allowed = want < 1 ? 0 : interp_gpu_allowed(want, D / 1e6, g_ratio);
    static int said_want = -1, said_allowed = -1;
    if (want != said_want || allowed != said_allowed)
        LOG("[interp] %.2f Hz display, the game at %.0f: %d in-between(s) a frame wanted, %d allowed\n", hz, game_hz, want,
            allowed), said_want = want, said_allowed = allowed;
    for (int m = allowed; m < want; m++) interp_note_no_gpu();
    uint64_t s = interp_stamp_of(frame), now = now_ns();
    int own = s ? render_hold(tex) : -1;
    if (own < 0) return false;
    int made = 0, slots[MAX_MIDS];
    InterpShot shots[MAX_MIDS];
    bool own_shown = true;
    if (allowed >= 1 && blend && interp_replays_allowed(frame, g_game_frames, now)) {
        // n: the most in-betweens whose slots the replays reach, and on a display a whole multiple of the game (60,
        // 120, 180, 240 Hz) n + 1 divides it, so every image is on a vsync. E: extra latency for all the images
        // (theirs and the frame's own, so the spacing stays even) when the render thread reaches the present too late
        // for the first slot (the Story area: 15 ms behind, still drawing the frame's lists); up to half a game frame,
        // up at once, down after 2 s with room. (Skipping a slot instead left gaps of 22 and 11 ms.)
        static double lag = -1, E;
        static int calm;
        double now_lag = (double)now - (double)s;
        lag = lag < 0 ? now_lag : lag + (now_lag - lag) * 0.05;
        g_lag_ms += now_lag / 1e6, g_lag_n++;
        int n = allowed, k = 0;
        bool even = whole;   // in-betweens evenly spaced in the frame (not on the vsync grid below)
        double needE = 0, r = rep_ns * 1.2, look = lag + 1e6;   // (smoothed: a spike makes one image a little late, not gone)
        // The first in-between costs its own time (it records the cassette: ~4 ms, the others ~0.5), planned as such,
        // and a whole multiple may take up to 3/4 of a game frame: at 180 Hz with 5 the render thread reaches the
        // present ~16.6 ms late, so the first slot needs ~17-18 ms, over the half frame (the cap left it ~1 ms short:
        // the late images were slot 1's, and the odd 1.7-3x window backed 5 off to 2).
        double r1 = rep1_ns * 1.2, capE = D * 3 / 4;
        if (whole)
            for (; n >= 1; n--) {
                if (ratio % (n + 1)) continue;
                needE = 0;
                for (int m = 1; m <= n; m++) needE = fmax(needE, look + r1 + r * (m - 1) - D * m / (n + 1));
                if (needE <= capE) break;
            }
        else   // not a whole multiple: every k-th vsync, k as small as the budget allows (144 Hz: 1, else 2 = 72 a second)
            for (n = 0, k = 1; k * 1e9 / hz < D; k++) {
                int c = (int)ceil(D / (k * 1e9 / hz) - 1e-6);
                if (c > allowed) continue;
                needE = 0;
                // (the window's first vsync can be right at its start: the m-th is only (m - 1) Pk in)
                for (int m = 1; m <= c; m++) needE = fmax(needE, look + r1 + r * (m - 1) - k * 1e9 / hz * (m - 1));
                if (needE <= D / 2) { n = c; break; }
            }
        if (!whole && n < 1)   // no grid fits the budget (144 Hz needs 2 a frame, the budget allowed 1): spaced evenly,
            for (n = allowed, even = true; n >= 1; n--) {   // each on the vsync after its time (60 a second, not 30)
                needE = 0;
                for (int m = 1; m <= n; m++) needE = fmax(needE, look + r1 + r * (m - 1) - D * m / (n + 1));
                if (needE <= D / 2) break;
            }
        if (n >= 1) {
            if (needE > E) E = needE + 1e6, calm = 0;
            else if (needE < E - 3e6 && ++calm > 120) E = needE + 1e6, calm = 0;
        }
        if (even || n < 1)
            for (int m = 1; m <= n; m++) shots[m - 1] = (InterpShot){s + (uint64_t)(E + D * m / (n + 1)), (float)m / (float)(n + 1)};
        else {
            // images on a fixed grid of vsyncs (g0 + j Pk), each blended at its own place in the frame's window (a, a + D];
            // each grid point used once (jlast), so windows that drift a little neither skip nor repeat a vsync. The
            // frame's own image only when a point falls on a + D (otherwise its next point is an in-between already).
            static double g0, tl;
            static long long jlast;
            static int gk;
            double Pk = k * 1e9 / hz, a = (double)s + E;
            tl = tl && fabs(a - (tl + D)) < D / 4 ? tl + D + (a - tl - D) * 0.1 : a;   // (the window: smoothed s + E)
            if (k != gk || !g0 || tl - g0 - (double)jlast * Pk > 2 * D) g0 = tl, jlast = 0, gk = k;
            int c = 0;
            own_shown = false;
            for (long long j = jlast + 1; g0 + j * Pk <= tl + D + 5e5; j++) {
                double g = g0 + j * Pk, t = (g - tl) / D;
                jlast = j;
                if (g >= tl + D - 5e5) { own_shown = true, g_own_at = (uint64_t)g; break; }
                if (c < n) shots[c++] = (InterpShot){(uint64_t)g, (float)fmax(t, 0.0)};
            }
            n = c;
        }
        uint64_t t0 = now_ns();
        if (n > 0 && threaded() && render_tape_ok()) present_done_early();
        made = n > 0 ? render_interp(tex, own, shots, n, slots) : 0;
        extern double g_first_rep_ms;   // vk.c
        if (made) rep1_ns += (g_first_rep_ms * 1e6 - rep1_ns) * 0.1;
        if (made > 1) rep_ns += (((double)(now_ns() - t0) - g_first_rep_ms * 1e6) / (made - 1) - rep_ns) * 0.1;
        g_extra_ms = E / 1e6;
        int n0 = whole ? allowed : n;   // (not whole: 4 or 5 a frame at 144 is the grid, not lateness)
        while (whole && n0 > 1 && ratio % (n0 + 1)) n0--;
        for (int m = n; m < n0; m++) interp_note_late();      // (the stats line's "late": fewer than the budget allowed)
    }
    (void)slots;   // (each in-between was queued by render_interp as soon as its replay was done: pace_pend)
    if (own_shown) pend(own, g_own_at ? g_own_at : s + (uint64_t)(D + g_extra_ms * 1e6));
    g_own_at = 0;
    interp_note_images(made);
    if (made > g_win_made) g_win_made = made;   // (the most in this [pace] window: the backoff's)
    if (made > 0 && made <= MAX_MIDS) g_win_n[made]++;
    return true;
}

static void run_present(NvnTexture *tex, uint64_t frame) {
    AcquireSRWLockExclusive(&g_lk);
    bool held = false;
    {   // frame interpolation (interp.c): the frame's draws matched with the previous frame's, and its in-betweens
        int want = interp_wanted();
        bool blend = interp_frame_end(want != INTERP_OFF);
        if (want == INTERP_ON) held = interp_present(tex, frame, blend);
        else g_image_hz = 0;
        if (want != INTERP_ON) while (g_npend) show_first();                     // (turned off: what waits goes first)
        if (held && !threaded()) while (g_npend) show_first();   // (no render thread: this thread waits for them)
        interp_frame_rotate();
        if (want != INTERP_OFF) interp_log_stats();
    }
    render_geo_next();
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
    if (!held) pace_note_present(), render_present(tex);
    ReleaseSRWLockExclusive(&g_lk);
}

void backend_present(NvnTexture *tex, uint32_t guest_tex, int interval) {
    if (g_swap) interval = g_swap;
    g_present_interval = interval < 1 ? 1 : interval;
    if (threaded()) {                                          // one frame in flight: wait for the one before this
        // (frame interpolation shows a frame's own image a game frame later: two in flight, or the game waits for it)
        static uint64_t prev, prev2;
        uint64_t f = ++g_game_frames, t = now_ns();
        {   // the game's own late frames this [pace] window (over 1.35x its interval, under 200 ms: not a load)
            static uint64_t last;
            double gap = last ? (t - last) / 1e6 : 0, want = g_present_interval * 1000.0 / g_pace_hz;
            if (gap > want * 1.35 && gap < 200) g_glate_n++, g_glate_ms += gap - want;
            last = t;
        }
        interp_stamp(f, t, t);
        uint64_t n = push((Item){.tex = tex, .present = 1, .frame = f});
        g_present_items[1] = g_present_items[0], g_present_items[0] = n;
        g_gwait_kind = 1;
        backend_wait(interp_wanted() == INTERP_ON ? prev2 : prev, ~0ull);
        g_gwait_kind = 0;
        prev2 = prev, prev = n;
    } else run_present(tex, ++g_game_frames);
    // the F1 menu (or the window losing focus) pauses the game: this thread (the game's, presenting) shows the last
    // frame until it closes
    if (ui_open() || gfx_pause_unfocused()) {
        uint64_t k = 0;
        LOG(ui_open() ? "[menu] game paused\n" : "[menu] game paused: the window lost focus\n");
        if (threaded()) backend_wait(backend_seq(), ~0ull);       // (this frame drawn first, then shown under the menu)
        for (; ui_open() || gfx_pause_unfocused(); k++) {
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
