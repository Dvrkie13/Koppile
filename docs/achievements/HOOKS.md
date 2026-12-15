# Recomp Achievements: hooks and addresses (update 1.1.3 only)

The engine fires events from `engine/runtime/achievements.c`. Nothing in the game is changed: every hook only watches.
The library is only called from the game's 30 Hz frame loop; the other hooks run on other guest threads and queue
what they saw. Main module offsets are from main's base (build ID `d467f5ad…`).

## Hooks

| Hook | Where | What it does |
| --- | --- | --- |
| Start | `main.c` → `ach_start` | `rl_ach_set_info("koppile", "0.1.0")`, `rl_ach_init("", NULL, NULL)`; logs whether RecompLauncher is there |
| Frame | `hooks.c`, the game's frame loop (`main+0x8cd8`, `GA_FRAME_LOOP`) → `ach_tick` | sends what was queued, polls Story progress once a second (every 30 ticks), sets presence, `rl_ach_frame()`. 30 a second at every display rate: interpolated frames don't pass through it |
| RomFS file opened | `fs.c` `rl_read`, a read that starts at a file's first byte → `ach_romfs_file` | course archives (`course_arc/mapA_single.szs`… area and mode) and cutscenes (`demo/*.szs`, not the `_indirect` indexes, which are read ahead of time) |
| Save opened | `fs.c` `OpenFile` → `ach_save_open` | a read of `<slot>single<day>.sav` outside a course: the save select or a load. One `rl_ach_save_loaded()` once the reads have been quiet for 2 s (the save select reads every slot's files); a new baseline is taken at the next Story course |
| Play reports | `prepo:u` (new in `services.c`, `achievements.c`): SaveReport commands 10100-10105 | the report's name and its MessagePack map are logged; a mission result (`m_Clear`, `m_GetMedal`) queues events. Other prepo commands are answered as before |
| Cheats | `ui/menu.cpp` `put()`: a `[Cheats]` value set to anything but its default | `ach_casual("cheats")`, sent once a session |

## Addresses and fields

| What | Where | How it was found |
| --- | --- | --- |
| Game-data manager | pointer at `main+0x1ea24bc` (`GA_GAMEDATA_MGR`) | docs/research.md |
| Mode | manager +0x2f0: 0 Story, 1 and 2 missions, 3 Bingo | docs/research.md |
| SingleGameParams | manager +0x2f8 | docs/research.md; its writer `main+0xdef344` names every field |
| Summary | SingleGameParams +0x34 (written by `main+0xde6988`, by name) | |
| Day | Summary +0x0 | |
| FruitsTypeNumGot | Summary +0xc: kinds of fruit collected | |
| HasOnyon | Summary +0x5c, a byte: bit 2 blue, 3 red, 5 yellow, 6 winged, 7 rock | the owner's day saves: each bit appears on the day its GetOnyonDay entry (+0x60…) says |
| OpenAreaFlag | SingleGameParams +0x8f9, a byte: bit k = area k (A to E) | 0x1f on the owner's day-35 save (all five), 0x01 on the game's default data |

The save file holds the Summary as it is from file offset 8; the rest of the file is written field by field, so it
doesn't map to memory offsets. Live memory is read instead (it is the same data, and it changes the moment the game
changes it, not at the end of the day).

## Events

| Event | Fires when | Verified |
| --- | --- | --- |
| `reach_area_1`…`_5` | a Story course `mapA`…`mapE_single.szs` opens (A jungle, B garden, C frozen site, where a new game starts, D river, E the giant tree). After a save load, areas already open (OpenAreaFlag) are reported as earlier | course → area: the day-35 route lands at the last area and opened `mapE_single.szs`; baseline 0x1f → five earlier events. A new game: `mapC_single.szs`, OpenAreaFlag 0x04, `reach_area_3` live |
| `pikmin_red`, `_rock`, `_yellow`, `_winged`, `_blue`, `pikmin_all` | a HasOnyon bit turns on | the bits against 34 of the owner's day saves; read live from memory on the day-35 save (0xec). A bit turning on live: not seen yet |
| `fruit_1`, `_10`, `_25`, `_50`, `fruit_all` | FruitsTypeNumGot reaches 1, 10, 25, 50, 66 | the field against the saves and live memory (30). 66, the number of fruit kinds in Story mode, is from guides: check it |
| `beat_boss_1`…`_5` | the cutscene `BossADie`, `BossB2Die` (B has no plain `BossBDie`), `BossCDie`, `BossDDie`, `BossEDie` opens in Story mode | names only. Entering the last area read `BossEDie_indirect.szs` but not `BossEDie.szs`; that the plain file opens only when the cutscene plays needs a boss fight |
| `found_crew_1`, `found_crew_2` | the cutscene `FindLuzy` / `FindOlimar` opens in Story mode | names only, needs play |
| `story_ending`, `story_ending_by_day_30` | the cutscene `end_credits_01` opens in Story mode (the second when the day is 30 or less) | names only, needs play |
| `mission_clear`, `mission_medal_<n>` | a play report with `m_` fields, `m_Clear` > 0; `m_GetMedal` = n | the game sends play reports to `prepo:u` (`event_common` seen at boot); a mission result not seen yet. The list assumes 3 = gold and 4 = platinum: check it with a real result in the log (`[ach] report …`) |

Not done yet: **all missions cleared** (the mission records' layout, `main+0xdf703c` writes them, is not mapped), and
a Pikmin type or fruit seen turning on live (the new-game run reached the first area but didn't play).

## Presence

`Story: the <area>, day <n>` (our own words for the areas: jungle, garden, tundra, river, great oak),
`Mission: treasure <n>` / `Mission: battle <n>` (from `mis<n>_poko` / `mis<n>_teki`), `Bingo battle`. Sent at most
once a second, and the library sends it only when it changes.

## Keeping it fair

- What a loaded save already has goes out as `rl_ach_event_earlier` (kept, never Ranked): a baseline is taken when
  the first Story course opens after a save read. A new game (day 1, no fruit, no Pikmin type) has no earlier ones.
- If the Story data jumps (the day moves by more than one, fruit goes down or up by more than 3 at once, a Pikmin type
  disappears), it was another save: a new baseline, and `save_loaded` is sent.
- Every event fires once a session (once per load); the launcher also dedupes.
