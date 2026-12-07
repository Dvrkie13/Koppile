// Copyright (c) 2026 Koppile contributors (MIT).
// GLSL -> SPIR-V for the renderer, through shaderc (Apache-2.0, part of the Vulkan SDK), loaded at run time:
// shaderc_shared.dll next to the engine, else from KOPPILE_SHADERC (a folder), else %VULKAN_SDK%\Bin.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "../rt.h"
#include "vkshader.h"

// the part of shaderc's C API used here (shaderc.h, env.h, status.h)
typedef void *ShcCompiler, *ShcOptions, *ShcResult;
enum { SHC_VERTEX = 0, SHC_FRAGMENT = 1, SHC_COMPUTE = 2, SHC_TARGET_VULKAN = 0, SHC_OPT_ZERO = 0, SHC_OPT_PERF = 2 };
#define SHC_VULKAN_1_3 ((1u << 22) | (3u << 12))
static struct {
    ShcCompiler (*compiler_initialize)(void);
    ShcOptions (*options_initialize)(void);
    void (*options_release)(ShcOptions);
    void (*options_set_target_env)(ShcOptions, int, uint32_t);
    void (*options_set_optimization_level)(ShcOptions, int);
    ShcResult (*compile_into_spv)(ShcCompiler, const char *, size_t, int, const char *, const char *, ShcOptions);
    int (*result_get_compilation_status)(ShcResult);
    const char *(*result_get_error_message)(ShcResult);
    size_t (*result_get_length)(ShcResult);
    const char *(*result_get_bytes)(ShcResult);
    void (*result_release)(ShcResult);
} shc;
static ShcCompiler g_comp;
static int g_state;  // 0 not tried, 1 ok, -1 missing

static HMODULE load_dll(void) {
    HMODULE m = LoadLibraryA("shaderc_shared.dll");
    char path[MAX_PATH];
    const char *dir = getenv("KOPPILE_SHADERC");
    if (!m && dir) { snprintf(path, sizeof path, "%s\\shaderc_shared.dll", dir); m = LoadLibraryA(path); }
    dir = getenv("VULKAN_SDK");
    if (!m && dir) { snprintf(path, sizeof path, "%s\\Bin\\shaderc_shared.dll", dir); m = LoadLibraryA(path); }
    return m;
}

int vkshader_init(void) {
    if (g_state) return g_state > 0;
    g_state = -1;
    HMODULE m = load_dll();
    if (!m) { LOG("[vk] shaderc_shared.dll not found (put it next to the engine, or set KOPPILE_SHADERC): nothing is drawn\n"); return 0; }
#define SYM(field, name) if (!(*(FARPROC *)&shc.field = GetProcAddress(m, name))) { LOG("[vk] shaderc: no %s\n", name); return 0; }
    SYM(compiler_initialize, "shaderc_compiler_initialize")
    SYM(options_initialize, "shaderc_compile_options_initialize")
    SYM(options_release, "shaderc_compile_options_release")
    SYM(options_set_target_env, "shaderc_compile_options_set_target_env")
    SYM(options_set_optimization_level, "shaderc_compile_options_set_optimization_level")
    SYM(compile_into_spv, "shaderc_compile_into_spv")
    SYM(result_get_compilation_status, "shaderc_result_get_compilation_status")
    SYM(result_get_error_message, "shaderc_result_get_error_message")
    SYM(result_get_length, "shaderc_result_get_length")
    SYM(result_get_bytes, "shaderc_result_get_bytes")
    SYM(result_release, "shaderc_result_release")
#undef SYM
    g_comp = shc.compiler_initialize();
    if (!g_comp) { LOG("[vk] shaderc_compiler_initialize failed\n"); return 0; }
    g_state = 1;
    return 1;
}

uint32_t *vkshader_compile(const char *src, int stage, const char *name, size_t *nwords) {
    if (!vkshader_init()) return NULL;
    ShcOptions o = shc.options_initialize();
    shc.options_set_target_env(o, SHC_TARGET_VULKAN, SHC_VULKAN_1_3);
    shc.options_set_optimization_level(o, SHC_OPT_ZERO);
    int kind = stage == 0 ? SHC_VERTEX : stage == 1 ? SHC_FRAGMENT : SHC_COMPUTE;
    ShcResult r = shc.compile_into_spv(g_comp, src, strlen(src), kind, name, "main", o);
    shc.options_release(o);
    uint32_t *out = NULL;
    if (shc.result_get_compilation_status(r) != 0) {
        static int nlog;
        if (nlog++ < 8) LOG("[vk] %s: GLSL compile failed:\n%s\n", name, shc.result_get_error_message(r));
        if (nlog <= 2 && getenv("KOPPILE_VK_LOG_GLSL")) LOG("%s\n", src);
    } else {
        size_t n = shc.result_get_length(r);
        out = malloc(n);
        memcpy(out, shc.result_get_bytes(r), n);
        *nwords = n / 4;
    }
    shc.result_release(r);
    return out;
}
