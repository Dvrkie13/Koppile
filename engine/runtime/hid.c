// Copyright (c) 2026 Koppile contributors (MIT).
// hid: controllers. The shared memory block is handed out empty: the controller state the game reads comes from
// input.c, which replaces the SDK's GetNpadState functions. Command
// numbers are the public hid interface (switchbrew-level facts). Commands not listed (activations and settings the
// game hands over) are logged once and answered with success.
#include <string.h>
#include "ipc.h"

void input_rumble(uint32_t handle, const float v[4]);   // input.c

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

static uint64_t g_hold_type = 1;                             // NpadJoyHoldType: 1 = horizontal (the default)

// IActiveVibrationDeviceList: rumble devices the game turns on (all are on)
static void vibration_list_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: return;                                          // ActivateVibrationDevice(handle)
    default: x->unhandled = 1;
    }
}
static const Interface vibration_list_iface = {"hid IActiveVibrationDeviceList", vibration_list_dispatch};

static void hid_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: ipc_out_object(x, &applet_resource_iface, NULL); return;   // CreateAppletResource(aruid)
    case 106: {                                              // AcquireNpadStyleSetUpdateEventHandle
        uint32_t r, w;                                       // (signalled: player 1 is connected from the start)
        kevent_signal(kevent_create(&r, &w));
        ipc_out_copy(x, r);
        return;
    }
    case 108: ipc_out64(x, 1); return;                       // GetPlayerLedPattern: player 1's light
    // activations and set-up the game hands over: nothing to do (input comes through input.c)
    case 1: case 11: case 21: case 31:                       // Activate DebugPad / TouchScreen / Mouse / Keyboard
    case 100: case 102: case 103: case 104: case 107:        // SetSupportedNpadStyleSet / IdType, (De)ActivateNpad,
    case 109:                                                // DisconnectNpad, ActivateNpadWithRevision
    case 122: case 123: case 124: case 125: case 126: case 127: case 128: case 130: case 132:
        return;                                              // joy assignment modes, LR assignment, handheld mode
    case 120: g_hold_type = ipc_in64(x, 8); return;          // SetNpadJoyHoldType(aruid, type)
    case 121: ipc_out64(x, g_hold_type); return;             // GetNpadJoyHoldType
    case 129: ipc_out64(x, 0); return;                       // GetNpadHandheldActivationMode
    case 131: ipc_out32(x, 0); return;                       // IsUnintendedHomeButtonInputProtectionEnabled
    case 200: ipc_out32(x, 1); ipc_out32(x, (ipc_in32(x, 0) >> 16 & 0xFF) ? 2 : 1); return;  // GetVibrationDeviceInfo:
                                                             // LinearResonantActuator, left / right by the handle's side
    case 201: {                                              // SendVibrationValue(handle, 4 floats)
        float v[4];
        for (int i = 0; i < 4; i++) { uint32_t w = ipc_in32(x, 4 + 4 * i); memcpy(&v[i], &w, 4); }
        input_rumble(ipc_in32(x, 0), v);
        return;
    }
    case 206: {                                              // SendVibrationValues(handles in x0, values in x1)
        if (x->nx < 2) return;
        for (uint32_t i = 0; i < x->x[0].size / 4 && i < x->x[1].size / 16; i++) {
            float v[4];
            memcpy(v, rt_mem + x->x[1].addr + 16 * i, 16);
            input_rumble(*(uint32_t *)(rt_mem + x->x[0].addr + 4 * i), v);
        }
        return;
    }
    case 207: return;                                        // SendVibrationGcErmCommand (GameCube pads: none)
    case 202: ipc_out64(x, 0); ipc_out64(x, 0); return;      // GetActualVibrationValue: 4 floats, at rest
    case 203: ipc_out_object(x, &vibration_list_iface, NULL); return;   // CreateActiveVibrationDeviceList
    case 204: return;                                        // PermitVibration
    case 205: ipc_out32(x, 1); return;                       // IsVibrationPermitted
    case 66: case 67: case 68: case 69: case 70: case 71: case 72: case 73: return;   // six-axis sensor settings
    case 74: case 75: case 76: case 77: case 78: case 79: case 80: case 81: case 82: return;
    default: x->unhandled = 1;
    }
}
const Interface hid_iface = {"hid", hid_dispatch};
