// Copyright (c) 2026 Koppile contributors (MIT).
// vi (displays and layers) and nvdrv (the GPU driver), as far as booting needs them. M2 only answers what the game
// asks while it starts; presenting frames is M3's job (our own renderer replaces this path). Command numbers, ioctl
// numbers and the native-window parcel layout are public Horizon interface facts (switchbrew-level).
#include <string.h>
#include <windows.h>
#include "ipc.h"

static void out_event(IpcCtx *x, int signaled) {
    uint32_t r, w;
    KObj *e = kevent_create(&r, &w);
    if (signaled) kevent_signal(e);
    ipc_out_copy(x, r);
}

// ---------------------------------------------------------------- vi
static void binder_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: case 3: {                                        // TransactParcel(Auto)(i32 id, u32 code, u32 flags)
        // answer with an empty parcel (status 0): enough while nothing is presented
        IpcBuf *o = x->nb ? &x->b[0] : x->nc ? &x->cbuf[0] : NULL;
        if (o && o->addr && o->size >= 0x18) {
            uint8_t *p = rt_mem + o->addr;
            memset(p, 0, o->size < 0x40 ? o->size : 0x40);
            uint32_t hdr[4] = {4, 0x10, 0, 0x14};            // data size 4 (the status word), data at 0x10
            memcpy(p, hdr, sizeof hdr);
        }
        static volatile long n;
        if (n++ < 16) LOG("[vi] TransactParcel binder %d code %u\n", (int)ipc_in32(x, 0), ipc_in32(x, 4));
        return;
    }
    case 1: return;                                          // AdjustRefcount
    case 2: out_event(x, 1); return;                         // GetNativeHandle
    default: x->unhandled = 1;
    }
}
static const Interface binder_iface = {"vi IHOSBinderDriver", binder_dispatch};

static void plain(IpcCtx *x) {
    switch (x->cmd) {
    case 2205: case 2207: case 2312: case 3000: case 3200: case 1102: case 6000: case 6002: return;
    default: x->unhandled = 1;
    }
}
static const Interface sys_display_iface = {"vi ISystemDisplayService", plain};
static const Interface mgr_display_iface = {"vi IManagerDisplayService", plain};

// the native window a layer is opened as: a parcel holding one binder object ("dispdrv", binder id 1). Header (data
// size, data offset, objects size, objects offset); data: the 0x28-byte object (type 2, process id, binder id, 3 words
// padding, "dispdrv", 2 words padding) and a zero word; objects: one offset, 0 (the binder is at the data's start;
// readStrongBinder finds it through this table)
static uint32_t write_native_window(IpcCtx *x) {
    IpcBuf *o = x->nb ? &x->b[0] : NULL;
    if (!o || o->size < 0x40) {
        LOG("[vi] layer parcel: no room (%u bytes)\n", o ? o->size : 0);
        return 0;
    }
    uint8_t *p = rt_mem + o->addr;
    memset(p, 0, 0x40);
    uint32_t hdr[4] = {0x2C, 0x10, 4, 0x3C};
    memcpy(p, hdr, sizeof hdr);
    uint32_t w[3] = {2, 1, 1};
    memcpy(p + 0x10, w, sizeof w);
    memcpy(p + 0x10 + 0x18, "dispdrv", 8);
    return 0x40;
}

static void app_display_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 100: case 103: ipc_out_object(x, &binder_iface, NULL); return;   // GetRelayService, GetIndirect...
    case 101: ipc_out_object(x, &sys_display_iface, NULL); return;
    case 102: ipc_out_object(x, &mgr_display_iface, NULL); return;
    case 1000: {                                             // ListDisplays -> one display, "Default"
        if (x->nb && x->b[0].size >= 0x60) {
            uint8_t *p = rt_mem + x->b[0].addr;
            memset(p, 0, 0x60);
            memcpy(p, "Default", 7);
            uint64_t v[3] = {1, 1920, 1080};                 // has layer limit, width, height
            memcpy(p + 0x40, &v[0], 1);
            memcpy(p + 0x48, &v[0], 8);
            memcpy(p + 0x50, &v[1], 8);
            memcpy(p + 0x58, &v[2], 8);
        }
        ipc_out64(x, 1);
        return;
    }
    case 1010: case 1011: ipc_out64(x, 1); return;           // OpenDisplay / OpenDefaultDisplay -> display id
    case 1020: case 1101: return;                            // CloseDisplay, SetDisplayEnabled
    case 1102: ipc_out64(x, 1920); ipc_out64(x, 1080); return;   // GetDisplayResolution
    case 2020: ipc_out64(x, write_native_window(x)); return; // OpenLayer -> parcel size
    case 2021: case 2031: case 2101: return;                 // CloseLayer, DestroyStrayLayer, SetLayerScalingMode
    case 2030: ipc_out64(x, 1); ipc_out64(x, write_native_window(x)); return;   // CreateStrayLayer
    case 2102: ipc_out64(x, 0); return;                      // ConvertScalingMode
    case 2450: ipc_out64(x, 1280 * 720 * 4); ipc_out64(x, 0x1000); return;   // GetIndirectLayerImageRequiredMemoryInfo
    case 5202: out_event(x, 1); return;                      // GetDisplayVsyncEvent
    default: x->unhandled = 1;
    }
}
static const Interface app_display_iface = {"vi IApplicationDisplayService", app_display_dispatch};

