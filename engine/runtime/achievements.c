// Copyright (c) 2026 Koppile contributors (MIT).
// Recomp Achievements (engine/third_party/recomp_achievements, its own license): events for RecompLauncher. Without
// RL_SESSION (KoppileLauncher, the exe started by hand) the library does nothing, and so does this file apart from
// two log lines. Every hook and address is in docs/achievements/HOOKS.md (update 1.1.3 only).
//
// Events come from three places, all watched from engine code (no game data is changed):
// - the progress object SingleGameParams in guest memory, read once a second in Story mode (Pikmin types, fruit);
// - the RomFS files the game opens: cutscenes (bosses, the crew, the credits) and course archives (area, mode);
// - the play reports the game sends to prepo:u (mission results).
// The library is only called from the game's 30 Hz frame loop (ach_tick); the other hooks run on other guest threads
// and queue what they saw.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "ipc.h"
#include "rl_achievements.h"

#define GA_ADDR(name, off) static const uint32_t GA_##name = off;
#include "game_addresses/patches_v1_1_3.h"
#undef GA_ADDR

// SingleGameParams (main+0xdef344 writes it field by field, by name): Summary at +0x34 = Day +0, FruitsTypeNumGot +0xc,
// HasOnyon +0x5c (a bit per Pikmin type); OpenAreaFlag at +0x8f9 (a bit per area)
enum { MGR_MODE = 0x2f0, MGR_SGP = 0x2f8, SUM = 0x34, SUM_DAY = SUM + 0x0, SUM_FRUIT = SUM + 0xc, SUM_ONYON = SUM + 0x5c,
       SGP_OPEN_AREA = 0x8f9 };
#define FRUIT_ALL 66            // fruit types in Story mode (docs/achievements/HOOKS.md)

static CRITICAL_SECTION g_cs;
static int g_on;                // the library is running (always, so Test Mode works; it is a no-op without a launcher)
static char g_queue[32][40];    // events seen on other threads, sent from ach_tick
static int g_nq, g_casual_sent;
static ULONGLONG g_save_read;            // when the game last read a Story save (0: none pending)
static volatile int g_course_ready;      // a Story course opened since the last save read: memory holds that save
int ach_story_ready(void) { return g_course_ready; }   // gameopts.c's Unlock all: memory holds the loaded Story file
static const char *g_casual;
static int g_area = -1, g_mode;          // course: 0-4 the Story areas A-E; mode 1 Story, 2 mission, 3 bingo/versus
static char g_mission[24];               // "treasure 3", "battle 1"
static int g_need_base = 1;              // take a new baseline of the progress before firing (after every save load)
static uint32_t g_fruit, g_onyon, g_area_open, g_day;
static char g_fired[64][40]; static int g_nfired;

static const char *AREA[5] = {"jungle", "garden", "tundra", "river", "great oak"};   // our own words, not the game's

static void queue(const char *ev) {
    EnterCriticalSection(&g_cs);
    if (g_nq < 32) snprintf(g_queue[g_nq++], sizeof g_queue[0], "%s", ev);
    LeaveCriticalSection(&g_cs);
}

// fire once per session; earlier = the save already had it (kept by the launcher, never Ranked)
static void fire(const char *ev, int earlier) {
    for (int i = 0; i < g_nfired; i++) if (!strcmp(g_fired[i], ev)) return;
    if (g_nfired < 64) snprintf(g_fired[g_nfired++], sizeof g_fired[0], "%s", ev);
    LOG("[ach] event %s%s\n", ev, earlier ? " (the save had it)" : "");
    if (earlier) rl_ach_event_earlier(ev); else rl_ach_event(ev);
}

void ach_start(void) {
    InitializeCriticalSection(&g_cs);
    rl_ach_set_info("koppile", KOPPILE_ENGINE_VERSION);
    int connected = rl_ach_init("", NULL, NULL);
    g_on = 1;
    LOG("[ach] Recomp Achievements %s\n", connected ? "connected to RecompLauncher" :
        getenv("RL_SESSION") ? "could not reach RecompLauncher (it will try again)" : "off (not started by RecompLauncher)");
}

void ach_casual(const char *why) {
    EnterCriticalSection(&g_cs);
    if (!g_casual_sent && !g_casual) g_casual = why;
    LeaveCriticalSection(&g_cs);
}

// a guest word, 0 when its page isn't mapped (the manager isn't there before the game sets it up)
static int rd32(uint32_t a, uint32_t *v) {
    MEMORY_BASIC_INFORMATION mi;
    if (a > 0xfffffffcu || !VirtualQuery(rt_mem + a, &mi, sizeof mi) || mi.State != MEM_COMMIT) return 0;
    memcpy(v, rt_mem + a, 4);
    return 1;
}

