// Copyright (c) 2026 Koppile contributors (MIT).
// time:u / time:a / time:s: the PC's clock and time zone. The steady clock counts from the system counter (rt_cntvct);
// the system clocks are "the steady clock plus an offset" that gives the PC's current time, and the time zone is the
// PC's local zone. Command numbers and the layouts (clock contexts, calendar time, the shared clock memory) are the
// public Horizon interfaces (switchbrew-level facts). Commands not listed are logged once and answered with success.
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ipc.h"

static const uint8_t g_clock_id[16] = "KoppileSteadyClk";   // the steady clock's source id (any constant)

static int64_t steady_seconds(void) { return (int64_t)(rt_cntvct() / rt_cntfrq()); }
// KOPPILE_TIME_OFFSET=<seconds> moves the game's clock (tests: the title's lighting follows the time of day)
static int64_t posix_now(void) {
    const char *o = getenv("KOPPILE_TIME_OFFSET");
    return (int64_t)time(NULL) + (o ? strtoll(o, NULL, 10) : 0);
}

// a SystemClockContext: offset, then the steady time point it was taken at (time point, clock id)
static void clock_context(uint8_t out[0x20]) {
    int64_t steady = steady_seconds(), offset = posix_now() - steady;
    memcpy(out, &offset, 8);
    memcpy(out + 8, &steady, 8);
    memcpy(out + 16, g_clock_id, 16);
}
static void out_bytes(IpcCtx *x, const uint8_t *p, int n) {
    for (int i = 0; i < n; i += 4) { uint32_t w = 0; memcpy(&w, p + i, n - i < 4 ? n - i : 4); ipc_out32(x, w); }
}

// ---------------------------------------------------------------- the shared clock memory (0x1000 bytes)
// Three lock-free contexts, each {u32 counter; T value[2]} (the reader picks value[counter & 1]): the steady clock
// (internal offset in ns, clock id) at 0x00, the local system clock at 0x38 and the network system clock at 0x80.
static void time_shmem_fill(uint32_t addr) {
    uint8_t *m = rt_mem + addr;
    memset(m, 0, 0x1000);
    uint8_t steady[0x18] = {0};                                // internal offset 0: steady time = the system counter
    memcpy(steady + 8, g_clock_id, 16);
    memcpy(m + 0x08, steady, 0x18); memcpy(m + 0x20, steady, 0x18);
    uint8_t ctx[0x20];
    clock_context(ctx);
    memcpy(m + 0x40, ctx, 0x20); memcpy(m + 0x60, ctx, 0x20);   // local system clock
    memcpy(m + 0x88, ctx, 0x20); memcpy(m + 0xA8, ctx, 0x20);   // network system clock
}

// ---------------------------------------------------------------- ISystemClock / ISteadyClock
static void system_clock_dispatch(IpcCtx *x) {
    uint8_t ctx[0x20];
    switch (x->cmd) {
    case 0: ipc_out64(x, (uint64_t)posix_now()); return;     // GetCurrentTime
    case 1: case 3: return;                                  // SetCurrentTime / SetSystemClockContext: ignored
    case 2: clock_context(ctx); out_bytes(x, ctx, 0x20); return;   // GetSystemClockContext
    case 4: {                                                // GetOperationEventReadableHandle
        uint32_t r, w;
        kevent_create(&r, &w);
        ipc_out_copy(x, r);
        return;
    }
    default: x->unhandled = 1;
    }
}
static const Interface system_clock_iface = {"time ISystemClock", system_clock_dispatch};

static void steady_clock_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: {                                                // GetCurrentTimePoint: seconds, clock id
        uint8_t tp[0x18];
        int64_t s = steady_seconds();
        memcpy(tp, &s, 8);
        memcpy(tp + 8, g_clock_id, 16);
        out_bytes(x, tp, 0x18);
        return;
    }
    case 2: case 200: ipc_out64(x, 0); return;               // GetTestOffset / GetInternalOffset
    case 100: ipc_out64(x, (uint64_t)posix_now()); return;   // GetRtcValue
    default: x->unhandled = 1;
    }
}
static const Interface steady_clock_iface = {"time ISteadyClock", steady_clock_dispatch};