static void vi_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: case 1: case 2: case 3: ipc_out_object(x, &app_display_iface, NULL); return;   // GetDisplayService
    default: x->unhandled = 1;
    }
}
const Interface vi_iface = {"vi", vi_dispatch};

// ---------------------------------------------------------------- nvdrv
// Device files the game opens get numbers; ioctls copy their input to their output and report success, except the
// ones that hand out handles or addresses, which get real (if made-up) values so the driver library's checks pass.
#define NV_MAXFD 64
static char g_nv_dev[NV_MAXFD][32];
static volatile long g_nv_next_handle = 1;
static volatile long long g_nv_next_va = 0x400000000ll;     // GPU virtual addresses for nvhost-as-gpu

static void nv_ioctl(uint32_t fd, uint32_t cmd, uint8_t *buf, uint32_t size) {
    const char *dev = fd < NV_MAXFD ? g_nv_dev[fd] : "?";
    uint32_t v;
    switch (cmd) {
    case 0xC0080101:                                         // NVMAP_IOC_CREATE (size) -> handle
    case 0xC0080103:                                         // NVMAP_IOC_FROM_ID (id) -> handle
        v = (uint32_t)InterlockedIncrement(&g_nv_next_handle);
        if (size >= 8) memcpy(buf + 4, &v, 4);
        return;
    case 0xC008010E:                                         // NVMAP_IOC_GET_ID (handle) -> id: the handle itself
        if (size >= 8) memcpy(buf, buf + 4, 4);
        return;
    case 0xC0184102: {                                       // NVHOST_IOCTL_AS_ALLOC_SPACE: pages, page size -> offset
        uint32_t pages, psize;
        memcpy(&pages, buf, 4), memcpy(&psize, buf + 4, 4);
        long long n = (long long)pages * psize;
        long long off = InterlockedExchangeAdd64(&g_nv_next_va, (n + 0xFFFFF) & ~0xFFFFFll);
        if (size >= 0x18) memcpy(buf + 0x10, &off, 8);
        return;
    }
    case 0xC0284106: {                                       // NVHOST_IOCTL_AS_MAP_BUFFER_EX -> offset
        long long off;
        memcpy(&off, buf + 0x18, 8);
        if (!off) {
            off = InterlockedExchangeAdd64(&g_nv_next_va, 0x10000000ll);
            memcpy(buf + 0x18, &off, 8);
        }
        return;
    }
    default: {
        static volatile long n;
        if (n++ < 64) LOG("[nvdrv] ioctl %08x on %s (%u bytes): answered with success\n", cmd, dev, size);
    }
    }
}

static void nvdrv_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: {                                                // Open(A path) -> fd, error
        char path[32] = {0};
        if (x->na) memcpy(path, rt_mem + x->a[0].addr, x->a[0].size < 31 ? x->a[0].size : 31);
        uint32_t fd = 0;
        for (uint32_t i = 1; i < NV_MAXFD; i++)
            if (!g_nv_dev[i][0]) { fd = i; break; }
        if (fd) memcpy(g_nv_dev[fd], path, sizeof path);
        LOG("[nvdrv] open %s -> %u\n", path, fd);
        ipc_out32(x, fd);
        ipc_out32(x, fd ? 0 : 1);
        return;
    }
    case 1: case 11: case 12: {                              // Ioctl(fd, cmd; A in, B out) (2 and 3: one more of each)
        uint32_t fd = ipc_in32(x, 0), cmd = ipc_in32(x, 4);
        uint32_t size = (cmd >> 16) & 0x3FFF;
        static uint8_t tmp[0x4000];
        static SRWLOCK lk = SRWLOCK_INIT;
        AcquireSRWLockExclusive(&lk);
        memset(tmp, 0, size);
        if (x->na && (cmd & 0x40000000u)) memcpy(tmp, rt_mem + x->a[0].addr, x->a[0].size < size ? x->a[0].size : size);
        nv_ioctl(fd, cmd, tmp, size);
        if (x->nb && (cmd & 0x80000000u)) memcpy(rt_mem + x->b[0].addr, tmp, x->b[0].size < size ? x->b[0].size : size);
        ReleaseSRWLockExclusive(&lk);
        ipc_out32(x, 0);
        return;
    }
    case 2:                                                  // Close(fd)
        if (ipc_in32(x, 0) < NV_MAXFD) g_nv_dev[ipc_in32(x, 0)][0] = 0;
        ipc_out32(x, 0);
        return;
    case 3: case 8: case 13: ipc_out32(x, 0); return;        // Initialize, SetAruid, SetGraphicsFirmwareMemoryMargin
    case 4: ipc_out32(x, 0); out_event(x, 0); return;        // QueryEvent(fd, id) -> error, event
    default: x->unhandled = 1;
    }
}
const Interface nvdrv_iface = {"nvdrv", nvdrv_dispatch};
