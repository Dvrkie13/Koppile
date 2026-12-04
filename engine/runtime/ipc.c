// Copyright (c) 2026 Koppile contributors (MIT).
// IPC: the CMIF messages the game's SDK sends to system services, answered in-process. A session is a handle to a
// service object; domains (one session carrying several objects) are supported, since most services are converted to
// one. Each interface is a C function that reads the request and writes the reply (services/*.c). Commands nobody
// wrote yet are logged once (service, command) and answered with success and zeroed output, so the list of what the
// game needs on its way to the first frame can be read from the log.
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "ipc.h"

#define MAXOBJ 1024
typedef struct Session {
    const Interface *iface;        // non-domain session: the object itself
    void *state;
    int is_domain;
    struct { const Interface *iface; void *state; } obj[MAXOBJ];   // domain objects, id = index + 1
} Session;

// ---------------------------------------------------------------- service registry
#define MAXSVC 128
static struct { const char *name; const Interface *iface; } g_svc[MAXSVC];
static int g_nsvc;
void ipc_register(const char *name, const Interface *iface) {
    if (g_nsvc < MAXSVC) { g_svc[g_nsvc].name = name; g_svc[g_nsvc].iface = iface; g_nsvc++; }
}
static const Interface *find_service(const char *name) {
    for (int i = 0; i < g_nsvc; i++)
        if (!strcmp(g_svc[i].name, name)) return g_svc[i].iface;
    return NULL;
}

// an interface for services nobody wrote yet: every command logged, answered with success
static void unknown_dispatch(IpcCtx *x) { (void)x; x->unhandled = 1; }

static uint32_t session_new(const Interface *iface, void *state) {
    Session *s = calloc(1, sizeof *s);
    s->iface = iface;
    s->state = state;
    KObj *o = kobj_session(s);
    return kobj_handle(o);
}

uint32_t ipc_connect_port(const char *name, uint32_t *out) {
    static int inited;
    if (!inited) { inited = 1; services_init(); }
    const Interface *i = find_service(name);
    if (!i) { LOG("[ipc] ConnectToNamedPort \"%s\": no such port\n", name); return RES_NOT_FOUND; }
    *out = session_new(i, NULL);
    LOG("[ipc] connected to port %s -> %08x\n", name, *out);
    return RES_OK;
}

// ---------------------------------------------------------------- message parsing
static inline uint32_t rd(uint8_t *b, uint32_t o) { uint32_t v; memcpy(&v, b + o, 4); return v; }
static inline void wr(uint8_t *b, uint32_t o, uint32_t v) { memcpy(b + o, &v, 4); }

static void log_once(const char *iface, uint32_t cmd) {
    static struct { const char *i; uint32_t c; } seen[1024];
    static int n;
    static SRWLOCK lk = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lk);
    for (int k = 0; k < n; k++)
        if (seen[k].i == iface && seen[k].c == cmd) { ReleaseSRWLockExclusive(&lk); return; }
    if (n < 1024) { seen[n].i = iface; seen[n].c = cmd; n++; }
    ReleaseSRWLockExclusive(&lk);
    LOG("[ipc] NOT IMPLEMENTED: %s command %u (answered with success)\n", iface, cmd);
}

// the sub-object an interface returned: a handle (plain session) or an object ID (domain)
uint32_t ipc_out_object(IpcCtx *x, const Interface *iface, void *state) {
    Session *s = x->session;
    if (s->is_domain) {
        for (int i = 0; i < MAXOBJ; i++)
            if (!s->obj[i].iface) {
                s->obj[i].iface = iface; s->obj[i].state = state;
                if (x->n_out_obj < 8) x->out_obj[x->n_out_obj++] = (uint32_t)i + 1;
                return (uint32_t)i + 1;
            }
        FATAL("[ipc] domain full\n");
    }
    uint32_t h = session_new(iface, state);
    if (x->n_move < 8) x->move[x->n_move++] = h;
    return h;
}

