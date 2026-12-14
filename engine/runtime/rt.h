// Copyright (c) 2026 Koppile contributors (MIT).
// Runtime-wide declarations (not needed by generated code, which only includes cpu.h).
#pragma once
#include <stdarg.h>
#include <stdio.h>
#include "cpu.h"

#define GUEST_SPACE (1ull << 32)             // the guest's whole address space, one host reservation

// ---- generated game code: one entry per module (engine/tools/gen.py writes <module>_table.c)
typedef struct {
    const char *name;
    uint32_t base, text_lo, text_hi;          // guest addresses
    const uint32_t *addrs;                    // function entries, sorted
    const GuestFn *fns;
    uint32_t count;
    uint32_t size;                            // image + .bss, page aligned
    const char *build_id;                     // the NSO's module ID (64 hex digits) the code was generated from
} GameModule;
extern const GameModule *const koppile_modules[];
extern const int koppile_module_count;
extern const uint32_t koppile_imm_sites[];    // main offsets of the patchable constants, in rt_imm order (gen.py)
extern const int koppile_imm_count;

// ---- memory (memory.c)
int mem_init(void);                           // reserve the 4 GiB guest space
int mem_commit(uint32_t addr, uint32_t size, int prot);   // prot: 1 read, 2 write, 4 exec (exec unused)

// ---- dispatch (dispatch.c)
void dispatch_init(void);
GuestFn dispatch_lookup(uint32_t addr);
int dispatch_lookup_text_any(uint32_t addr);  // 1 if addr is in a module's code
uint32_t dispatch_host_fn(GuestFn fn);        // a guest address that runs fn when the game calls it
GuestFn dispatch_override(uint32_t addr, GuestFn fn);   // replace what an indirect call to addr runs; returns the old

// ---- Recomp Achievements (achievements.c; docs/achievements/HOOKS.md)
#define KOPPILE_ENGINE_VERSION "0.1.0"
void ach_start(void);                         // main.c, once
void ach_tick(uint32_t main_base);            // the game's frame loop (hooks.c)
void ach_romfs_file(const char *path);        // fs.c: the game opened a RomFS file
void ach_save_open(const char *path, uint32_t mode);   // fs.c: the game opened a save file
void ach_casual(const char *why);             // a cheat or debug path changed game state

// ---- log (log.c): buffered on a background thread so a slow disk never stalls the game
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rt_log_flush(void);
#define LOG(...) rt_log(__VA_ARGS__)
#define FATAL(...) do { rt_log(__VA_ARGS__); rt_log_flush(); fprintf(stderr, __VA_ARGS__); abort(); } while (0)
