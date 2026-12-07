// Copyright (c) 2026 Koppile contributors (MIT).
// acc:u0 (user accounts) and the preselected user. The PC has one player: a single local user, made up and constant,
// who is "selected" when the game starts (the applet's launch parameter, am.c). Save data is per user, so the same
// user id must stay the same forever. Command numbers are the public Horizon interfaces (switchbrew-level facts).
// Commands not listed are logged once and answered with success.
#include <string.h>
#include "ipc.h"

// "Koppile1" and 1: any nonzero id works; it only has to stay the same
const uint64_t g_user_id[2] = {0x31656c69706f704bull, 1};
static const char g_nickname[] = "Player";

static void out_uid(IpcCtx *x) { ipc_out64(x, g_user_id[0]); ipc_out64(x, g_user_id[1]); }

static void out_user_list(IpcCtx *x) {                        // the users into the out buffer (16 bytes each)
    IpcBuf *b = x->nc ? &x->cbuf[0] : x->nb ? &x->b[0] : NULL;
    if (!b || !b->addr || b->size < 16) return;
    memset(rt_mem + b->addr, 0, b->size);
    memcpy(rt_mem + b->addr, g_user_id, 16);
}

// ---------------------------------------------------------------- IProfile
static void profile_base(IpcCtx *x) {                         // ProfileBase: uid, last edit time, nickname[0x20]
    uint8_t pb[0x38] = {0};
    memcpy(pb, g_user_id, 16);
    uint64_t t = 1767225600;                                  // 2026-01-01: a fixed time
    memcpy(pb + 16, &t, 8);
    memcpy(pb + 24, g_nickname, sizeof g_nickname);
    for (int i = 0; i < 0x38; i += 4) { uint32_t w; memcpy(&w, pb + i, 4); ipc_out32(x, w); }
}
static void profile_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: {                                                 // Get: the base, and UserData (0x80 bytes) into B
        IpcBuf *b = x->nb ? &x->b[0] : x->nc ? &x->cbuf[0] : NULL;
        if (b && b->addr) memset(rt_mem + b->addr, 0, b->size);
        profile_base(x);
        return;
    }
    case 1: profile_base(x); return;                          // GetBase
    case 10: ipc_out32(x, 0); return;                         // GetImageSize: no picture
    case 11: ipc_out32(x, 0); return;                         // LoadImage -> 0 bytes
    default: x->unhandled = 1;
    }
}
static const Interface profile_iface = {"acc IProfile", profile_dispatch};

// ---------------------------------------------------------------- IManagerForApplication (online account: none)
static void manager_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: return;                                           // CheckAvailability
    case 1: ipc_out64(x, g_user_id[0]); return;               // GetAccountId
    default: x->unhandled = 1;
    }
}
static const Interface manager_iface = {"acc IManagerForApplication", manager_dispatch};

// ---------------------------------------------------------------- acc:u0
static int is_our_user(IpcCtx *x) { return ipc_in64(x, 0) == g_user_id[0] && ipc_in64(x, 8) == g_user_id[1]; }

static void acc_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: ipc_out32(x, 1); return;                          // GetUserCount
    case 1: ipc_out32(x, is_our_user(x)); return;             // GetUserExistence(uid)
    case 2: case 3: case 141: out_user_list(x); return;       // ListAllUsers / ListOpenUsers / ListQualifiedUsers
    case 4: case 51: out_uid(x); return;                      // GetLastOpenedUser / TrySelectUserWithoutInteraction
    case 5: ipc_out_object(x, &profile_iface, NULL); return;  // GetProfile(uid)
    case 50: ipc_out32(x, 0); return;                         // IsUserRegistrationRequestPermitted
    case 100: case 140: case 110: case 111: return;           // InitializeApplicationInfo(V0), save thumbnails
    case 101: ipc_out_object(x, &manager_iface, NULL); return;   // GetBaasAccountManagerForApplication(uid)
    case 150: ipc_out32(x, 0); return;                        // IsUserAccountSwitchLocked
    default: x->unhandled = 1;
    }
}
const Interface acc_iface = {"acc:u0", acc_dispatch};