uint32_t ipc_send_sync(Cpu *c, uint32_t session_h, uint32_t buf_addr, uint32_t size) {
    (void)size;
    KObj *o = handle_get(session_h, OBJ_SESSION);
    if (!o) { LOG("[ipc] SendSyncRequest on bad handle %08x\n", session_h); return RES_INVALID_HANDLE; }
    Session *s = kobj_session_state(o);
    uint8_t *b = rt_mem + buf_addr;
    uint32_t h0 = rd(b, 0), h1 = rd(b, 4);
    uint32_t type = h0 & 0xFFFF, nx = (h0 >> 16) & 15, na = (h0 >> 20) & 15, nb = (h0 >> 24) & 15, nw = h0 >> 28;
    uint32_t raw_words = h1 & 0x3FF;
    uint32_t off = 8;
    IpcCtx x;
    memset(&x, 0, sizeof x);
    x.c = c; x.session = s; x.buf = b;
    if (h1 & 0x80000000u) {
        uint32_t hd = rd(b, off);
        off += 4;
        if (hd & 1) { memcpy(&x.pid, b + off, 8); off += 8; }
        uint32_t ncopy = (hd >> 1) & 15, nmove = (hd >> 5) & 15;
        for (uint32_t i = 0; i < ncopy + nmove; i++, off += 4)
            if (x.n_in_handles < 8) x.in_handles[x.n_in_handles++] = rd(b, off);
    }
    for (uint32_t i = 0; i < nx; i++, off += 8) {
        uint32_t w0 = rd(b, off), w1 = rd(b, off + 4);
        if (x.nx < 4) {
            x.x[x.nx].addr = w1; // (low 32 bits: a 32-bit process's addresses fit)
            x.x[x.nx].size = w0 >> 16;
            x.nx++;
        }
    }
    for (uint32_t i = 0; i < na + nb + nw; i++, off += 12) {
        uint32_t sz = rd(b, off), ad = rd(b, off + 4);
        IpcBuf *d = i < na ? (x.na < 4 ? &x.a[x.na++] : NULL) : i < na + nb ? (x.nb < 4 ? &x.b[x.nb++] : NULL) : NULL;
        if (d) { d->addr = ad; d->size = sz; }
    }
    uint32_t raw = (off + 15) & ~15u;                     // raw data, 16-byte aligned from the message start
    uint32_t raw_end = off + raw_words * 4;
    // C descriptors (receive lists) follow the raw data
    uint32_t cflag = (h1 >> 10) & 15;
    if (cflag >= 2) {
        for (uint32_t i = 0; i < cflag - 2 && x.nc < 4; i++) {
            uint32_t w0 = rd(b, raw_end + i * 8), w1 = rd(b, raw_end + i * 8 + 4);
            x.cbuf[x.nc].addr = w0; x.cbuf[x.nc].size = w1 >> 16; x.nc++;
        }
    } else if (cflag == 1 && x.nc < 4) {      // one buffer, the rest of the IPC buffer area
        x.cbuf[x.nc].addr = 0; x.cbuf[x.nc].size = 0; x.nc++;
    }

    if (type == 2) {                                        // Close
        KLOCK_EXTERN();
        handle_close(session_h);
        KUNLOCK_EXTERN();
        return RES_OK;
    }
    const Interface *iface = s->iface;
    void *state = s->state;
    uint32_t domain_obj = 0, dom_cmd = 0;
    uint32_t p = raw;
    if (s->is_domain && (type == 4 || type == 6)) {
        dom_cmd = b[p];
        uint32_t nin = b[p + 1];
        domain_obj = rd(b, p + 4);
        (void)nin;
        p += 16;
        if (domain_obj == 0 || domain_obj > MAXOBJ || !s->obj[domain_obj - 1].iface) {
            LOG("[ipc] domain object %u doesn't exist\n", domain_obj);
            return RES_SESSION_CLOSED;
        }
        iface = s->obj[domain_obj - 1].iface;
        state = s->obj[domain_obj - 1].state;
        if (dom_cmd == 2) {                                 // close the object
            s->obj[domain_obj - 1].iface = NULL;
            goto reply_empty;
        }
    }
    uint32_t magic = rd(b, p), cmd = rd(b, p + 8);
    x.in = p + 16;                                          // payload after SFCI, version, cmd, token
    x.cmd = cmd;
    x.state = state;
    x.iface = iface;
    if (magic != 0x49434653u) {
        LOG("[ipc] %s: request without SFCI (type %u, raw at %#x):", iface->name, type, p);
        for (uint32_t k = 0; k < 0x40; k += 4) rt_log(" %08x", rd(b, k));
        rt_log("\n");
    }
    if (type == 5 || type == 7) {                           // control: ConvertToDomain, CloneCurrentObject, ...
        if (cmd == 0) {                                     // ConvertCurrentObjectToDomain
            s->is_domain = 1;
            s->obj[0].iface = s->iface; s->obj[0].state = s->state;
            x.out_raw[0] = 1;
            x.out_words = 1;
        } else if (cmd == 2 || cmd == 4) {                  // CloneCurrentObject(Ex): the same object (and domain)
            uint32_t h = kobj_handle(kobj_session(s));
            x.move[x.n_move++] = h;
        } else if (cmd == 3) {                              // QueryPointerBufferSize
            x.out_raw[0] = 0x8000;
            x.out_words = 1;
        } else {
            LOG("[ipc] control command %u\n", cmd);
        }
        goto reply;
    }
    if (type != 4 && type != 6) { LOG("[ipc] message type %u\n", type); return RES_OK; }
    iface->dispatch(&x);
    static int trace = -1;                                  // KOPPILE_TRACE_IPC=1: every request
    if (trace < 0) trace = getenv("KOPPILE_TRACE_IPC") != NULL;
    if (trace)
        LOG("[ipc] %s cmd %u%s -> %#x (in %08x %08x %08x %08x; out %u words, %d handles, %d objects)\n", iface->name,
            cmd, x.unhandled ? " (stub)" : "", x.result, ipc_in32(&x, 0), ipc_in32(&x, 4), ipc_in32(&x, 8),
            ipc_in32(&x, 12), x.out_words, x.n_copy + x.n_move, x.n_out_obj);
    if (x.unhandled) {
        log_once(iface->name, cmd);
        x.result = 0;
    }
reply:;
    // write the reply into the same buffer: header, handles, raw data (SFCO, version, result, token, payload)
    uint32_t nh = (uint32_t)x.n_copy + (uint32_t)x.n_move;
    int dom_reply = s->is_domain && type != 5 && type != 7;
    uint32_t o2 = 8;
    memset(b, 0, 0x100);
    if (nh) {
        wr(b, o2, (uint32_t)x.n_copy << 1 | (uint32_t)x.n_move << 5);
        o2 += 4;
        for (int i = 0; i < x.n_copy; i++, o2 += 4) wr(b, o2, x.copy[i]);
        for (int i = 0; i < x.n_move; i++, o2 += 4) wr(b, o2, x.move[i]);
    }
    uint32_t r = (o2 + 15) & ~15u;
    uint32_t q = r;
    if (dom_reply) {
        wr(b, q, (uint32_t)x.n_out_obj);
        q += 16;
    }
    wr(b, q, 0x4F434653u);                                  // SFCO
    wr(b, q + 4, 0);
    wr(b, q + 8, x.result);
    wr(b, q + 12, 0);
    memcpy(b + q + 16, x.out_raw, (size_t)x.out_words * 4);
    uint32_t end = q + 16 + (uint32_t)x.out_words * 4;
    if (dom_reply)
        for (int i = 0; i < x.n_out_obj; i++, end += 4) wr(b, end, x.out_obj[i]);
    uint32_t words = (end - o2 + 3) / 4 + 4;                // the raw size counts the 16-byte alignment padding
    wr(b, 0, 0);
    wr(b, 4, words | (nh ? 0x80000000u : 0));
    return RES_OK;
reply_empty:
    memset(b, 0, 0x100);
    wr(b, 0, 0);
    wr(b, 4, 8);
    wr(b, 16, 0); wr(b, 32, 0x4F434653u);
    return RES_OK;
}

