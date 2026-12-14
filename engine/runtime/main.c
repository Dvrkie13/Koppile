// Copyright (c) 2026 Koppile contributors (MIT).
// koppile_engine.exe: the new engine's entry point. Sets up the guest address space and the dispatch table, loads the
// player's exefs and starts the game's first thread (rtld).
//   koppile_engine [--exefs DIR] [--game DIR] [--version]
// --game DIR: play from the old build's game folder (the launcher's build\recomp): its Koppile.ini, its
// Koppile_data\exefs and romfs, and its save (Koppile_data\save\user), the same files the old build uses.
// The log goes where log.c says (KOPPILE_LOG_FILE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "ipc.h"
#include "gfx/gfx.h"

// a host crash: say where (as a guest address when it's in the guest's space) before the process goes
static LONG WINAPI on_crash(EXCEPTION_POINTERS *e) {
    EXCEPTION_RECORD *r = e->ExceptionRecord;
    uintptr_t at = r->NumberParameters >= 2 ? (uintptr_t)r->ExceptionInformation[1] : 0;
    uint8_t *m = rt_mem;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && at >= (uintptr_t)m && at < (uintptr_t)m + 0x100000000ull)
        LOG("[crash] %s guest address %08x (host code %p)\n", r->ExceptionInformation[0] ? "write to" : "read of",
            (uint32_t)(at - (uintptr_t)m), r->ExceptionAddress);
    else
        LOG("[crash] exception %08lx at host %p (address %p)\n", r->ExceptionCode, r->ExceptionAddress, (void *)at);
    LOG("[crash] exe loaded at %p: code offset %#llx (llvm-symbolizer --obj koppile_engine.exe with the image base "
        "added)\n", (void *)GetModuleHandleA(NULL),
        (unsigned long long)((uintptr_t)r->ExceptionAddress - (uintptr_t)GetModuleHandleA(NULL)));
    kernel_dump_guest();
    rt_log_flush();
    return EXCEPTION_CONTINUE_SEARCH;
}

int main(int argc, char **argv) {
    SetUnhandledExceptionFilter(on_crash);
    const char *exefs = getenv("KOPPILE_EXEFS");
    int version = 0, game = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version")) version = 1;
        else if (!strcmp(argv[i], "--exefs") && i + 1 < argc) exefs = argv[++i];
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) {
            if (!SetCurrentDirectoryA(argv[++i])) {     // (before the first log line: the log goes in that folder)
                fprintf(stderr, "koppile_engine: no game folder %s\n", argv[i]);
                return 1;
            }
            game = 1;
        }
    }
    // Started by another program (RecompLauncher, a shortcut) with neither --game nor --exefs, from any folder: when the
    // exe sits in a game folder (Koppile_data\exefs next to it), play from that folder as --game would.
    if (!game && !exefs) {
        char dir[MAX_PATH], probe[MAX_PATH + 32];
        DWORD n = GetModuleFileNameA(NULL, dir, MAX_PATH);
        char *slash = n && n < MAX_PATH ? strrchr(dir, '\\') : NULL;
        if (slash) {
            *slash = 0;
            snprintf(probe, sizeof probe, "%s\\Koppile_data\\exefs\\main", dir);
            if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES && SetCurrentDirectoryA(dir)) game = 1;
        }
    }
    if (mem_init()) {
        fprintf(stderr, "koppile_engine: could not reserve the guest address space\n");
        return 1;
    }
    dispatch_init();
    int fns = 0;
    for (int i = 0; i < koppile_module_count; i++) fns += (int)koppile_modules[i]->count;
    printf("koppile_engine: guest space at %p, %d modules, %d functions\n", (void *)rt_mem, koppile_module_count, fns);
    LOG("koppile_engine started: %d modules, %d functions\n", koppile_module_count, fns);
    if (version || !koppile_module_count) { rt_log_flush(); return 0; }
    if (!exefs) exefs = game ? "Koppile_data/exefs" : "build/dump/exefs";
    // the RomFS folder: KOPPILE_ROMFS, else romfs/ next to the exefs folder; saves in the sandbox, never the real ones
    static char romfs[1024];
    const char *rf = getenv("KOPPILE_ROMFS");
    if (rf) snprintf(romfs, sizeof romfs, "%s", rf);
    else snprintf(romfs, sizeof romfs, "%s/../romfs", exefs);
    g_romfs_dir = romfs;
    g_sandbox_dir = getenv("KOPPILE_SANDBOX") ? getenv("KOPPILE_SANDBOX") : game ? "Koppile_data\\engine" : "build\\sandbox\\engine";
    if (game && !getenv("KOPPILE_SANDBOX")) g_user_save_dir = "Koppile_data\\save\\user";
    if (loader_load(exefs)) {
        fprintf(stderr, "koppile_engine: could not load the game from %s (see the log)\n", exefs);
        rt_log_flush();
        return 1;
    }
    fs_start();
    ach_start();
    kmem_dump();
    hooks_init();
    gfx_start();                       // the window (not with KOPPILE_HEADLESS=1)
    kernel_start();
    rt_log_flush();
    return 0;
}
