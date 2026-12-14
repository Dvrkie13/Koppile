// Copyright (c) 2026 Koppile contributors (MIT).
// In-process system services: the request context interfaces read and answer (ipc.c).
#pragma once
#include "kernel.h"

typedef struct { uint32_t addr, size; } IpcBuf;
typedef struct IpcCtx IpcCtx;
typedef struct Interface {
    const char *name;
    void (*dispatch)(IpcCtx *x);       // reads x->cmd and the input, writes the output; sets x->unhandled if unknown
} Interface;

struct IpcCtx {
    Cpu *c;
    void *session;
    uint8_t *buf;                      // the message (host pointer)
    uint32_t in;                       // offset of the input payload
    uint32_t cmd;
    void *state;                       // the object's state (what the interface was created with)
    const Interface *iface;
    uint64_t pid;
    uint32_t in_handles[8]; int n_in_handles;
    IpcBuf x[4], a[4], b[4], cbuf[4];
    int nx, na, nb, nc;
    uint32_t result;
    uint32_t out_raw[64]; int out_words;
    uint32_t copy[8]; int n_copy;
    uint32_t move[8]; int n_move;
    uint32_t out_obj[8]; int n_out_obj;
    int unhandled;
};

uint32_t ipc_in32(IpcCtx *x, uint32_t off);
uint64_t ipc_in64(IpcCtx *x, uint32_t off);
void ipc_out32(IpcCtx *x, uint32_t v);
void ipc_out64(IpcCtx *x, uint64_t v);
void ipc_out_copy(IpcCtx *x, uint32_t h);
void ipc_out_move(IpcCtx *x, uint32_t h);
uint32_t ipc_out_object(IpcCtx *x, const Interface *iface, void *state);   // a sub-interface (handle or domain ID)
void ipc_register(const char *name, const Interface *iface);
void services_init(void);                                                  // services.c: registers every service

// kernel.c helpers for sessions and events
KObj *kobj_session(void *session);
void *kobj_session_state(KObj *o);
uint32_t kobj_handle(KObj *o);
KObj *kevent_create(uint32_t *readable, uint32_t *writable);
void kevent_signal(KObj *e);
void kernel_lock(void);
void kernel_unlock(void);
#define KLOCK_EXTERN() kernel_lock()
#define KUNLOCK_EXTERN() kernel_unlock()

extern const Interface sm_iface;
extern const Interface fsp_iface;            // fs.c
extern const Interface applet_oe_iface, apm_iface, lm_iface;   // am.c
extern const Interface pctl_iface, aoc_iface, set_iface;       // misc.c
extern const Interface vi_iface, nvdrv_iface;                  // vi.c
extern const Interface hid_iface;                              // hid.c
extern const Interface acc_iface;                              // acc.c
extern const Interface prepo_iface;                            // achievements.c
extern const Interface audout_iface;                           // audout.c
extern const Interface time_iface;                             // time.c
extern const Interface audren_iface;                           // audio.c
extern const char *g_romfs_dir, *g_sandbox_dir, *g_user_save_dir;
void fs_start(void);                     // fs.c: starts the RomFS layout in the background
