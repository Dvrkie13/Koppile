// Copyright (c) 2026 Koppile contributors (MIT).
// Small services the game asks for at boot. Command numbers are the public Horizon interfaces (switchbrew-level facts).
// Commands not listed are logged once and answered with success (outputs zero).
#include <stdlib.h>
#include <string.h>
#include "ipc.h"
#include "kernel.h"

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

// ---------------------------------------------------------------- set: languages and region
// The console's language list, in its order (a language code is the name's bytes in a u64). The game runs in US
// English (the dump is the US 1.1.3 update) unless Koppile.ini's language (an index into this list, the old build's
// key) picks another; read at start.
static const char *const g_langs[] = {"ja", "en-US", "fr", "de", "it", "es", "zh-CN", "ko", "nl", "pt", "ru",
                                      "zh-TW", "en-GB", "fr-CA", "es-419", "zh-Hans", "zh-Hant", "pt-BR"};
#define NLANG (int)(sizeof g_langs / sizeof g_langs[0])
static uint64_t lang_code(const char *s) {
    uint64_t v = 0;
    memcpy(&v, s, strlen(s) < 8 ? strlen(s) : 8);
    return v;
}
uint64_t koppile_lang_code(void) {   // (am.c GetDesiredLanguage too)
    char v[16];
    int i = ini_get("language", v, sizeof v) ? atoi(v) : 1;
    return lang_code(g_langs[i >= 0 && i < NLANG ? i : 1]);
}
static void set_list(IpcCtx *x, int max) {                   // the language codes into the out buffer -> count
    IpcBuf *b = x->nb ? &x->b[0] : x->nc ? &x->cbuf[0] : NULL;
    int n = 0;
    if (b && b->addr)
        for (; n < NLANG && n < max && (uint32_t)(n + 1) * 8 <= b->size; n++) {
            uint64_t v = lang_code(g_langs[n]);
            memcpy(rt_mem + b->addr + n * 8, &v, 8);
        }
    ipc_out32(x, (uint32_t)n);
}
static void set_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: ipc_out64(x, koppile_lang_code()); return;       // GetLanguageCode
    case 1: set_list(x, 15); return;                         // GetAvailableLanguageCodes (old list: 15)
    case 2: {                                                // MakeLanguageCode(index) -> code
        uint32_t i = ipc_in32(x, 0);
        ipc_out64(x, i < (uint32_t)NLANG ? lang_code(g_langs[i]) : 0);
        return;
    }
    case 3: ipc_out32(x, 15); return;                        // GetAvailableLanguageCodeCount
    case 4: ipc_out32(x, 1); return;                         // GetRegionCode: 1 = the Americas
    case 5: set_list(x, NLANG); return;                      // GetAvailableLanguageCodes2
    case 6: ipc_out32(x, NLANG); return;                     // GetAvailableLanguageCodeCount2
    case 8: ipc_out32(x, 0); return;                         // GetQuestFlag
    default: x->unhandled = 1;
    }
}
const Interface set_iface = {"set", set_dispatch};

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