// Story progress, once a second. The first read after a save load is the baseline: what it already had is reported
// as earlier, what changes afterwards is earned live.
static void poll_story(uint32_t main_base) {
    uint32_t mgr, mode, day, fruit, onyon, open;
    if (g_need_base && !g_course_ready) return;   // (before that, memory holds defaults or the save select's data)
    if (!rd32(main_base + GA_GAMEDATA_MGR, &mgr) || !mgr || !rd32(mgr + MGR_MODE, &mode) || mode != 0) return;
    uint32_t sgp = mgr + MGR_SGP;
    if (!rd32(sgp + SUM_DAY, &day) || !rd32(sgp + SUM_FRUIT, &fruit) || !rd32(sgp + SUM_ONYON, &onyon) ||
        !rd32(sgp + SGP_OPEN_AREA, &open) || day == 0 || day > 999 || fruit > 200) return;
    onyon &= 0xff, open &= 0xff;
    // another slot in memory without a load we saw (back at the title by another way): start again from it
    if (!g_need_base && ((day != g_day && day != g_day + 1) || fruit < g_fruit || fruit > g_fruit + 3 || (g_onyon & ~onyon))) {
        LOG("[ach] Story data jumped (day %u -> %u, fruit %u -> %u): a new baseline\n", g_day, day, g_fruit, fruit);
        g_need_base = 1, g_nfired = 0;
        rl_ach_save_loaded();
    }
    int base = g_need_base;
    int fresh = base && day == 1 && fruit == 0 && !(onyon & 0xec);   // a new game: nothing to report as earlier
    if (base) LOG("[ach] Story baseline: day %u, %u fruit, Pikmin types %02x, areas %02x\n", day, fruit, onyon, open);
    else if (fruit != g_fruit || onyon != g_onyon || open != g_area_open)
        LOG("[ach] Story now: day %u, %u fruit, Pikmin types %02x, areas %02x\n", day, fruit, onyon, open);
    g_need_base = 0;
    if (fresh) base = 0;
    // Pikmin types: HasOnyon bit 2 blue, 3 red, 5 yellow, 6 winged, 7 rock (the owner's day saves, HOOKS.md)
    static const struct { int bit; const char *ev; } PIK[] = {{3, "pikmin_red"}, {7, "pikmin_rock"}, {5, "pikmin_yellow"},
                                                              {6, "pikmin_winged"}, {2, "pikmin_blue"}};
    for (int i = 0; i < 5; i++) if (onyon >> PIK[i].bit & 1) fire(PIK[i].ev, base || (g_onyon >> PIK[i].bit & 1));
    if ((onyon & 0xec) == 0xec) fire("pikmin_all", base || (g_onyon & 0xec) == 0xec);
    static const struct { uint32_t n; const char *ev; } FR[] = {{1, "fruit_1"}, {10, "fruit_10"}, {25, "fruit_25"},
                                                               {50, "fruit_50"}, {FRUIT_ALL, "fruit_all"}};
    for (int i = 0; i < 5; i++) if (fruit >= FR[i].n) fire(FR[i].ev, base || g_fruit >= FR[i].n);
    // areas opened: bit k = area k (A-E); reaching one live is fired when its course opens (ach_romfs_file)
    for (int k = 0; k < 5; k++) if (base && (open >> k & 1)) {
        char ev[16]; snprintf(ev, sizeof ev, "reach_area_%d", k + 1); fire(ev, 1);
    }
    g_fruit = fruit, g_onyon = onyon, g_area_open = open, g_day = day;
}

static void presence(void) {
    char t[64] = "";
    if (g_mode == 1 && g_area >= 0) {
        if (g_day) snprintf(t, sizeof t, "Story: the %s, day %u", AREA[g_area], g_day);
        else snprintf(t, sizeof t, "Story: the %s", AREA[g_area]);
    } else if (g_mode == 2) snprintf(t, sizeof t, "Mission: %s", g_mission);
    else if (g_mode == 3) snprintf(t, sizeof t, "Bingo battle");
    if (t[0]) rl_ach_presence(t);   // (the library sends it only when it changes)
}

// the game's 30 Hz frame loop (hooks.c), on the game thread
void ach_tick(uint32_t main_base) {
    if (!g_on) return;
    static unsigned n;
    char q[32][40];
    int nq;
    const char *casual;
    EnterCriticalSection(&g_cs);
    nq = g_nq, g_nq = 0;
    memcpy(q, g_queue, sizeof q[0] * (size_t)nq);
    // the save select reads every slot's files: one save_loaded once the reads have been quiet for 2 seconds
    int loaded = g_save_read && GetTickCount64() - g_save_read > 2000;
    if (loaded) g_save_read = 0;
    casual = g_casual; if (casual) g_casual = NULL, g_casual_sent = 1;
    LeaveCriticalSection(&g_cs);
    if (loaded) { rl_ach_save_loaded(); g_need_base = 1; g_nfired = 0; LOG("[ach] save loaded\n"); }
    if (casual) { rl_ach_casual(casual); LOG("[ach] casual: %s\n", casual); }
    for (int i = 0; i < nq; i++) {
        if (g_need_base && !strncmp(q[i], "reach_area_", 11)) { queue(q[i]); continue; }   // after the baseline: the
        fire(q[i], 0);                                                                       // save may have it already
    }
    if (++n % 30 == 0) { poll_story(main_base); presence(); }
    rl_ach_frame();
}

