// Copyright (c) 2026 Koppile contributors (MIT).
// appletOE (the application's applet proxy), apm (performance modes) and lm (the system log). Command numbers are the
// public Horizon interfaces (switchbrew-level facts). Commands not listed are logged once and answered with success.
#include <string.h>
#include "ipc.h"

#define AM_NO_MESSAGE     0x680u          // ReceiveMessage: the queue is empty
#define AM_NO_DATA        0x2A2u          // PopLaunchParameter: nothing to pop

// ---------------------------------------------------------------- the applet message queue
static uint32_t g_msgs[16];
static int g_nmsg;
static KObj *g_msg_event;
static uint32_t g_msg_event_r;

static void am_init_once(void) {
    static volatile long done;
    if (done) return;
    kernel_lock();
    if (!done) {
        uint32_t w;
        g_msg_event = kevent_create(&g_msg_event_r, &w);
        g_msgs[g_nmsg++] = 0xF;           // FocusStateChanged: the game starts in focus
        kevent_signal(g_msg_event);
        done = 1;
    }
    kernel_unlock();
}

static void common_state_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: ipc_out_copy(x, g_msg_event_r); return;          // GetEventHandle
    case 1:                                                  // ReceiveMessage -> u32
        kernel_lock();
        if (!g_nmsg) { kernel_unlock(); x->result = AM_NO_MESSAGE; return; }
        ipc_out32(x, g_msgs[0]);
        memmove(g_msgs, g_msgs + 1, sizeof g_msgs[0] * (size_t)--g_nmsg);
        kernel_unlock();
        return;
    case 5: ipc_out32(x, 1); return;                         // GetOperationMode: 1 = docked (TV)
    case 6: ipc_out32(x, 1); return;                         // GetPerformanceMode: 1 = boost (docked)
    case 8: ipc_out32(x, 0); return;                         // GetBootMode
    case 9: ipc_out32(x, 1); return;                         // GetCurrentFocusState: 1 = in focus
    case 60: ipc_out32(x, 1920); ipc_out32(x, 1080); return; // GetDefaultDisplayResolution
    case 61: {                                               // GetDefaultDisplayResolutionChangeEvent
        uint32_t r, w;
        kevent_create(&r, &w);
        ipc_out_copy(x, r);
        return;
    }
    default: x->unhandled = 1;
    }
}
static const Interface common_state_iface = {"am ICommonStateGetter", common_state_dispatch};

static void self_ctl_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 9: {                                                // GetLibraryAppletLaunchableEvent
        uint32_t r, w;
        KObj *e = kevent_create(&r, &w);
        kevent_signal(e);
        ipc_out_copy(x, r);
        return;
    }
    case 91: {                                               // GetAccumulatedSuspendedTickChangedEvent
        uint32_t r, w;
        kevent_create(&r, &w);
        ipc_out_copy(x, r);
        return;
    }
    case 90: ipc_out64(x, 0); return;                        // GetAccumulatedSuspendedTickValue
    case 40: ipc_out64(x, 1); return;                        // CreateManagedDisplayLayer -> layer id
    case 44: ipc_out64(x, 1); ipc_out64(x, 2); return;       // CreateManagedDisplaySeparableLayer
    case 0: case 1: case 2: case 3: case 4: case 10: case 11: case 12: case 13: case 14: case 16: case 19: case 50:
    case 62: case 68: case 72: case 100:
        return;                                              // settings the game hands over: nothing to do
    default: x->unhandled = 1;
    }
}
static const Interface self_ctl_iface = {"am ISelfController", self_ctl_dispatch};

static void window_ctl_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 1: ipc_out64(x, 0x100); return;                     // GetAppletResourceUserId
    case 10: return;                                         // AcquireForegroundRights
    default: x->unhandled = 1;
    }
}
static const Interface window_ctl_iface = {"am IWindowController", window_ctl_dispatch};

// ---------------------------------------------------------------- IStorage (a block of bytes handed to the game)
typedef struct { uint8_t data[0x88]; uint32_t size; } Storage;
static void storage_accessor_dispatch(IpcCtx *x) {
    Storage *s = x->state;
    switch (x->cmd) {
    case 0: ipc_out64(x, s->size); return;                   // GetSize
    case 11: {                                               // Read(offset) into B
        uint64_t off = ipc_in64(x, 0);
        IpcBuf *b = x->nb && x->b[0].size ? &x->b[0] : x->nc && x->cbuf[0].size ? &x->cbuf[0] : NULL;
        if (!b || !b->addr || off > s->size) {
            LOG("[am] IStorageAccessor Read: offset %llx, %d B / %d C buffers (b %08x+%x, c %08x+%x)\n",
                (unsigned long long)off, x->nb, x->nc, x->b[0].addr, x->b[0].size, x->cbuf[0].addr, x->cbuf[0].size);
            x->result = 0x80Bu;                              // (any failure code: a bad request)
            return;
        }
        uint32_t n = s->size - (uint32_t)off < b->size ? s->size - (uint32_t)off : b->size;
        memcpy(rt_mem + b->addr, s->data + off, n);
        return;
    }
    default: x->unhandled = 1;
    }
}
static const Interface storage_accessor_iface = {"am IStorageAccessor", storage_accessor_dispatch};
static void storage_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: ipc_out_object(x, &storage_accessor_iface, x->state); return;   // Open
    default: x->unhandled = 1;
    }
}
static const Interface storage_iface = {"am IStorage", storage_dispatch};

