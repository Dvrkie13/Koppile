// Copyright (c) 2026 Koppile contributors (MIT).
// hid: controllers. M2 only lets the game start its input: the shared memory block it reads controller state from is
// handed out empty (no controller connected). Feeding real keyboard and pad input into it is later work. Command
// numbers are the public hid interface (switchbrew-level facts). Commands not listed (activations and settings the
// game hands over) are logged once and answered with success.
#include <string.h>
#include "ipc.h"

#define HID_SHMEM_SIZE 0x40000

static void applet_resource_dispatch(IpcCtx *x) {
    static uint32_t shmem;
    switch (x->cmd) {
    case 0:                                                  // GetSharedMemoryHandle
        kernel_lock();
        if (!shmem) shmem = kshmem_create(HID_SHMEM_SIZE);
        kernel_unlock();
        ipc_out_copy(x, shmem);
        return;
    default: x->unhandled = 1;
    }
}
static const Interface applet_resource_iface = {"hid IAppletResource", applet_resource_dispatch};

static void hid_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: ipc_out_object(x, &applet_resource_iface, NULL); return;   // CreateAppletResource(aruid)
    case 106: {                                              // AcquireNpadStyleSetUpdateEventHandle
        uint32_t r, w;
        kevent_create(&r, &w);
        ipc_out_copy(x, r);
        return;
    }
    case 108: ipc_out64(x, 0); return;                       // GetPlayerLedPattern
    case 122: ipc_out32(x, 0); return;                       // GetNpadJoyHoldType
    case 131: ipc_out32(x, 0); return;                       // IsUnintendedHomeButtonInputProtectionEnabled
    case 200: ipc_out32(x, 0); ipc_out32(x, 0); return;      // GetVibrationDeviceInfo
    default: x->unhandled = 1;
    }
}
const Interface hid_iface = {"hid", hid_dispatch};