// ---------------------------------------------------------------- helpers for interfaces
uint32_t ipc_in32(IpcCtx *x, uint32_t off) { return rd(x->buf, x->in + off); }
uint64_t ipc_in64(IpcCtx *x, uint32_t off) { uint64_t v; memcpy(&v, x->buf + x->in + off, 8); return v; }
void ipc_out32(IpcCtx *x, uint32_t v) { if (x->out_words < 60) x->out_raw[x->out_words++] = v; }
void ipc_out64(IpcCtx *x, uint64_t v) { ipc_out32(x, (uint32_t)v); ipc_out32(x, (uint32_t)(v >> 32)); }
void ipc_out_copy(IpcCtx *x, uint32_t h) { if (x->n_copy < 8) x->copy[x->n_copy++] = h; }
void ipc_out_move(IpcCtx *x, uint32_t h) { if (x->n_move < 8) x->move[x->n_move++] = h; }
const Interface ipc_unknown_iface_tpl = {"?", unknown_dispatch};

// ---------------------------------------------------------------- sm:
static void sm_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: return;                                         // Initialize / RegisterClient
    case 1: {                                               // GetServiceHandle(name: 8 bytes)
        char name[9] = {0};
        memcpy(name, x->buf + x->in, 8);
        const Interface *i = find_service(name);
        if (!i) {
            // a service nobody wrote yet: a session whose commands are all logged
            Interface *u = calloc(1, sizeof *u);
            u->name = _strdup(name);
            u->dispatch = unknown_dispatch;
            ipc_register(u->name, u);
            i = u;
            LOG("[ipc] sm: GetService \"%s\": NOT IMPLEMENTED (every command will be logged)\n", name);
        } else {
            LOG("[ipc] sm: GetService \"%s\"\n", name);
        }
        uint32_t h = session_new(i, NULL);
        ipc_out_move(x, h);
        return;
    }
    }
    x->unhandled = 1;
}
const Interface sm_iface = {"sm:", sm_dispatch};