// fs.c: the first byte of a RomFS file was read (the game opened it)
void ach_romfs_file(const char *path) {
    char p[512], name[64];
    snprintf(p, sizeof p, "%s", path);
    for (char *q = p; *q; q++) if (*q == '\\') *q = '/';
    const char *d = strstr(p, "/demo/"), *c = strstr(p, "/course_arc/");
    if (d) {
        snprintf(name, sizeof name, "%s", d + 6);
        if (strstr(name, "_indirect")) return;       // (indexes, read ahead of time; no event uses them)
        LOG("[ach] cutscene %s\n", name);
        if (!strcmp(name, "Title.szs")) { g_mode = 0, g_area = -1, g_course_ready = 0; return; }   // back at the title
        if (g_mode != 1) return;                     // the same cutscenes can play in missions
        static const struct { const char *file, *ev; } CUT[] = {
            {"BossADie.szs", "beat_boss_1"}, {"BossB2Die.szs", "beat_boss_2"}, {"BossCDie.szs", "beat_boss_3"},
            {"BossDDie.szs", "beat_boss_4"}, {"BossEDie.szs", "beat_boss_5"}, {"FindLuzy.szs", "found_crew_1"},
            {"FindOlimar.szs", "found_crew_2"}, {"end_credits_01.szs", "story_ending"}};
        for (size_t i = 0; i < sizeof CUT / sizeof CUT[0]; i++) if (!strcmp(name, CUT[i].file)) {
            queue(CUT[i].ev);
            if (!strcmp(CUT[i].ev, "story_ending") && g_day && g_day <= 30) queue("story_ending_by_day_30");
        }
    } else if (c) {
        snprintf(name, sizeof name, "%s", c + 12);
        if (strstr(name, "_indirect")) return;
        LOG("[ach] course %s\n", name);
        int k = -1;
        if (!strncmp(name, "map", 3) && name[3] >= 'A' && name[3] <= 'E' && !strcmp(name + 4, "_single.szs")) {
            g_mode = 1, g_area = k = name[3] - 'A', g_course_ready = 1;
            char ev[16]; snprintf(ev, sizeof ev, "reach_area_%d", k + 1);
            queue(ev);
        } else if (!strncmp(name, "mis", 3)) {
            g_mode = 2;
            snprintf(g_mission, sizeof g_mission, "%s %d", strstr(name, "_poko") ? "treasure" : "battle", atoi(name + 3));
        } else if (!strncmp(name, "vs_", 3)) g_mode = 3;
    }
}

// fs.c: the game opened a save file (mode 1 read, 2 write)
void ach_save_open(const char *path, uint32_t mode) {
    const char *f = strrchr(path, '\\');   // (host paths: fs.c makes them with backslashes)
    f = f ? f + 1 : path;
    if ((mode & 6) || !strstr(f, "single") || !strstr(f, ".sav")) return;
    if (g_mode == 1) { LOG("[ach] save %s read during a day: not a load\n", f); return; }
    EnterCriticalSection(&g_cs);
    g_save_read = GetTickCount64(), g_course_ready = 0;
    LeaveCriticalSection(&g_cs);
}

// ---------------------------------------------------------------- prepo:u, the game's play reports