// ---------------------------------------------------------------- ITimeZoneService (the PC's local zone)
static void out_calendar(IpcCtx *x, int64_t posix) {        // CalendarTime (8) + CalendarAdditionalInfo (0x18)
    __time64_t t = posix;
    struct tm tm;
    if (_localtime64_s(&tm, &t)) memset(&tm, 0, sizeof tm);
    uint8_t ct[8] = {0}, info[0x18] = {0};
    uint16_t year = (uint16_t)(tm.tm_year + 1900);
    memcpy(ct, &year, 2);
    ct[2] = (uint8_t)(tm.tm_mon + 1); ct[3] = (uint8_t)tm.tm_mday;
    ct[4] = (uint8_t)tm.tm_hour; ct[5] = (uint8_t)tm.tm_min; ct[6] = (uint8_t)tm.tm_sec;
    uint32_t wday = (uint32_t)tm.tm_wday, yday = (uint32_t)tm.tm_yday, dst = tm.tm_isdst > 0;
    int32_t utc_offset = (int32_t)(_mkgmtime64(&tm) - t);
    memcpy(info, &wday, 4);
    memcpy(info + 4, &yday, 4);
    memcpy(info + 8, "LOCAL", 5);                            // the zone's abbreviation (8 bytes)
    memcpy(info + 16, &dst, 4);
    memcpy(info + 20, &utc_offset, 4);
    out_bytes(x, ct, 8);
    out_bytes(x, info, 0x18);
}
static void out_posix(IpcCtx *x) {                            // ToPosixTime(WithMyRule)(CalendarTime) -> C buffer
    uint8_t ct[8];
    for (int i = 0; i < 2; i++) { uint32_t w = ipc_in32(x, (uint32_t)i * 4); memcpy(ct + i * 4, &w, 4); }
    struct tm tm = {0};
    uint16_t year;
    memcpy(&year, ct, 2);
    tm.tm_year = year - 1900; tm.tm_mon = ct[2] - 1; tm.tm_mday = ct[3];
    tm.tm_hour = ct[4]; tm.tm_min = ct[5]; tm.tm_sec = ct[6]; tm.tm_isdst = -1;
    int64_t p = (int64_t)_mktime64(&tm);
    IpcBuf *b = x->nc && x->cbuf[0].size ? &x->cbuf[0] : x->nb && x->b[0].size ? &x->b[0] : NULL;
    uint32_t n = 0;
    if (b && b->addr && b->size >= 8 && p != -1) { memcpy(rt_mem + b->addr, &p, 8); n = 1; }
    ipc_out32(x, n);
}
static void time_zone_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: {                                                // GetDeviceLocationName (0x24 bytes)
        uint8_t name[0x24] = "Local";
        out_bytes(x, name, 0x24);
        return;
    }
    case 1: return;                                          // SetDeviceLocationName
    case 2: ipc_out32(x, 1); return;                         // GetTotalLocationNameCount
    case 4: {                                                // LoadTimeZoneRule(name) -> B: our rule is the PC's
        IpcBuf *b = x->nb && x->b[0].size ? &x->b[0] : x->nc ? &x->cbuf[0] : NULL;
        if (b && b->addr) memset(rt_mem + b->addr, 0, b->size);
        return;
    }
    case 100: case 101: out_calendar(x, (int64_t)ipc_in64(x, 0)); return;   // ToCalendarTime(WithMyRule)
    case 200: case 201: out_posix(x); return;                // ToPosixTime(WithMyRule)
    default: x->unhandled = 1;
    }
}
static const Interface time_zone_iface = {"time ITimeZoneService", time_zone_dispatch};

// ---------------------------------------------------------------- time:u / time:a / time:s
static void time_dispatch(IpcCtx *x) {
    static uint32_t shmem;
    switch (x->cmd) {
    case 0: case 1: case 4: case 5:                          // user / network / local / ephemeral network clock
        ipc_out_object(x, &system_clock_iface, NULL);
        return;
    case 2: ipc_out_object(x, &steady_clock_iface, NULL); return;   // GetStandardSteadyClock
    case 3: ipc_out_object(x, &time_zone_iface, NULL); return;      // GetTimeZoneService
    case 20:                                                 // GetSharedMemoryNativeHandle
        kernel_lock();
        if (!shmem) shmem = kshmem_create_ex(0x1000, time_shmem_fill);
        kernel_unlock();
        ipc_out_copy(x, shmem);
        return;
    case 100: case 101: ipc_out32(x, 0); return;             // automatic correction: off
    default: x->unhandled = 1;
    }
}
const Interface time_iface = {"time", time_dispatch};
