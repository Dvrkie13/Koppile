// Copyright (c) 2026 Koppile contributors (MIT).
// koppile_engine.exe: the new engine's entry point. M0: sets up the guest address space and the dispatch table and
// reports what game code is linked. The loader and kernel (M2) start the game from here.
#include <stdlib.h>
#include <string.h>
#include "rt.h"

int main(int argc, char **argv) {
    int quiet = 0;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--version")) quiet = 1;
    if (mem_init()) {
        fprintf(stderr, "koppile_engine: could not reserve the guest address space\n");
        return 1;
    }
    dispatch_init();
    int fns = 0;
    for (int i = 0; i < koppile_module_count; i++) fns += (int)koppile_modules[i]->count;
    printf("koppile_engine (M0): guest space at %p, %d modules, %d functions\n", (void *)rt_mem,
           koppile_module_count, fns);
    LOG("koppile_engine started: %d modules, %d functions\n", koppile_module_count, fns);
    rt_log_flush();
    (void)quiet;
    return 0;
}