// a tiny MessagePack reader for the report's map: string keys, integer / bool / string values
typedef struct { const uint8_t *p, *e; } Mp;
static int mp_uint(Mp *m, int n, uint64_t *v) {
    if (m->e - m->p < n) return 0;
    *v = 0; for (int i = 0; i < n; i++) *v = *v << 8 | *m->p++;
    return 1;
}
// reads one value: *num for numbers and bools, str/len for strings; 0 = something else (stop)
static int mp_value(Mp *m, int64_t *num, const char **str, uint32_t *len) {
    if (m->p >= m->e) return 0;
    uint8_t t = *m->p++;
    uint64_t v;
    *str = NULL;
    if (t <= 0x7f) { *num = t; return 1; }
    if (t >= 0xe0) { *num = (int8_t)t; return 1; }
    if ((t & 0xe0) == 0xa0) { v = t & 31; goto s; }
    switch (t) {
    case 0xc2: *num = 0; return 1;
    case 0xc3: *num = 1; return 1;
    case 0xcc: if (!mp_uint(m, 1, &v)) return 0; *num = (int64_t)v; return 1;
    case 0xcd: if (!mp_uint(m, 2, &v)) return 0; *num = (int64_t)v; return 1;
    case 0xce: if (!mp_uint(m, 4, &v)) return 0; *num = (int64_t)v; return 1;
    case 0xcf: if (!mp_uint(m, 8, &v)) return 0; *num = (int64_t)v; return 1;
    case 0xd0: if (!mp_uint(m, 1, &v)) return 0; *num = (int8_t)v; return 1;
    case 0xd1: if (!mp_uint(m, 2, &v)) return 0; *num = (int16_t)v; return 1;
    case 0xd2: if (!mp_uint(m, 4, &v)) return 0; *num = (int32_t)v; return 1;
    case 0xd3: if (!mp_uint(m, 8, &v)) return 0; *num = (int64_t)v; return 1;
    case 0xd9: if (!mp_uint(m, 1, &v)) return 0; goto s;
    case 0xda: if (!mp_uint(m, 2, &v)) return 0; goto s;
    default: return 0;
    }
s:
    if ((uint64_t)(m->e - m->p) < v) return 0;
    *str = (const char *)m->p, *len = (uint32_t)v, m->p += v;
    return 1;
}

// A report: log it, and turn a mission result into events. m_Clear and m_GetMedal are the game's own report fields.
void ach_report(const char *id, const uint8_t *buf, uint32_t n) {
    Mp m = {buf, buf + n};
    uint64_t count = 0;
    if (!n) return;
    uint8_t t = *m.p++;
    if ((t & 0xf0) == 0x80) count = t & 15;
    else if (t == 0xde) { if (!mp_uint(&m, 2, &count)) return; }
    else if (t == 0xdf) { if (!mp_uint(&m, 4, &count)) return; }
    else { LOG("[ach] report %s: not a map (%02x)\n", id, t); return; }
    char line[512];
    int o = snprintf(line, sizeof line, "[ach] report %s:", id);
    int clear = -1, medal = -1, mission = 0;
    for (uint64_t i = 0; i < count; i++) {
        int64_t kn, vn = 0; const char *ks, *vs; uint32_t kl = 0, vl = 0;
        if (!mp_value(&m, &kn, &ks, &kl) || !ks || !mp_value(&m, &vn, &vs, &vl)) break;
        if (o < (int)sizeof line - 40) {
            if (vs) o += snprintf(line + o, sizeof line - o, " %.*s=%.*s", (int)kl, ks, (int)(vl < 24 ? vl : 24), vs);
            else o += snprintf(line + o, sizeof line - o, " %.*s=%lld", (int)kl, ks, (long long)vn);
        }
        if (kl > 2 && !strncmp(ks, "m_", 2)) mission = 1;
        if (kl == 7 && !strncmp(ks, "m_Clear", 7) && !vs) clear = (int)vn;
        if (kl == 10 && !strncmp(ks, "m_GetMedal", 10) && !vs) medal = (int)vn;
    }
    LOG("%s\n", line);
    if (!mission || clear <= 0) return;
    queue("mission_clear");
    if (medal > 0 && medal < 10) { char ev[24]; snprintf(ev, sizeof ev, "mission_medal_%d", medal); queue(ev); }
}

// the report's name: the buffer that is a short string; the report: the one that starts like a MessagePack map
static void prepo_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 10100: case 10101: case 10102: case 10103: case 10104: case 10105: {   // SaveReport(WithUser), any version
        char id[64] = "?";
        const uint8_t *rep = NULL; uint32_t rn = 0;
        IpcBuf all[8]; int na = 0;
        for (int i = 0; i < x->nx; i++) all[na++] = x->x[i];
        for (int i = 0; i < x->na; i++) all[na++] = x->a[i];
        for (int i = 0; i < na; i++) {
            const uint8_t *p = rt_mem + all[i].addr; uint32_t s = all[i].size;
            if (!s) continue;
            if (!rep && ((p[0] & 0xf0) == 0x80 || p[0] == 0xde || p[0] == 0xdf) && s > 1) rep = p, rn = s;
            else if (s < sizeof id && p[0] >= 0x20 && p[0] < 0x7f) {
                uint32_t k = 0;
                while (k < s && k < sizeof id - 1 && p[k] >= 0x20 && p[k] < 0x7f) id[k] = (char)p[k], k++;
                id[k] = 0;
            }
        }
        if (rep) ach_report(id, rep, rn);
        return;
    }
    default: x->unhandled = 1;               // the rest (transmission requests, settings): logged, answered ok
    }
}
const Interface prepo_iface = {"prepo:u", prepo_dispatch};
