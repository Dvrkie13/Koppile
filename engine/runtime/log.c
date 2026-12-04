// Copyright (c) 2026 Koppile contributors (MIT).
// The log: callers append to a memory buffer; a background thread writes it out, so a slow (spinning) disk never
// stalls a game thread. KOPPILE_LOG_FILE names the file (default koppile_engine.log next to the working dir);
// lines also go to stderr when KOPPILE_LOG_STDERR=1.
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "rt.h"

#define LOG_CAP (1 << 20)
static char g_buf[LOG_CAP];
static size_t g_len;
static SRWLOCK g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_cv = CONDITION_VARIABLE_INIT;
static HANDLE g_thread;
static FILE *g_file;
static int g_stderr = -1;
static volatile LONG g_dropped;

static DWORD WINAPI log_thread(void *arg) {
    (void)arg;
    static char out[LOG_CAP];
    for (;;) {
        AcquireSRWLockExclusive(&g_lock);
        while (g_len == 0) SleepConditionVariableSRW(&g_cv, &g_lock, INFINITE, 0);
        size_t n = g_len;
        memcpy(out, g_buf, n);
        g_len = 0;
        ReleaseSRWLockExclusive(&g_lock);
        if (g_file) { fwrite(out, 1, n, g_file); fflush(g_file); }
    }
    return 0;
}

static void log_start(void) {
    const char *path = getenv("KOPPILE_LOG_FILE");
    g_file = fopen(path && *path ? path : "koppile_engine.log", "w");
    const char *e = getenv("KOPPILE_LOG_STDERR");
    g_stderr = e && *e == '1';
    g_thread = CreateThread(NULL, 0, log_thread, NULL, 0, NULL);
}

void rt_log(const char *fmt, ...) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    BOOL pending;
    if (InitOnceBeginInitialize(&once, 0, &pending, NULL) && pending) {
        log_start();
        InitOnceComplete(&once, 0, NULL);
    }
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof line) n = sizeof line - 1;
    if (g_stderr) fwrite(line, 1, (size_t)n, stderr);
    AcquireSRWLockExclusive(&g_lock);
    if (g_len + (size_t)n <= LOG_CAP) {
        memcpy(g_buf + g_len, line, (size_t)n);
        g_len += (size_t)n;
    } else {
        InterlockedIncrement(&g_dropped);
    }
    ReleaseSRWLockExclusive(&g_lock);
    WakeConditionVariable(&g_cv);
}

void rt_log_flush(void) {   // (only at exit or on a fatal error: waits for the writer)
    for (int i = 0; i < 200; i++) {
        AcquireSRWLockShared(&g_lock);
        size_t n = g_len;
        ReleaseSRWLockShared(&g_lock);
        if (!n) break;
        Sleep(5);
    }
    if (g_file) fflush(g_file);
}
