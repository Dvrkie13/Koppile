// Copyright (c) 2026 Koppile contributors (MIT).
// Small services the game asks for at boot. Command numbers are the public Horizon interfaces (switchbrew-level facts).
// Commands not listed are logged once and answered with success (outputs zero).
#include <string.h>
#include "ipc.h"

// ---------------------------------------------------------------- pctl, pctl:a, pctl:s, pctl:r (no restrictions)
static void pctl_service_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 1: case 1001: case 1002: case 1003: case 1006: case 1007: case 1008: case 1009: return;   // all allowed
    case 1031: case 1032: case 1033: case 1034: case 1035: case 1036: case 1037: case 1038: case 1039: case 1040:
        ipc_out32(x, 0);                                     // IsRestrictionEnabled and friends: no
        return;
    default: x->unhandled = 1;
    }
}
static const Interface pctl_service_iface = {"pctl IParentalControlService", pctl_service_dispatch};

static void pctl_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: case 1: ipc_out_object(x, &pctl_service_iface, NULL); return;   // CreateService(WithoutInitialize)
    default: x->unhandled = 1;
    }
}
const Interface pctl_iface = {"pctl", pctl_dispatch};

// ---------------------------------------------------------------- aoc:u (no add-on content)
static void aoc_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 2: case 3: ipc_out32(x, 0); return;                 // CountAddOnContent(ByApplicationId) -> 0
    case 7: ipc_out32(x, 0); return;                         // ListAddOnContent -> 0 entries
    case 5: ipc_out64(x, (g_proc.title_id & ~0xFFFull) + 0x1000); return;   // GetAddOnContentBaseId
    case 8: {                                                // GetAddOnContentListChangedEvent
        uint32_t r, w;
        kevent_create(&r, &w);
        ipc_out_copy(x, r);
        return;
    }
    default: x->unhandled = 1;
    }
}
const Interface aoc_iface = {"aoc:u", aoc_dispatch};