// PopLaunchParameter(kind): kind 2 is the user picked when the game was started (acc.c's one user), handed out once.
// Its layout: magic 0xC79497CA, is_selected, the user id, the rest zero (0x88 bytes).
extern const uint64_t g_user_id[2];
static void pop_launch_parameter(IpcCtx *x) {
    static Storage preselected;
    static int popped;
    if (ipc_in32(x, 0) != 2 || __atomic_exchange_n(&popped, 1, __ATOMIC_SEQ_CST)) { x->result = AM_NO_DATA; return; }
    uint32_t magic = 0xC79497CAu, selected = 1;
    memcpy(preselected.data, &magic, 4);
    memcpy(preselected.data + 4, &selected, 4);
    memcpy(preselected.data + 8, g_user_id, 16);
    preselected.size = sizeof preselected.data;
    ipc_out_object(x, &storage_iface, &preselected);
}

static void app_fn_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 1: pop_launch_parameter(x); return;                 // PopLaunchParameter(kind)
    case 20: ipc_out64(x, 0); return;                        // EnsureSaveData(uid) -> u64 (0: nothing to do)
    case 21: {                                               // GetDesiredLanguage -> u64 language code
        extern uint64_t koppile_lang_code(void);   // misc.c: Koppile.ini language
        ipc_out64(x, koppile_lang_code());
        return;
    }
    case 22: case 66: case 67: case 90: case 100: case 101: case 102: return;
    case 40: ipc_out32(x, 1); return;                        // NotifyRunning -> bool
    case 50: ipc_out64(x, 0x4b6f70706c65ull); ipc_out64(x, 1); return;   // GetPseudoDeviceId (made up, constant)
    case 130: case 131: {                                    // Get(Gpu)ErrorDetectedSystemEvent / FriendInvitationNotification
        uint32_t r, w;
        kevent_create(&r, &w);
        ipc_out_copy(x, r);
        return;
    }
    default: x->unhandled = 1;
    }
}
static const Interface app_fn_iface = {"am IApplicationFunctions", app_fn_dispatch};

static void plain_dispatch(IpcCtx *x) { x->unhandled = 1; }
static const Interface audio_ctl_iface = {"am IAudioController", plain_dispatch};
static const Interface display_ctl_iface = {"am IDisplayController", plain_dispatch};
static const Interface debug_fn_iface = {"am IDebugFunctions", plain_dispatch};
static const Interface winding_iface = {"am IProcessWindingController", plain_dispatch};
static const Interface lib_creator_iface = {"am ILibraryAppletCreator", plain_dispatch};

static void proxy_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: ipc_out_object(x, &common_state_iface, NULL); return;
    case 1: ipc_out_object(x, &self_ctl_iface, NULL); return;
    case 2: ipc_out_object(x, &window_ctl_iface, NULL); return;
    case 3: ipc_out_object(x, &audio_ctl_iface, NULL); return;
    case 4: ipc_out_object(x, &display_ctl_iface, NULL); return;
    case 10: ipc_out_object(x, &winding_iface, NULL); return;
    case 11: ipc_out_object(x, &lib_creator_iface, NULL); return;
    case 20: ipc_out_object(x, &app_fn_iface, NULL); return;
    case 1000: ipc_out_object(x, &debug_fn_iface, NULL); return;
    default: x->unhandled = 1;
    }
}
static const Interface proxy_iface = {"am IApplicationProxy", proxy_dispatch};

static void applet_oe_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0:                                                  // OpenApplicationProxy(pid, process handle)
        am_init_once();
        ipc_out_object(x, &proxy_iface, NULL);
        return;
    default: x->unhandled = 1;
    }
}
const Interface applet_oe_iface = {"appletOE", applet_oe_dispatch};

// ---------------------------------------------------------------- apm
static void apm_session_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: return;                                          // SetPerformanceConfiguration
    case 1: ipc_out32(x, 0x00020003); return;                // GetPerformanceConfiguration (a docked config)
    default: x->unhandled = 1;
    }
}
static const Interface apm_session_iface = {"apm ISession", apm_session_dispatch};

static void apm_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: ipc_out_object(x, &apm_session_iface, NULL); return;   // OpenSession
    case 1: ipc_out32(x, 1); return;                         // GetPerformanceMode: 1 = boost
    case 6: ipc_out32(x, 0); return;                         // IsCpuOverclockEnabled
    default: x->unhandled = 1;
    }
}
const Interface apm_iface = {"apm", apm_dispatch};

// ---------------------------------------------------------------- lm: the game's log lines go into our log
static void logger_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: {                                                // Log(A/X buffer: a packet of fields)
        IpcBuf *b = x->na ? &x->a[0] : x->nx ? &x->x[0] : NULL;
        if (b && b->size > 0x18) {
            // packet: 0x18-byte header, then fields (u8 id, uleb128 size, data); id 2 is the message text
            const uint8_t *p = rt_mem + b->addr + 0x18, *e = rt_mem + b->addr + b->size;
            while (p + 2 <= e) {
                uint8_t id = *p++;
                uint32_t n = 0, sh = 0;
                while (p < e && (*p & 0x80)) { n |= (uint32_t)(*p++ & 0x7F) << sh; sh += 7; }
                if (p < e) n |= (uint32_t)*p++ << sh;
                if (p + n > e) break;
                if (id == 2 && n) LOG("[game] %.*s\n", (int)n, (const char *)p);
                p += n;
            }
        }
        return;
    }
    case 1: return;                                          // SetDestination
    default: x->unhandled = 1;
    }
}
static const Interface logger_iface = {"lm ILogger", logger_dispatch};

static void lm_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: ipc_out_object(x, &logger_iface, NULL); return; // OpenLogger(pid)
    default: x->unhandled = 1;
    }
}
const Interface lm_iface = {"lm", lm_dispatch};
