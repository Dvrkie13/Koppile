// Copyright (c) 2026 Koppile contributors (MIT).
// The Horizon kernel as the game sees it (32-bit process): memory map, handles, threads, synchronisation, SVCs.
// Layout facts and the 32-bit SVC register layout: docs/research.md.
#pragma once
#include "rt.h"

// ---- the guest address space (our choices; the game asks for them through GetInfo and QueryMemory)
#define AS_BASE        0x00200000u   // first usable address
#define AS_END         0xFFE00000u   // end of the address space (above: inaccessible)
#define CODE_BASE      0x08000000u   // modules (engine/tools/layout.py)
// The game's npdm asks for the 32-bit address space without an alias region (type 2): no alias region and a 2 GiB
// heap region, which it needs (it sets a 0x4D000000-byte heap at boot).
#define HEAP_BASE      0x20000000u   // SetHeapSize grows from here
#define HEAP_MAX       0x80000000u   // up to STACK_BASE
#define ALIAS_BASE     HEAP_BASE     // (no alias region: size 0)
#define ALIAS_SIZE     0u
#define STACK_BASE     0xA0000000u   // stack region (MapMemory targets, the main thread's stack)
#define STACK_SIZE     0x10000000u
#define KERNEL_BASE    0xB0000000u   // TLS pages and other kernel-made mappings
#define KERNEL_SIZE    0x10000000u

// ---- memory (kmem.c): svc::MemoryState values, permissions
enum {
    MS_FREE = 0x00, MS_IO = 0x01, MS_STATIC = 0x02, MS_CODE = 0x03, MS_CODEDATA = 0x04, MS_NORMAL = 0x05,
    MS_SHARED = 0x06, MS_ALIASCODE = 0x08, MS_ALIASCODEDATA = 0x09, MS_IPC = 0x0A, MS_STACK = 0x0B,
    MS_THREADLOCAL = 0x0C, MS_TRANSFERED = 0x0D, MS_SHAREDTRANSFERED = 0x0E, MS_SHAREDCODE = 0x0F,
    MS_INACCESSIBLE = 0x10,
};
enum { PERM_NONE = 0, PERM_R = 1, PERM_W = 2, PERM_X = 4, PERM_RW = 3, PERM_RX = 5 };
typedef struct { uint32_t addr, size, state, perm, attr; } MemRegion;
int kmem_map(uint32_t addr, uint32_t size, uint32_t state, uint32_t perm);   // commits host memory
int kmem_unmap(uint32_t addr, uint32_t size);
int kmem_protect(uint32_t addr, uint32_t size, uint32_t perm);
int kmem_set_attr(uint32_t addr, uint32_t size, uint32_t mask, uint32_t attr);
void kmem_query(uint32_t addr, MemRegion *out);                              // free gaps and the edges filled in
uint32_t kmem_find_free(uint32_t lo, uint32_t hi, uint32_t size);           // 0 if none
void kmem_dump(void);

// ---- loader (loader.c)
typedef struct {
    uint8_t main_prio, main_core;
    uint32_t main_stack;
    uint64_t title_id;
} ProcessInfo;
extern ProcessInfo g_proc;
int loader_load(const char *exefs);                                          // 0 = ok
uint32_t loader_find_symbol(const char *module, const char *name);           // a dynamic symbol's address, or 0

// ---- results
#define RES_OK                 0u
#define RES_INVALID_HANDLE     0xE401u
#define RES_INVALID_ADDRESS    0xCC01u
#define RES_INVALID_SIZE       0xCA01u
#define RES_INVALID_MEMORY     0xD401u    // InvalidCurrentMemory (106)
#define RES_INVALID_STATE      0xFA01u    // InvalidState (125): also "the value didn't match" for address arbiters
#define RES_OUT_OF_MEMORY      0xD001u
#define RES_TIMEOUT            0xEA01u
#define RES_CANCELLED          0xEC01u
#define RES_INVALID_ENUM       0xF001u
#define RES_NOT_FOUND          0xF201u
#define RES_TERMINATING        0x7601u    // TerminationRequested (59)
#define RES_SESSION_CLOSED     0xF601u
#define RES_INVALID_COMBINATION 0xE801u
#define RES_LIMIT              0x10801u

// ---- handles and objects (kernel.c)
enum { OBJ_NONE, OBJ_THREAD, OBJ_EVENT_R, OBJ_EVENT_W, OBJ_SESSION, OBJ_PORT, OBJ_SHMEM, OBJ_TMEM, OBJ_PROCESS };
#define H_CUR_PROCESS 0xFFFF8001u
#define H_CUR_THREAD  0xFFFF8000u
typedef struct KObj KObj;
uint32_t handle_new(KObj *o);
KObj *handle_get(uint32_t h, int type);
int handle_close(uint32_t h);

// ---- threads
typedef struct GThread GThread;
GThread *thread_current(void);
uint32_t thread_handle(GThread *t);
uint32_t kshmem_create(uint32_t size);        // a shared memory handle for a service to hand out
uint32_t kshmem_create_ex(uint32_t size, void (*on_map)(uint32_t addr));   // ...filled by on_map when mapped
void kernel_dump_guest(void);                 // the current thread's guest registers and frame chain, to the log
int kernel_start(void);                       // creates the main thread at rtld's entry and runs it (never returns)

// ---- hooks (hooks.c)
void hooks_init(void);
int ini_get(const char *key, char *out, size_t n);   // ini.c
void patch_init(uint32_t main_base);          // patch.c: Koppile's game patch groups, as Koppile.ini asks
void frames_start(int mul, uint32_t main_base);   // frames.c: 60 / 120 FPS the old way
void frames_note(uint32_t obj);               // frames.c: a named tuning value was constructed
void gameopts_note(uint32_t obj);             // gameopts.c: the same, for the Cheats / Silly options
void gameopts_start(uint32_t main_base);      // gameopts.c: the options from Koppile.ini, and their thread
void gameopts_report(void);
void gameopts_pool(Cpu *c);                  // gameopts.c: a 105-item pool made (hooks.c): the Pikmin limit's extra items
int gameopts_demo(const char *name);         // gameopts.c: the demo playing (hooks.c, each frame); 1 = report skip pressed

// ---- IPC (ipc.c)
uint32_t ipc_connect_port(const char *name, uint32_t *out_handle);
uint32_t ipc_send_sync(Cpu *c, uint32_t session, uint32_t buf, uint32_t size);
